#include "ascom_operation_panel.hpp"

#include "ascom_device_session.hpp"
#include "mount_target_catalog.hpp"

#include <QAbstractButton>
#include <QAbstractSpinBox>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <limits>

namespace planetcapture::ui {
std::pair<DeviceCompletionCondition, int> deviceMethodCompletion(
    const QString& type, const QString& member, const QVariantList& arguments)
{
    DeviceCompletionCondition condition;
    int timeoutMilliseconds = 30'000;
    if (type == QStringLiteral("Focuser") && member == QStringLiteral("Move") &&
        !arguments.isEmpty()) {
        condition = {QStringLiteral("Position"), arguments.front(), 0.0};
        timeoutMilliseconds = 60'000;
    } else if (type == QStringLiteral("Rotator") &&
               member == QStringLiteral("MoveAbsolute") && !arguments.isEmpty()) {
        condition = {QStringLiteral("Position"), arguments.front(), 0.1};
        timeoutMilliseconds = 60'000;
    } else if (type == QStringLiteral("Rotator") && member == QStringLiteral("Move")) {
        condition = {QStringLiteral("IsMoving"), false, 0.0};
        timeoutMilliseconds = 60'000;
    } else if (type == QStringLiteral("Telescope") || type == QStringLiteral("Guider")) {
        if (member == QStringLiteral("Park")) condition = {QStringLiteral("AtPark"), true};
        else if (member == QStringLiteral("Unpark")) condition = {QStringLiteral("AtPark"), false};
        else if (member == QStringLiteral("SlewToCoordinatesAsync"))
            condition = {QStringLiteral("Slewing"), false};
        else if (member == QStringLiteral("PulseGuide"))
            condition = {QStringLiteral("IsPulseGuiding"), false};
        timeoutMilliseconds = member == QStringLiteral("PulseGuide") ? 15'000 : 180'000;
    } else if (type == QStringLiteral("CoverCalibrator")) {
        if (member == QStringLiteral("OpenCover")) condition = {QStringLiteral("CoverState"), 3};
        else if (member == QStringLiteral("CloseCover")) condition = {QStringLiteral("CoverState"), 1};
        else if (member == QStringLiteral("CalibratorOn"))
            condition = {QStringLiteral("CalibratorState"), 3};
        else if (member == QStringLiteral("CalibratorOff"))
            condition = {QStringLiteral("CalibratorState"), 1};
        timeoutMilliseconds = 120'000;
    } else if (type == QStringLiteral("Dome")) {
        if (member == QStringLiteral("OpenShutter")) condition = {QStringLiteral("ShutterStatus"), 0};
        else if (member == QStringLiteral("CloseShutter")) condition = {QStringLiteral("ShutterStatus"), 1};
        else if (member == QStringLiteral("Park")) condition = {QStringLiteral("AtPark"), true};
        else if (member == QStringLiteral("FindHome")) condition = {QStringLiteral("AtHome"), true};
        else if (member == QStringLiteral("SlewToAzimuth")) condition = {QStringLiteral("Slewing"), false};
        timeoutMilliseconds = 180'000;
    }
    return {condition, timeoutMilliseconds};
}
namespace {

QLabel* sectionTitle(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("operationSectionTitle"));
    return label;
}

QPushButton* actionButton(const QString& text, const QString& name, QWidget* parent)
{
    auto* button = new QPushButton(text, parent);
    button->setObjectName(name);
    button->setMinimumWidth(0);
    return button;
}

QString yesNo(bool value)
{
    return value ? QObject::tr("是") : QObject::tr("否");
}

QString fixed(double value, const QString& unit, int decimals = 2)
{
    return QStringLiteral("%1 %2").arg(value, 0, 'f', decimals).arg(unit);
}

QString coverStateText(int state)
{
    switch (state) {
    case 0: return QObject::tr("未知");
    case 1: return QObject::tr("关闭");
    case 2: return QObject::tr("移动中");
    case 3: return QObject::tr("打开");
    case 4: return QObject::tr("错误");
    default: return QString::number(state);
    }
}

QString shutterStateText(int state)
{
    switch (state) {
    case 0: return QObject::tr("打开");
    case 1: return QObject::tr("关闭");
    case 2: return QObject::tr("正在打开");
    case 3: return QObject::tr("正在关闭");
    case 4: return QObject::tr("错误");
    default: return QString::number(state);
    }
}

} // namespace

AscomOperationPanel::AscomOperationPanel(
    std::shared_ptr<AscomDeviceSession> session, bool compact, QWidget* parent)
    : QWidget(parent), session_(std::move(session)), compact_(compact)
{
    setObjectName(QStringLiteral("deviceOperationPanel"));
    setProperty("operationType", session_->operationType());
    setProperty("sessionInstance", session_->instanceIndex());
    setMinimumSize(0, 0);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(compact ? 6 : 10, compact ? 6 : 10,
                             compact ? 6 : 10, compact ? 6 : 10);
    root->setSpacing(7);
    auto* titleRow = new QHBoxLayout;
    auto* title = sectionTitle(
        compact ? tr("%1控制").arg(session_->title()) : tr("操作面板"), this);
    connectionLabel_ = new QLabel(tr("未连接"), this);
    connectionLabel_->setObjectName(QStringLiteral("operationConnectionState"));
    auto* refresh = actionButton(QStringLiteral("↻"),
                                 QStringLiteral("operationRefreshButton"), this);
    refresh->setFixedWidth(34);
    refresh->setToolTip(tr("立即读取设备状态"));
    titleRow->addWidget(title);
    titleRow->addStretch();
    titleRow->addWidget(connectionLabel_);
    titleRow->addWidget(refresh);
    root->addLayout(titleRow);

    controls_ = new QWidget(this);
    controls_->setObjectName(QStringLiteral("operationControls"));
    auto* controlsLayout = new QVBoxLayout(controls_);
    controlsLayout->setContentsMargins(0, 0, 0, 0);
    controlsLayout->setSpacing(7);
    const auto type = session_->operationType();
    if (type == QStringLiteral("FilterWheel")) buildFilterWheel(controlsLayout);
    else if (type == QStringLiteral("Focuser")) buildFocuser(controlsLayout);
    else if (type == QStringLiteral("Rotator")) buildRotator(controlsLayout);
    else if (type == QStringLiteral("Telescope")) buildTelescope(controlsLayout);
    else if (type == QStringLiteral("Guider")) buildGuider(controlsLayout);
    else if (type == QStringLiteral("Switch")) buildSwitch(controlsLayout);
    else if (type == QStringLiteral("CoverCalibrator")) buildCoverCalibrator(controlsLayout);
    else if (type == QStringLiteral("ObservingConditions")) buildWeather(controlsLayout);
    else if (type == QStringLiteral("Dome")) buildDome(controlsLayout);
    else if (type == QStringLiteral("SafetyMonitor")) buildSafety(controlsLayout);

    // Preserve operator-entered values without replaying live device states.
    // The panel is duplicated between the device page and the console, so both
    // surfaces intentionally share the same preference keys for an instance.
    const auto preferenceRoot = QStringLiteral("deviceParameters/v1/%1/%2/")
        .arg(type).arg(session_->instanceIndex());
    const auto bindIntegerInput = [this, preferenceRoot](const QString& name) {
        auto* input = findChild<QSpinBox*>(name);
        if (!input) return;
        const auto key = preferenceRoot + name;
        QSettings settings;
        if (settings.contains(key)) {
            const QSignalBlocker blocker(input);
            input->setValue(settings.value(key).toInt());
        }
        connect(input, qOverload<int>(&QSpinBox::valueChanged), this,
                [key](int value) { QSettings{}.setValue(key, value); });
    };
    const auto bindDecimalInput = [this, preferenceRoot](const QString& name) {
        auto* input = findChild<QDoubleSpinBox*>(name);
        if (!input) return;
        const auto key = preferenceRoot + name;
        QSettings settings;
        if (settings.contains(key)) {
            const QSignalBlocker blocker(input);
            input->setValue(settings.value(key).toDouble());
        }
        connect(input, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
                [key](double value) { QSettings{}.setValue(key, value); });
    };
    const auto bindChoiceInput = [this, preferenceRoot](const QString& name) {
        auto* input = findChild<QComboBox*>(name);
        if (!input) return;
        const auto key = preferenceRoot + name;
        QSettings settings;
        if (settings.contains(key)) {
            const QSignalBlocker blocker(input);
            const int restored = input->findData(settings.value(key));
            if (restored >= 0) input->setCurrentIndex(restored);
        }
        connect(input, qOverload<int>(&QComboBox::currentIndexChanged), this,
                [input, key](int index) {
                    if (index >= 0) QSettings{}.setValue(key, input->itemData(index));
                });
    };
    for (const auto& name : {QStringLiteral("focuserTargetSpin"),
                             QStringLiteral("rotatorTargetSpin"),
                             QStringLiteral("mountRaTarget"),
                             QStringLiteral("mountDecTarget"),
                             QStringLiteral("domeAzimuthSpin")}) {
        bindDecimalInput(name);
    }
    for (const auto& name : {QStringLiteral("mountPulseDurationSpin"),
                             QStringLiteral("focuserCoarseStepSpin"),
                             QStringLiteral("focuserFineStepSpin"),
                             QStringLiteral("guiderDurationSpin"),
                             QStringLiteral("calibratorBrightnessSpin")}) {
        bindIntegerInput(name);
    }
    for (const auto& name : {QStringLiteral("mountCommonTargetCombo"),
                             QStringLiteral("mountTrackingRateCombo"),
                             QStringLiteral("mountSlewRateCombo")}) {
        bindChoiceInput(name);
    }
    controlsLayout->addStretch();
    root->addWidget(controls_);

    errorLabel_ = new QLabel(this);
    errorLabel_->setObjectName(QStringLiteral("operationErrorLabel"));
    errorLabel_->setWordWrap(true);
    errorLabel_->hide();
    root->addWidget(errorLabel_);

    connect(refresh, &QPushButton::clicked, this, [this] { refreshNow(); });
    refreshTimer_ = new QTimer(this);
    refreshTimer_->setInterval(compact ? 1500 : 1000);
    connect(refreshTimer_, &QTimer::timeout, this, [this] {
        if (isVisible()) refreshNow();
    });
    refreshTimer_->start();
    refreshNow();
}

std::shared_ptr<AscomDeviceSession> AscomOperationPanel::session() const
{
    return session_;
}

void AscomOperationPanel::setMountMotionHandler(
    std::function<void(bool)> handler)
{
    mountMotionHandler_ = std::move(handler);
}

QLabel* AscomOperationPanel::addStatusRow(QVBoxLayout* layout, const QString& key,
                                          const QString& label)
{
    auto* row = new QWidget(this);
    auto* rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    auto* name = new QLabel(label, row);
    auto* value = new QLabel(QStringLiteral("—"), row);
    value->setObjectName(QStringLiteral("operationValue_%1").arg(key));
    value->setTextInteractionFlags(Qt::TextSelectableByMouse);
    rowLayout->addWidget(name);
    rowLayout->addStretch();
    rowLayout->addWidget(value);
    layout->addWidget(row);
    statusLabels_.insert(key, value);
    return value;
}

void AscomOperationPanel::buildFilterWheel(QVBoxLayout* layout)
{
    addStatusRow(layout, QStringLiteral("Position"), tr("当前槽位"));
    addStatusRow(layout, QStringLiteral("FilterName"), tr("当前滤镜"));
    auto* row = new QHBoxLayout;
    auto* target = new QComboBox(this);
    target->setObjectName(QStringLiteral("filterTargetCombo"));
    auto* move = actionButton(tr("转到滤镜"), QStringLiteral("filterMoveButton"), this);
    row->addWidget(target, 1);
    row->addWidget(move);
    layout->addLayout(row);
    connect(move, &QPushButton::clicked, this, [this, target] {
        if (target->currentIndex() >= 0)
            writeDevicePropertyAsync(QStringLiteral("Position"), target->currentIndex(),
                                     qobject_cast<QPushButton*>(sender()));
    });
}

void AscomOperationPanel::buildFocuser(QVBoxLayout* layout)
{
    addStatusRow(layout, QStringLiteral("Position"), tr("位置"));
    addStatusRow(layout, QStringLiteral("IsMoving"), tr("移动中"));
    addStatusRow(layout, QStringLiteral("Temperature"), tr("温度"));
    addStatusRow(layout, QStringLiteral("MaxStep"), tr("最大位置"));
    auto* targetRow = new QHBoxLayout;
    auto* target = new QSpinBox(this);
    target->setObjectName(QStringLiteral("focuserTargetSpin"));
    target->setRange(0, 2'000'000'000);
    auto* move = actionButton(tr("移动"), QStringLiteral("focuserMoveButton"), this);
    auto* halt = actionButton(tr("停止"), QStringLiteral("focuserHaltButton"), this);
    targetRow->addWidget(target, 1);
    targetRow->addWidget(move);
    targetRow->addWidget(halt);
    layout->addLayout(targetRow);
    auto* stepForm = new QFormLayout;
    for (const auto& entry : {std::pair{QStringLiteral("focuserCoarseStepSpin"), 1000},
                              {QStringLiteral("focuserFineStepSpin"), 100}}) {
        auto* input = new QSpinBox(this);
        input->setObjectName(entry.first);
        input->setRange(1, 2'000'000'000);
        input->setValue(entry.second);
        input->setKeyboardTracking(false);
        input->setSuffix(tr(" 步"));
        stepForm->addRow(entry.second == 1000 ? tr("粗调步长") : tr("细调步长"), input);
    }
    layout->addLayout(stepForm);
    auto* jog = new QHBoxLayout;
    for (const auto& step : {std::pair{-1000, QStringLiteral("≪")},
                             {-100, QStringLiteral("＜")}, {100, QStringLiteral("＞")},
                             {1000, QStringLiteral("≫")}}) {
        auto* button = actionButton(step.second,
                                    QStringLiteral("focuserJog_%1").arg(step.first), this);
        jog->addWidget(button);
        const bool coarse = std::abs(step.first) == 1000;
        button->setText((step.first < 0 ? QStringLiteral("- ") : QStringLiteral("+ ")) + (coarse ? tr("粗") : tr("细")));
        button->setToolTip(coarse ? tr("按粗调步长移动") : tr("按细调步长移动"));
        connect(button, &QPushButton::clicked, this, [this, step, button, coarse] {
            refreshFocuserSteps();
            auto* input = findChild<QSpinBox*>(coarse ? "focuserCoarseStepSpin" : "focuserFineStepSpin");
            jogFocuser((step.first < 0 ? -1 : 1) * input->value(), button);
        });
    }
    layout->addLayout(jog);
    auto* tempComp = new QCheckBox(tr("温度补偿"), this);
    tempComp->setObjectName(QStringLiteral("focuserTempCompCheck"));
    layout->addWidget(tempComp);
    connect(move, &QPushButton::clicked, this, [this, target, move] {
        runMethodAsync(QStringLiteral("Move"), {target->value()}, move);
    });
    connect(halt, &QPushButton::clicked, this, [this, halt] {
        ++focuserJogGeneration_; // Cancel a jog whose position read is still pending.
        runMethodAsync(QStringLiteral("Halt"), {}, halt);
    });
    connect(tempComp, &QCheckBox::toggled, this, [this](bool checked) {
        if (!refreshing_) writeDevicePropertyAsync(QStringLiteral("TempComp"), checked, nullptr);
    });
}

void AscomOperationPanel::refreshFocuserSteps()
{
    const auto root = QStringLiteral("deviceParameters/v1/Focuser/%1/").arg(session_->instanceIndex());
    QSettings settings;
    for (const auto* name : {"focuserCoarseStepSpin", "focuserFineStepSpin"}) {
        auto* input = findChild<QSpinBox*>(QLatin1String(name));
        if (!input || input->hasFocus()) continue;
        const QSignalBlocker blocker(input);
        input->setValue(settings.value(root + QLatin1String(name), input->value()).toInt());
    }
    if (auto* target = findChild<QSpinBox*>("focuserTargetSpin"))
        target->setSingleStep(findChild<QSpinBox*>("focuserFineStepSpin")->value());
}

void AscomOperationPanel::jogFocuser(int delta, QPushButton* sourceButton)
{
    if (session_->busy() || controlsBusy_ || !session_->connected()) return;
    const auto generation = ++focuserJogGeneration_;
    const auto backend = session_->backendKind(), progId = session_->progId();
    setControlsBusy(true);
    session_->queryAsync({{"Position", "Position"}, {"MaxStep", "MaxStep"}, {"IsMoving", "IsMoving"}}, this,
        [this, generation, backend, progId, delta, sourceButton](const DeviceQuerySnapshot& snapshot) {
            if (generation != focuserJogGeneration_) return;
            setControlsBusy(false);
            if (!session_->connected() || session_->backendKind() != backend || session_->progId() != progId) return;
            if (!snapshot.values.contains("Position")) {
                setError(tr("无法读取当前调焦位置：%1").arg(snapshot.errors.value("Position")));
                return;
            }
            if (snapshot.values.value("IsMoving").toBool()) {
                setError(tr("电调焦正在移动，请等待停止后再步进"));
                return;
            }
            const qint64 maximum = snapshot.values.contains("MaxStep")
                ? std::clamp<qint64>(snapshot.values.value("MaxStep").toLongLong(), 0, 2'000'000'000) : 2'000'000'000;
            const int destination = static_cast<int>(std::clamp<qint64>(
                snapshot.values.value("Position").toLongLong() + delta, 0, maximum));
            runMethodAsync(QStringLiteral("Move"), {destination}, sourceButton);
        });
}

void AscomOperationPanel::buildRotator(QVBoxLayout* layout)
{
    addStatusRow(layout, QStringLiteral("Position"), tr("机械角度"));
    addStatusRow(layout, QStringLiteral("TargetPosition"), tr("目标角度"));
    addStatusRow(layout, QStringLiteral("IsMoving"), tr("移动中"));
    auto* row = new QHBoxLayout;
    auto* target = new QDoubleSpinBox(this);
    target->setObjectName(QStringLiteral("rotatorTargetSpin"));
    target->setRange(0.0, 360.0);
    target->setSuffix(QStringLiteral("°"));
    auto* move = actionButton(tr("转到"), QStringLiteral("rotatorMoveButton"), this);
    auto* halt = actionButton(tr("停止"), QStringLiteral("rotatorHaltButton"), this);
    row->addWidget(target, 1);
    row->addWidget(move);
    row->addWidget(halt);
    layout->addLayout(row);
    auto* jog = new QHBoxLayout;
    for (double amount : {-10.0, -1.0, 1.0, 10.0}) {
        auto* button = actionButton(
            QStringLiteral("%1%2°").arg(amount > 0 ? QStringLiteral("+") : QString{})
                                      .arg(amount),
            QStringLiteral("rotatorJog_%1").arg(amount), this);
        jog->addWidget(button);
        connect(button, &QPushButton::clicked, this, [this, amount, button] {
            runMethodAsync(QStringLiteral("Move"), {amount}, button);
        });
    }
    layout->addLayout(jog);
    auto* reverse = new QCheckBox(tr("反转"), this);
    reverse->setObjectName(QStringLiteral("rotatorReverseCheck"));
    layout->addWidget(reverse);
    connect(move, &QPushButton::clicked, this, [this, target, move] {
        runMethodAsync(QStringLiteral("MoveAbsolute"), {target->value()}, move);
    });
    connect(halt, &QPushButton::clicked, this,
            [this, halt] { runMethodAsync(QStringLiteral("Halt"), {}, halt); });
    connect(reverse, &QCheckBox::toggled, this, [this](bool checked) {
        if (!refreshing_) writeDevicePropertyAsync(QStringLiteral("Reverse"), checked, nullptr);
    });
}

void AscomOperationPanel::buildTelescope(QVBoxLayout* layout)
{
    addStatusRow(layout, QStringLiteral("Coordinates"), tr("坐标 RA / Dec"));
    addStatusRow(layout, QStringLiteral("Horizontal"), tr("高度 / 方位"));
    addStatusRow(layout, QStringLiteral("EquatorialSystem"), tr("坐标系统"));
    addStatusRow(layout, QStringLiteral("GuideRates"), tr("微调速率 RA / Dec"));
    addStatusRow(layout, QStringLiteral("AxisRates"), tr("设备轴速率"));
    addStatusRow(layout, QStringLiteral("Slewing"), tr("正在转动"));
    addStatusRow(layout, QStringLiteral("AtPark"), tr("驻停"));
    auto* targetRow = new QHBoxLayout;
    auto* commonTarget = new QComboBox(this);
    commonTarget->setObjectName(QStringLiteral("mountCommonTargetCombo"));
    for (const auto& target : mountTargetCatalog()) {
        commonTarget->addItem(target.displayName, target.id);
    }
    auto* loadTarget = actionButton(tr("填入坐标"),
                                    QStringLiteral("mountLoadTargetButton"), this);
    targetRow->addWidget(new QLabel(tr("常用天体"), this));
    targetRow->addWidget(commonTarget, 1);
    targetRow->addWidget(loadTarget);
    layout->addLayout(targetRow);
    auto* coordinateRow = new QHBoxLayout;
    auto* ra = new QDoubleSpinBox(this);
    ra->setObjectName(QStringLiteral("mountRaTarget"));
    ra->setRange(0.0, 24.0);
    ra->setDecimals(4);
    ra->setSuffix(tr(" h"));
    auto* dec = new QDoubleSpinBox(this);
    dec->setObjectName(QStringLiteral("mountDecTarget"));
    dec->setRange(-90.0, 90.0);
    dec->setDecimals(3);
    dec->setSuffix(QStringLiteral("°"));
    const auto targetSettingsRoot = QStringLiteral("devices/mountTarget/%1")
                                        .arg(session_->instanceIndex());
    QSettings targetSettings;
    ra->setValue(std::clamp(targetSettings.value(
        targetSettingsRoot + QStringLiteral("/rightAscensionHours"), 0.0)
                                .toDouble(), 0.0, 24.0));
    dec->setValue(std::clamp(targetSettings.value(
        targetSettingsRoot + QStringLiteral("/declinationDegrees"), 0.0)
                                 .toDouble(), -90.0, 90.0));
    auto* useCurrent = actionButton(tr("取当前"),
                                    QStringLiteral("mountUseCurrentButton"), this);
    auto* slew = actionButton(tr("指向"), QStringLiteral("mountSlewButton"), this);
    coordinateRow->addWidget(ra);
    coordinateRow->addWidget(dec);
    coordinateRow->addWidget(useCurrent);
    coordinateRow->addWidget(slew);
    layout->addLayout(coordinateRow);
    auto* trackingRow = new QHBoxLayout;
    auto* tracking = new QCheckBox(tr("跟踪"), this);
    tracking->setObjectName(QStringLiteral("mountTrackingCheck"));
    auto* trackingRate = new QComboBox(this);
    trackingRate->setObjectName(QStringLiteral("mountTrackingRateCombo"));
    trackingRate->addItem(tr("恒星时"), 0);
    trackingRate->addItem(tr("月球"), 1);
    trackingRate->addItem(tr("太阳"), 2);
    trackingRate->addItem(tr("King 速率"), 3);
    trackingRow->addWidget(tracking);
    trackingRow->addWidget(new QLabel(tr("速率"), this));
    trackingRow->addWidget(trackingRate, 1);
    layout->addLayout(trackingRow);
    auto* buttons = new QHBoxLayout;
    auto* abort = actionButton(tr("停止"), QStringLiteral("mountAbortButton"), this);
    auto* park = actionButton(tr("驻停"), QStringLiteral("mountParkButton"), this);
    auto* unpark = actionButton(tr("解除驻停"), QStringLiteral("mountUnparkButton"), this);
    buttons->addWidget(abort);
    buttons->addWidget(park);
    buttons->addWidget(unpark);
    layout->addLayout(buttons);
    auto* movementRow = new QHBoxLayout;
    auto* slewRate = new QComboBox(this);
    slewRate->setObjectName(QStringLiteral("mountSlewRateCombo"));
    constexpr double siderealDegreesPerSecond = 360.0 / 86164.0905;
    for (const auto multiple : {0.5, 1.0, 4.0, 16.0, 64.0, 200.0, 400.0, 800.0}) {
        const auto label = multiple <= 1.0 ? tr("导星") :
                           multiple <= 8.0 ? tr("微调") :
                           multiple <= 64.0 ? tr("居中") :
                           multiple <= 400.0 ? tr("巡航") : tr("高速");
        slewRate->addItem(
            tr("%1 · %2×恒星时").arg(label).arg(multiple, 0, 'f', multiple < 1.0 ? 1 : 0),
            multiple * siderealDegreesPerSecond);
    }
    slewRate->setCurrentIndex(4);
    slewRate->setToolTip(tr("连接后自动改为该赤道仪驱动公布的 AxisRates 档位"));
    auto* pulseDuration = new QSpinBox(this);
    pulseDuration->setObjectName(QStringLiteral("mountPulseDurationSpin"));
    pulseDuration->setRange(50, 10'000);
    pulseDuration->setSingleStep(250);
    pulseDuration->setValue(1000);
    pulseDuration->setSuffix(tr(" ms"));
    movementRow->addWidget(new QLabel(tr("移动档位"), this));
    movementRow->addWidget(slewRate, 2);
    movementRow->addWidget(new QLabel(tr("单次移动"), this));
    movementRow->addWidget(pulseDuration, 1);
    layout->addLayout(movementRow);
    auto* guide = new QGridLayout;
    const struct { const char* text; int direction; int row; int column; } directions[] = {
        {"北", 0, 0, 1}, {"西", 3, 1, 0}, {"东", 2, 1, 2}, {"南", 1, 2, 1}};
    for (const auto& item : directions) {
        auto* button = actionButton(tr(item.text),
                                    QStringLiteral("mountGuide_%1").arg(item.direction), this);
        guide->addWidget(button, item.row, item.column);
        connect(button, &QPushButton::clicked, this,
                [this, item, button, slewRate, pulseDuration] {
            runMountMoveAsync(item.direction, pulseDuration->value(),
                              slewRate->currentData().toDouble(), button);
        });
    }
    layout->addLayout(guide);
    connect(loadTarget, &QPushButton::clicked, this,
            [this, commonTarget, ra, dec] {
        const bool coordinatesOfDate =
            property("mountEquatorialSystem").toInt() == 1;
        const auto target = findMountTarget(
            commonTarget->currentData().toString(), QDateTime::currentDateTimeUtc(),
            coordinatesOfDate);
        if (!target) return;
        ra->setValue(target->rightAscensionHours);
        dec->setValue(target->declinationDegrees);
        setError(target->solarWarning
                     ? tr("已填入太阳动态坐标；选择天体不会自动移动，确认太阳滤镜和现场安全后再点击“指向”。")
                     : tr("已填入 %1 坐标；确认目标和设备空间后再点击“指向”。")
                           .arg(target->displayName));
    });
    connect(slew, &QPushButton::clicked, this, [this, ra, dec, slew] {
        runMethodAsync(QStringLiteral("SlewToCoordinatesAsync"),
                       {ra->value(), dec->value()}, slew);
    });
    connect(useCurrent, &QPushButton::clicked, this,
            [this, ra, dec, useCurrent] {
                useCurrent->setEnabled(false);
                session_->queryAsync(
                    {{QStringLiteral("ra"), QStringLiteral("RightAscension"), {}, false},
                     {QStringLiteral("dec"), QStringLiteral("Declination"), {}, false}},
                    this, [this, ra, dec, useCurrent](const DeviceQuerySnapshot& snapshot) {
                        useCurrent->setEnabled(true);
                        if (!snapshot.errors.isEmpty() ||
                            !snapshot.values.contains(QStringLiteral("ra")) ||
                            !snapshot.values.contains(QStringLiteral("dec"))) {
                            setError(tr("无法读取赤道仪当前坐标"));
                            return;
                        }
                        ra->setValue(snapshot.values.value(
                            QStringLiteral("ra")).toDouble());
                        dec->setValue(snapshot.values.value(
                            QStringLiteral("dec")).toDouble());
                        setError(tr("已把当前坐标复制到待指向目标"));
                    });
            });
    connect(ra, &QDoubleSpinBox::valueChanged, this,
            [targetSettingsRoot](double value) {
                QSettings{}.setValue(
                    targetSettingsRoot + QStringLiteral("/rightAscensionHours"), value);
            });
    connect(dec, &QDoubleSpinBox::valueChanged, this,
            [targetSettingsRoot](double value) {
                QSettings{}.setValue(
                    targetSettingsRoot + QStringLiteral("/declinationDegrees"), value);
            });
    connect(abort, &QPushButton::clicked, this, [this, abort] {
        if (mountJogActive_) finishMountAxisMotion(abort, true);
        else runMethodAsync(QStringLiteral("AbortSlew"), {}, abort);
    });
    connect(park, &QPushButton::clicked, this,
            [this, park] { runMethodAsync(QStringLiteral("Park"), {}, park); });
    connect(unpark, &QPushButton::clicked, this,
            [this, unpark] { runMethodAsync(QStringLiteral("Unpark"), {}, unpark); });
    connect(tracking, &QCheckBox::toggled, this, [this](bool checked) {
        if (!refreshing_) writeDevicePropertyAsync(QStringLiteral("Tracking"), checked, nullptr);
    });
    connect(trackingRate, &QComboBox::currentIndexChanged,
            this, [this, trackingRate](int index) {
                if (!refreshing_ && index >= 0) {
                    writeDevicePropertyAsync(QStringLiteral("TrackingRate"),
                                             trackingRate->itemData(index).toInt(), nullptr);
                }
            });
}

void AscomOperationPanel::runMountMoveAsync(
    int direction, int durationMilliseconds, double degreesPerSecond,
    QPushButton* sourceButton)
{
    if (session_->busy()) {
        setError(tr("设备正在执行上一条命令，请等待完成"));
        return;
    }
    setControlsBusy(true);
    if (sourceButton) sourceButton->setProperty("ascomCommandBusy", true);
    if (mountMotionHandler_) mountMotionHandler_(true);
    const int axis = direction == 0 || direction == 1 ? 1 : 0;
    const auto& ranges = axis == 0 ? primaryAxisRates_ : secondaryAxisRates_;
    if (ranges.isEmpty()) {
        connectionLabel_->setText(tr("驱动无 MoveAxis，使用导星脉冲…"));
        session_->invokeAsync(
            QStringLiteral("PulseGuide"), {direction, durationMilliseconds}, this,
            [this, sourceButton](bool success, const QString& error) {
                if (mountMotionHandler_) mountMotionHandler_(false);
                setControlsBusy(false);
                if (sourceButton)
                    sourceButton->setProperty("ascomCommandBusy", false);
                if (!success) setError(error);
                else setError(tr("该轴未公布高速 MoveAxis 档位，本次使用驱动当前导星速度。"));
                refreshNow();
            }, {QStringLiteral("IsPulseGuiding"), false}, 20'000);
        return;
    }

    const double acceptedRate = supportedMountRate(axis, degreesPerSecond);
    const double sign = direction == 0 || direction == 2 ? 1.0 : -1.0;
    activeMountAxis_ = axis;
    mountJogActive_ = true;
    connectionLabel_->setText(
        tr("轴移动中 · %1°/s · 可点停止").arg(acceptedRate, 0, 'f', 4));
    session_->invokeAsync(
        QStringLiteral("MoveAxis"), {axis, sign * acceptedRate}, this,
        [this, durationMilliseconds, sourceButton](bool success,
                                                    const QString& error) {
            if (!success) {
                if (mountMotionHandler_) mountMotionHandler_(false);
                mountJogActive_ = false;
                activeMountAxis_ = -1;
                setControlsBusy(false);
                if (sourceButton)
                    sourceButton->setProperty("ascomCommandBusy", false);
                setError(error);
                refreshNow();
                return;
            }
            if (!mountJogTimer_) {
                mountJogTimer_ = new QTimer(this);
                mountJogTimer_->setSingleShot(true);
                connect(mountJogTimer_, &QTimer::timeout, this,
                        [this] { finishMountAxisMotion(); });
            }
            mountJogTimer_->start(std::max(50, durationMilliseconds));
        });
}

void AscomOperationPanel::finishMountAxisMotion(QPushButton* sourceButton,
                                                 bool alsoAbortSlew)
{
    if (mountJogTimer_) mountJogTimer_->stop();
    const int axis = activeMountAxis_;
    activeMountAxis_ = -1;
    mountJogActive_ = false;
    const auto finish = [this, sourceButton](bool success, const QString& error) {
        if (mountMotionHandler_) mountMotionHandler_(false);
        setControlsBusy(false);
        if (sourceButton) sourceButton->setProperty("ascomCommandBusy", false);
        setError(success ? QString{} : error);
        refreshNow();
    };
    if (axis < 0) {
        if (alsoAbortSlew)
            runMethodAsync(QStringLiteral("AbortSlew"), {}, sourceButton);
        else finish(true, {});
        return;
    }
    connectionLabel_->setText(tr("正在停止赤道仪移动…"));
    if (session_->busy()) {
        session_->invokeEmergencyAsync(
            QStringLiteral("AbortSlew"), {}, this, finish);
        return;
    }
    session_->invokeAsync(
        QStringLiteral("MoveAxis"), {axis, 0.0}, this,
        [this, sourceButton, alsoAbortSlew, finish](bool success,
                                                   const QString& error) {
            if (!success || !alsoAbortSlew) {
                finish(success, error);
                return;
            }
            session_->invokeAsync(
                QStringLiteral("AbortSlew"), {}, this, finish);
        });
}

double AscomOperationPanel::supportedMountRate(
    int axis, double requestedDegreesPerSecond) const
{
    const auto& ranges = axis == 0 ? primaryAxisRates_ : secondaryAxisRates_;
    double closest = requestedDegreesPerSecond;
    double distance = std::numeric_limits<double>::max();
    for (const auto& range : ranges) {
        const double candidate = std::clamp(
            requestedDegreesPerSecond, range.minimum, range.maximum);
        const double candidateDistance = std::abs(candidate - requestedDegreesPerSecond);
        if (candidateDistance < distance && candidate > 0.0) {
            closest = candidate;
            distance = candidateDistance;
        }
    }
    return closest;
}

void AscomOperationPanel::requestMountAxisRates()
{
    if (mountRatesRequested_ || !session_->connected() || session_->busy()) return;
    mountRatesRequested_ = true;
    session_->queryMountAxisRatesAsync(
        this, [this](const MountAxisRateSnapshot& snapshot) {
            if (!session_->connected()) {
                mountRatesRequested_ = false;
                return;
            }
            applyMountAxisRates(snapshot);
        });
}

void AscomOperationPanel::applyMountAxisRates(
    const MountAxisRateSnapshot& snapshot)
{
    primaryAxisRates_ = snapshot.canMovePrimary ? snapshot.primary
                                                : QVector<AscomAxisRate>{};
    secondaryAxisRates_ = snapshot.canMoveSecondary ? snapshot.secondary
                                                    : QVector<AscomAxisRate>{};
    auto* combo = findChild<QComboBox*>(QStringLiteral("mountSlewRateCombo"));
    auto* status = statusLabels_.value(QStringLiteral("AxisRates"));
    if (!combo) return;
    if (primaryAxisRates_.isEmpty() && secondaryAxisRates_.isEmpty()) {
        combo->setProperty("deviceRatesLoaded", false);
        combo->setToolTip(
            snapshot.error.isEmpty()
                ? tr("驱动未提供 MoveAxis/AxisRates，将使用导星脉冲")
                : tr("驱动未提供轴速率：%1").arg(snapshot.error));
        if (status) status->setText(tr("未提供 · 使用导星脉冲"));
        return;
    }

    constexpr double siderealDegreesPerSecond = 360.0 / 86164.0905;
    QVector<double> rates;
    const auto supports = [](const QVector<AscomAxisRate>& ranges, double value) {
        return std::ranges::any_of(ranges, [value](const AscomAxisRate& range) {
            return value >= range.minimum && value <= range.maximum;
        });
    };
    const auto append = [&rates](double value) {
        if (!std::isfinite(value) || value <= 0.0) return;
        if (!std::ranges::any_of(rates, [value](double existing) {
                return std::abs(existing - value) <=
                       std::max(1e-7, value * 1e-5);
            })) rates.push_back(value);
    };
    for (const auto multiple : {0.25, 0.5, 1.0, 2.0, 4.0, 8.0, 16.0,
                                32.0, 64.0, 100.0, 200.0, 400.0, 600.0,
                                800.0, 1200.0, 1600.0}) {
        const double value = multiple * siderealDegreesPerSecond;
        if (supports(primaryAxisRates_, value) ||
            supports(secondaryAxisRates_, value)) append(value);
    }
    for (const auto& range : primaryAxisRates_) {
        append(range.minimum);
        append(range.maximum);
    }
    for (const auto& range : secondaryAxisRates_) {
        append(range.minimum);
        append(range.maximum);
    }
    std::ranges::sort(rates);

    const double preferred = combo->currentData().toDouble() > 0.0
        ? combo->currentData().toDouble()
        : 64.0 * siderealDegreesPerSecond;
    const QSignalBlocker blocker(combo);
    combo->clear();
    int preferredIndex = 0;
    double preferredDistance = std::numeric_limits<double>::max();
    for (const double rate : rates) {
        const double multiple = rate / siderealDegreesPerSecond;
        const auto label = multiple <= 1.0 ? tr("导星") :
                           multiple <= 8.0 ? tr("微调") :
                           multiple <= 64.0 ? tr("居中") :
                           multiple <= 400.0 ? tr("巡航") : tr("高速");
        combo->addItem(
            tr("%1 · %2× · %3°/s")
                .arg(label)
                .arg(multiple, 0, 'f', multiple < 10.0 ? 2 : 0)
                .arg(rate, 0, 'f', rate < 0.1 ? 5 : 3),
            rate);
        const double candidateDistance = std::abs(rate - preferred);
        if (candidateDistance < preferredDistance) {
            preferredDistance = candidateDistance;
            preferredIndex = combo->count() - 1;
        }
    }
    combo->setCurrentIndex(preferredIndex);
    combo->setProperty("deviceRatesLoaded", true);
    combo->setToolTip(
        tr("这些档位来自当前赤道仪驱动；选择后会按赤经/赤纬轴各自范围校准。"));
    const auto maximum = [](const QVector<AscomAxisRate>& ranges) {
        double result = 0.0;
        for (const auto& range : ranges) result = std::max(result, range.maximum);
        return result;
    };
    if (status) {
        const double raMaximum = maximum(primaryAxisRates_) / siderealDegreesPerSecond;
        const double decMaximum = maximum(secondaryAxisRates_) / siderealDegreesPerSecond;
        status->setText(
            tr("驱动档位 %1 个 · RA 最高 %2× / Dec 最高 %3×")
                .arg(combo->count())
                .arg(raMaximum, 0, 'f', 0)
                .arg(decMaximum, 0, 'f', 0));
    }
}

void AscomOperationPanel::buildGuider(QVBoxLayout* layout)
{
    addStatusRow(layout, QStringLiteral("GuiderSource"), tr("导星来源"));
    addStatusRow(layout, QStringLiteral("PHD2State"), tr("PHD2 状态"));
    addStatusRow(layout, QStringLiteral("PHD2Settle"), tr("稳定进度"));
    addStatusRow(layout, QStringLiteral("IsPulseGuiding"), tr("脉冲导星中"));
    addStatusRow(layout, QStringLiteral("GuideRates"), tr("导星速率 RA / Dec"));
    auto* durationRow = new QHBoxLayout;
    durationRow->addWidget(new QLabel(tr("脉冲时长"), this));
    auto* duration = new QSpinBox(this);
    duration->setObjectName(QStringLiteral("guiderDurationSpin"));
    duration->setRange(10, 5000);
    duration->setValue(250);
    duration->setSuffix(tr(" ms"));
    durationRow->addWidget(duration, 1);
    layout->addLayout(durationRow);
    auto* pad = new QGridLayout;
    const struct { const char* text; int direction; int row; int column; } directions[] = {
        {"北", 0, 0, 1}, {"西", 3, 1, 0}, {"东", 2, 1, 2}, {"南", 1, 2, 1}};
    for (const auto& item : directions) {
        auto* button = actionButton(tr(item.text),
                                    QStringLiteral("guidePulse_%1").arg(item.direction), this);
        pad->addWidget(button, item.row, item.column);
        connect(button, &QPushButton::clicked, this, [this, duration, item, button] {
            runMethodAsync(QStringLiteral("PulseGuide"),
                           {item.direction, duration->value()}, button);
        });
    }
    layout->addLayout(pad);
    auto* phd2Actions = new QHBoxLayout;
    auto* start = actionButton(tr("PHD2 开始导星"),
                               QStringLiteral("phd2GuideButton"), this);
    auto* dither = actionButton(tr("抖动"), QStringLiteral("phd2DitherButton"), this);
    auto* stop = actionButton(tr("停止"), QStringLiteral("phd2StopButton"), this);
    phd2Actions->addWidget(start);
    phd2Actions->addWidget(dither);
    phd2Actions->addWidget(stop);
    layout->addLayout(phd2Actions);
    connect(start, &QPushButton::clicked, this,
            [this, start] { runMethodAsync(QStringLiteral("Guide"), {}, start); });
    connect(dither, &QPushButton::clicked, this,
            [this, dither] { runMethodAsync(QStringLiteral("Dither"), {1.5}, dither); });
    connect(stop, &QPushButton::clicked, this,
            [this, stop] { runMethodAsync(QStringLiteral("StopCapture"), {}, stop); });
}

void AscomOperationPanel::buildSwitch(QVBoxLayout* layout)
{
    powerSummaryLabel_ = new QLabel(this);
    powerSummaryLabel_->setObjectName(QStringLiteral("switchPowerSummary"));
    powerSummaryLabel_->setWordWrap(true);
    powerSummaryLabel_->hide();
    powerHistoryLabel_ = new QLabel(this);
    powerHistoryLabel_->setObjectName(QStringLiteral("switchPowerHistory"));
    powerHistoryLabel_->setWordWrap(true);
    powerHistoryLabel_->hide();
    layout->addWidget(powerSummaryLabel_);
    layout->addWidget(powerHistoryLabel_);
    switchGrid_ = new QGridLayout;
    layout->addLayout(switchGrid_);
    rebuildSwitchRows(0);
}

void AscomOperationPanel::rebuildSwitchRows(int count)
{
    if (!switchGrid_) return;
    while (auto* item = switchGrid_->takeAt(0)) {
        if (auto* widget = item->widget()) delete widget;
        delete item;
    }
    switchRowCount_ = std::clamp(count, 0, 256);
    switchGrid_->addWidget(new QLabel(tr("通道"), this), 0, 0);
    switchGrid_->addWidget(new QLabel(tr("名称 / 监测"), this), 0, 1);
    switchGrid_->addWidget(new QLabel(tr("开关"), this), 0, 2);
    switchGrid_->addWidget(new QLabel(tr("数值"), this), 0, 3);
    for (int index = 0; index < switchRowCount_; ++index) {
        auto* number = new QLabel(QString::number(index + 1), this);
        number->setObjectName(QStringLiteral("switchRowNumber_%1").arg(index));
        auto* name = new QLabel(QStringLiteral("—"), this);
        name->setObjectName(QStringLiteral("switchName_%1").arg(index));
        auto* toggle = new QCheckBox(tr("开"), this);
        toggle->setObjectName(QStringLiteral("switchToggle_%1").arg(index));
        auto* value = new QDoubleSpinBox(this);
        value->setObjectName(QStringLiteral("switchValue_%1").arg(index));
        value->setDecimals(3);
        value->setRange(0.0, 1.0);
        value->hide();
        switchGrid_->addWidget(number, index + 1, 0);
        switchGrid_->addWidget(name, index + 1, 1);
        switchGrid_->addWidget(toggle, index + 1, 2);
        switchGrid_->addWidget(value, index + 1, 3);
        connect(toggle, &QCheckBox::toggled, this, [this, index](bool checked) {
            if (refreshing_) return;
            auto* channel = findChild<QCheckBox*>(
                QStringLiteral("switchToggle_%1").arg(index));
            if (channel && channel->property("numericSwitchApi").toBool()) {
                const double value = checked
                    ? channel->property("maximumSwitchValue").toDouble()
                    : channel->property("minimumSwitchValue").toDouble();
                runMethodAsync(QStringLiteral("SetSwitchValue"), {index, value}, nullptr);
            } else {
                runMethodAsync(QStringLiteral("SetSwitch"), {index, checked}, nullptr);
            }
        });
        connect(value, &QDoubleSpinBox::editingFinished, this, [this, index, value] {
            if (!refreshing_) {
                runMethodAsync(QStringLiteral("SetSwitchValue"), {index, value->value()}, nullptr);
            }
        });
    }
}

void AscomOperationPanel::buildCoverCalibrator(QVBoxLayout* layout)
{
    addStatusRow(layout, QStringLiteral("CoverState"), tr("盖板状态"));
    addStatusRow(layout, QStringLiteral("CalibratorState"), tr("光源状态"));
    addStatusRow(layout, QStringLiteral("Brightness"), tr("亮度"));
    auto* cover = new QHBoxLayout;
    for (const auto& action : {std::pair{QStringLiteral("打开"), QStringLiteral("OpenCover")},
                               {QStringLiteral("关闭"), QStringLiteral("CloseCover")},
                               {QStringLiteral("停止"), QStringLiteral("HaltCover")}}) {
        auto* button = actionButton(action.first,
                                    QStringLiteral("cover%1Button").arg(action.second), this);
        cover->addWidget(button);
        connect(button, &QPushButton::clicked, this, [this, action, button] {
            runMethodAsync(action.second, {}, button);
        });
    }
    layout->addLayout(cover);
    auto* light = new QHBoxLayout;
    auto* brightness = new QSpinBox(this);
    brightness->setObjectName(QStringLiteral("calibratorBrightnessSpin"));
    brightness->setRange(0, 65535);
    brightness->setValue(128);
    auto* on = actionButton(tr("设定亮度"), QStringLiteral("calibratorOnButton"), this);
    auto* off = actionButton(tr("熄灭"), QStringLiteral("calibratorOffButton"), this);
    light->addWidget(brightness, 1);
    light->addWidget(on);
    light->addWidget(off);
    layout->addLayout(light);
    connect(on, &QPushButton::clicked, this, [this, brightness, on] {
        runMethodAsync(QStringLiteral("CalibratorOn"), {brightness->value()}, on);
    });
    connect(off, &QPushButton::clicked, this, [this, off] {
        runMethodAsync(QStringLiteral("CalibratorOff"), {}, off);
    });
}

void AscomOperationPanel::buildWeather(QVBoxLayout* layout)
{
    addStatusRow(layout, QStringLiteral("Temperature"), tr("温度"));
    addStatusRow(layout, QStringLiteral("Humidity"), tr("湿度"));
    addStatusRow(layout, QStringLiteral("Pressure"), tr("气压"));
    addStatusRow(layout, QStringLiteral("DewPoint"), tr("露点"));
    addStatusRow(layout, QStringLiteral("WindSpeed"), tr("风速"));
    addStatusRow(layout, QStringLiteral("CloudCover"), tr("云量"));
    auto* refresh = actionButton(tr("刷新传感器"), QStringLiteral("weatherRefreshButton"), this);
    layout->addWidget(refresh);
    connect(refresh, &QPushButton::clicked, this,
            [this, refresh] { runMethodAsync(QStringLiteral("Refresh"), {}, refresh); });
}

void AscomOperationPanel::buildDome(QVBoxLayout* layout)
{
    addStatusRow(layout, QStringLiteral("Azimuth"), tr("方位角"));
    addStatusRow(layout, QStringLiteral("ShutterStatus"), tr("天窗"));
    addStatusRow(layout, QStringLiteral("Slewing"), tr("旋转中"));
    addStatusRow(layout, QStringLiteral("DomePosition"), tr("归位 / 驻停"));
    auto* azimuthRow = new QHBoxLayout;
    auto* azimuth = new QDoubleSpinBox(this);
    azimuth->setObjectName(QStringLiteral("domeAzimuthSpin"));
    azimuth->setRange(0.0, 360.0);
    azimuth->setSuffix(QStringLiteral("°"));
    auto* slew = actionButton(tr("转到"), QStringLiteral("domeSlewButton"), this);
    auto* sync = actionButton(tr("同步"), QStringLiteral("domeSyncButton"), this);
    auto* abort = actionButton(tr("停止"), QStringLiteral("domeAbortButton"), this);
    azimuthRow->addWidget(azimuth, 1);
    azimuthRow->addWidget(slew);
    azimuthRow->addWidget(sync);
    azimuthRow->addWidget(abort);
    layout->addLayout(azimuthRow);
    auto* actions = new QHBoxLayout;
    for (const auto& action : {
             std::pair{QStringLiteral("开天窗"), QStringLiteral("OpenShutter")},
             {QStringLiteral("关天窗"), QStringLiteral("CloseShutter")},
             {QStringLiteral("驻停"), QStringLiteral("Park")},
             {QStringLiteral("回零"), QStringLiteral("FindHome")}}) {
        auto* button = actionButton(action.first,
                                    QStringLiteral("dome%1Button").arg(action.second), this);
        actions->addWidget(button);
        connect(button, &QPushButton::clicked, this, [this, action, button] {
            runMethodAsync(action.second, {}, button);
        });
    }
    layout->addLayout(actions);
    connect(slew, &QPushButton::clicked, this, [this, azimuth, slew] {
        runMethodAsync(QStringLiteral("SlewToAzimuth"), {azimuth->value()}, slew);
    });
    connect(sync, &QPushButton::clicked, this, [this, azimuth, sync] {
        runMethodAsync(QStringLiteral("SyncToAzimuth"), {azimuth->value()}, sync);
    });
    connect(abort, &QPushButton::clicked, this,
            [this, abort] { runMethodAsync(QStringLiteral("AbortSlew"), {}, abort); });
}

void AscomOperationPanel::buildSafety(QVBoxLayout* layout)
{
    auto* safe = addStatusRow(layout, QStringLiteral("IsSafe"), tr("安全状态"));
    safe->setObjectName(QStringLiteral("safetyStateValue"));
    auto* note = new QLabel(tr("安全状态为“不安全”时，自动序列应停止曝光并执行收尾流程。"), this);
    note->setObjectName(QStringLiteral("mutedLabel"));
    note->setWordWrap(true);
    layout->addWidget(note);
}

QVariant AscomOperationPanel::readProperty(const QString& member, bool* ok)
{
    QVariant value;
    QString error;
    const bool success = session_->read(member, &value, &error);
    if (ok) *ok = success;
    if (!success && !error.contains(QStringLiteral("不支持"))) setError(error);
    return value;
}

bool AscomOperationPanel::writeDeviceProperty(const QString& member,
                                               const QVariant& value)
{
    if (session_->busy()) {
        setError(tr("设备正在执行上一条命令，请等待完成"));
        return false;
    }
    QString error;
    const bool success = session_->write(member, value, &error);
    setError(success ? QString{} : error);
    return success;
}

bool AscomOperationPanel::runMethod(const QString& member, const QVariantList& arguments)
{
    if (session_->busy()) {
        setError(tr("设备正在执行上一条命令，请等待完成"));
        return false;
    }
    QString error;
    const bool success = session_->invoke(member, arguments, nullptr, &error);
    setError(success ? QString{} : error);
    return success;
}

void AscomOperationPanel::runMethodAsync(const QString& member,
                                         const QVariantList& arguments,
                                         QPushButton* sourceButton)
{
    if (session_->busy()) {
        if (isEmergencyStopMember(member)) {
            if (sourceButton) sourceButton->setProperty("ascomCommandBusy", true);
            connectionLabel_->setText(tr("正在发送停止命令…"));
            session_->invokeEmergencyAsync(
                member, arguments, this,
                [this, sourceButton](bool success, const QString& error) {
                    if (sourceButton)
                        sourceButton->setProperty("ascomCommandBusy", false);
                    if (!success) setError(error);
                    else {
                        setError({});
                        connectionLabel_->setText(tr("停止命令已发送…"));
                    }
                    refreshNow();
                });
            return;
        }
        setError(tr("设备正在执行上一条命令，请等待完成"));
        return;
    }
    setControlsBusy(true);
    if (sourceButton) {
        sourceButton->setEnabled(false);
        sourceButton->setProperty("ascomCommandBusy", true);
    }
    connectionLabel_->setText(tr("命令执行中…"));
    const auto type = session_->operationType();
    const auto [condition, timeoutMilliseconds] = deviceMethodCompletion(type, member, arguments);
    const bool mountPointingMotion = type == QStringLiteral("Telescope") &&
        (member == QStringLiteral("SlewToCoordinatesAsync") ||
         member == QStringLiteral("SlewToCoordinates") ||
         member == QStringLiteral("SlewToTargetAsync") ||
         member == QStringLiteral("PulseGuide"));
    if (mountPointingMotion && mountMotionHandler_)
        mountMotionHandler_(true);
    session_->invokeAsync(
        member, arguments, this,
        [this, sourceButton, mountPointingMotion](bool success,
                                                  const QString& error) {
            if (mountPointingMotion && mountMotionHandler_)
                mountMotionHandler_(false);
            if (sourceButton) {
                sourceButton->setEnabled(true);
                sourceButton->setProperty("ascomCommandBusy", false);
            }
            setControlsBusy(false);
            setError(success ? QString{} : error);
            refreshNow();
        }, condition, timeoutMilliseconds);
}

void AscomOperationPanel::writeDevicePropertyAsync(
    const QString& member, const QVariant& value, QPushButton* sourceButton)
{
    if (session_->busy()) {
        setError(tr("设备正在执行上一条命令，请等待完成"));
        return;
    }
    setControlsBusy(true);
    if (sourceButton) sourceButton->setProperty("ascomCommandBusy", true);
    connectionLabel_->setText(tr("命令执行中…"));
    DeviceCompletionCondition condition;
    int timeoutMilliseconds = 30'000;
    if (session_->operationType() == QStringLiteral("FilterWheel") &&
        member == QStringLiteral("Position")) {
        condition = {QStringLiteral("Position"), value, 0.0};
        timeoutMilliseconds = 60'000;
    }
    session_->writeAsync(member, value, this,
        [this, sourceButton](bool success, const QString& error) {
            if (sourceButton) sourceButton->setProperty("ascomCommandBusy", false);
            setControlsBusy(false);
            setError(success ? QString{} : error);
            refreshNow();
        }, condition, timeoutMilliseconds);
}

void AscomOperationPanel::setError(const QString& text)
{
    errorLabel_->setText(text);
    errorLabel_->setVisible(!text.isEmpty());
}

bool AscomOperationPanel::isEmergencyStopMember(const QString& member) const
{
    return member == QStringLiteral("AbortSlew") ||
           member == QStringLiteral("HaltCover") ||
           member == QStringLiteral("Halt") ||
           member == QStringLiteral("StopCapture");
}

bool AscomOperationPanel::isEmergencyStopWidget(const QWidget* widget) const
{
    if (!widget) return false;
    const auto name = widget->objectName();
    return name == QStringLiteral("coverHaltCoverButton") ||
           name == QStringLiteral("domeAbortButton") ||
           name == QStringLiteral("mountAbortButton") ||
           name == QStringLiteral("focuserHaltButton") ||
           name == QStringLiteral("rotatorHaltButton") ||
           name == QStringLiteral("phd2StopButton");
}

void AscomOperationPanel::setControlsBusy(bool busy)
{
    if (!controls_) return;
    // Keep the parent enabled: disabling it also disables safety/stop controls even
    // when those child buttons are explicitly enabled.
    controls_->setEnabled(session_->connected());
    if (!session_->connected()) {
        controlsBusy_ = false;
        busyControlStates_.clear();
        return;
    }

    if (busy && !controlsBusy_) {
        busyControlStates_.clear();
        for (auto* widget : controls_->findChildren<QWidget*>()) {
            const bool interactive = qobject_cast<QAbstractButton*>(widget) ||
                                     qobject_cast<QAbstractSpinBox*>(widget) ||
                                     qobject_cast<QComboBox*>(widget);
            if (!interactive) continue;
            busyControlStates_.insert(widget, widget->isEnabled());
            widget->setEnabled(isEmergencyStopWidget(widget));
        }
        controlsBusy_ = true;
        return;
    }
    if (busy) {
        for (auto* widget : controls_->findChildren<QWidget*>()) {
            if (isEmergencyStopWidget(widget)) widget->setEnabled(true);
        }
        return;
    }
    if (!controlsBusy_) return;
    for (auto it = busyControlStates_.cbegin(); it != busyControlStates_.cend(); ++it) {
        if (it.key()) it.key()->setEnabled(it.value());
    }
    busyControlStates_.clear();
    controlsBusy_ = false;
}

void AscomOperationPanel::refreshAscomAsync()
{
    QVector<DeviceQuery> queries;
    const auto property = [&queries](const QString& member) {
        queries.push_back({member, member, {}, false});
    };
    const auto type = session_->operationType();
    if (type == QStringLiteral("FilterWheel")) {
        property(QStringLiteral("Names")); property(QStringLiteral("Position"));
    } else if (type == QStringLiteral("Focuser")) {
        for (const auto& member : {"Position", "IsMoving", "Temperature", "MaxStep", "TempComp"})
            property(QString::fromLatin1(member));
    } else if (type == QStringLiteral("Rotator")) {
        for (const auto& member : {"Position", "TargetPosition", "IsMoving", "Reverse"})
            property(QString::fromLatin1(member));
    } else if (type == QStringLiteral("Telescope")) {
        for (const auto& member : {"RightAscension", "Declination", "Altitude", "Azimuth",
                                   "Slewing", "AtPark", "Tracking", "TrackingRate",
                                   "EquatorialSystem", "GuideRateRightAscension",
                                   "GuideRateDeclination"})
            property(QString::fromLatin1(member));
    } else if (type == QStringLiteral("Guider")) {
        for (const auto& member : {"IsPulseGuiding", "GuideRateRightAscension",
                                   "GuideRateDeclination"})
            property(QString::fromLatin1(member));
    } else if (type == QStringLiteral("Switch")) {
        property(QStringLiteral("MaxSwitch"));
        for (int index = 0; index < switchRowCount_; ++index) {
            const auto add = [&queries, index](const QString& key, const QString& member) {
                queries.push_back({key + QString::number(index), member, {index}, true});
            };
            add(QStringLiteral("Name_"), QStringLiteral("GetSwitchName"));
            add(QStringLiteral("Description_"), QStringLiteral("GetSwitchDescription"));
            add(QStringLiteral("CanWrite_"), QStringLiteral("CanWrite"));
            add(QStringLiteral("Minimum_"), QStringLiteral("MinSwitchValue"));
            add(QStringLiteral("Maximum_"), QStringLiteral("MaxSwitchValue"));
            add(QStringLiteral("Step_"), QStringLiteral("SwitchStep"));
            add(QStringLiteral("Value_"), QStringLiteral("GetSwitchValue"));
            add(QStringLiteral("Boolean_"), QStringLiteral("GetSwitch"));
        }
    } else if (type == QStringLiteral("CoverCalibrator")) {
        for (const auto& member : {"CoverState", "CalibratorState", "Brightness", "MaxBrightness"})
            property(QString::fromLatin1(member));
    } else if (type == QStringLiteral("ObservingConditions")) {
        for (const auto& member : {"Temperature", "Humidity", "Pressure", "DewPoint",
                                   "WindSpeed", "CloudCover"})
            property(QString::fromLatin1(member));
    } else if (type == QStringLiteral("Dome")) {
        for (const auto& member : {"Azimuth", "ShutterStatus", "Slewing", "AtHome", "AtPark"})
            property(QString::fromLatin1(member));
    } else if (type == QStringLiteral("SafetyMonitor")) {
        property(QStringLiteral("IsSafe"));
    }

    auto timer = std::make_shared<QElapsedTimer>();
    timer->start();
    session_->queryAsync(queries, this,
        [this, timer](const DeviceQuerySnapshot& snapshot) {
            refreshLatencyMilliseconds_ = static_cast<int>(timer->elapsed());
            applyAscomSnapshot(snapshot);
            lastRevision_ = session_->revision();
            refreshing_ = false;
            const int base = compact_ ? 1500 : 1000;
            refreshTimer_->setInterval(refreshLatencyMilliseconds_ > 500 ? 5000 :
                                       refreshLatencyMilliseconds_ > 150 ? 2500 : base);
        });
}

void AscomOperationPanel::applyAscomSnapshot(const DeviceQuerySnapshot& snapshot)
{
    const auto has = [&snapshot](const QString& key) { return snapshot.values.contains(key); };
    const auto get = [&snapshot](const QString& key) { return snapshot.values.value(key); };
    const auto set = [this](const QString& key, const QString& text) {
        if (auto* label = statusLabels_.value(key)) label->setText(text);
    };
    const auto type = session_->operationType();
    if (type == QStringLiteral("FilterWheel")) {
        QStringList names = get(QStringLiteral("Names")).toStringList();
        if (names.isEmpty()) for (const auto& item : get(QStringLiteral("Names")).toList()) names << item.toString();
        const int position = get(QStringLiteral("Position")).toInt();
        auto* target = findChild<QComboBox*>(QStringLiteral("filterTargetCombo"));
        if (has(QStringLiteral("Names")) && target && target->count() != names.size()) {
            const QSignalBlocker blocker(target); target->clear(); target->addItems(names);
        }
        set(QStringLiteral("Position"), has(QStringLiteral("Position")) ? QString::number(position + 1) : tr("不支持"));
        set(QStringLiteral("FilterName"), position >= 0 && position < names.size() ? names.at(position) : QStringLiteral("—"));
        if (target && position >= 0 && position < target->count()) { const QSignalBlocker blocker(target); target->setCurrentIndex(position); }
    } else if (type == QStringLiteral("Focuser")) {
        const int position = get(QStringLiteral("Position")).toInt();
        set(QStringLiteral("Position"), has(QStringLiteral("Position")) ? QString::number(position) : tr("不支持"));
        if (auto* target = findChild<QSpinBox*>(QStringLiteral("focuserTargetSpin")); target && has(QStringLiteral("Position")) && !target->hasFocus()) target->setValue(position);
        set(QStringLiteral("IsMoving"), has(QStringLiteral("IsMoving")) ? yesNo(get(QStringLiteral("IsMoving")).toBool()) : tr("不支持"));
        set(QStringLiteral("Temperature"), has(QStringLiteral("Temperature")) ? fixed(get(QStringLiteral("Temperature")).toDouble(), QStringLiteral("°C"), 1) : tr("不支持"));
        const int maximum = get(QStringLiteral("MaxStep")).toInt();
        set(QStringLiteral("MaxStep"), has(QStringLiteral("MaxStep")) ? QString::number(maximum) : tr("不支持"));
        if (auto* target = findChild<QSpinBox*>(QStringLiteral("focuserTargetSpin")); target && has(QStringLiteral("MaxStep"))) target->setMaximum(maximum);
        if (auto* check = findChild<QCheckBox*>(QStringLiteral("focuserTempCompCheck"))) { check->setEnabled(has(QStringLiteral("TempComp"))); if (has(QStringLiteral("TempComp"))) check->setChecked(get(QStringLiteral("TempComp")).toBool()); }
    } else if (type == QStringLiteral("Rotator")) {
        set(QStringLiteral("Position"), has(QStringLiteral("Position")) ? fixed(get(QStringLiteral("Position")).toDouble(), QStringLiteral("°")) : tr("不支持"));
        set(QStringLiteral("TargetPosition"), has(QStringLiteral("TargetPosition")) ? fixed(get(QStringLiteral("TargetPosition")).toDouble(), QStringLiteral("°")) : tr("不支持"));
        set(QStringLiteral("IsMoving"), has(QStringLiteral("IsMoving")) ? yesNo(get(QStringLiteral("IsMoving")).toBool()) : tr("不支持"));
        if (auto* check = findChild<QCheckBox*>(QStringLiteral("rotatorReverseCheck"))) { check->setEnabled(has(QStringLiteral("Reverse"))); if (has(QStringLiteral("Reverse"))) check->setChecked(get(QStringLiteral("Reverse")).toBool()); }
    } else if (type == QStringLiteral("Telescope")) {
        set(QStringLiteral("Coordinates"), has(QStringLiteral("RightAscension")) && has(QStringLiteral("Declination")) ? QStringLiteral("%1 h / %2°").arg(get(QStringLiteral("RightAscension")).toDouble(), 0, 'f', 3).arg(get(QStringLiteral("Declination")).toDouble(), 0, 'f', 2) : tr("不支持"));
        set(QStringLiteral("Horizontal"), has(QStringLiteral("Altitude")) && has(QStringLiteral("Azimuth")) ? QStringLiteral("%1° / %2°").arg(get(QStringLiteral("Altitude")).toDouble(), 0, 'f', 1).arg(get(QStringLiteral("Azimuth")).toDouble(), 0, 'f', 1) : tr("不支持"));
        static const QStringList coordinateSystems{
            tr("其他/未知"), tr("当前站点/日期"), tr("J2000"), tr("J2050"), tr("B1950")};
        if (has(QStringLiteral("EquatorialSystem"))) {
            const int system = get(QStringLiteral("EquatorialSystem")).toInt();
            setProperty("mountEquatorialSystem", system);
            set(QStringLiteral("EquatorialSystem"),
                system >= 0 && system < coordinateSystems.size()
                    ? coordinateSystems.at(system) : QString::number(system));
        } else set(QStringLiteral("EquatorialSystem"), tr("驱动未报告"));
        if (has(QStringLiteral("GuideRateRightAscension")) &&
            has(QStringLiteral("GuideRateDeclination"))) {
            constexpr double siderealDegreesPerSecond = 360.0 / 86164.0905;
            const double raRate = get(QStringLiteral("GuideRateRightAscension")).toDouble();
            const double decRate = get(QStringLiteral("GuideRateDeclination")).toDouble();
            set(QStringLiteral("GuideRates"),
                QStringLiteral("%1× / %2×")
                    .arg(raRate / siderealDegreesPerSecond, 0, 'f', 2)
                    .arg(decRate / siderealDegreesPerSecond, 0, 'f', 2));
        } else set(QStringLiteral("GuideRates"), tr("驱动未报告"));
        set(QStringLiteral("Slewing"), has(QStringLiteral("Slewing")) ? yesNo(get(QStringLiteral("Slewing")).toBool()) : tr("不支持"));
        set(QStringLiteral("AtPark"), has(QStringLiteral("AtPark")) ? yesNo(get(QStringLiteral("AtPark")).toBool()) : tr("不支持"));
        // Current coordinates belong only in the read-only status row.  Never
        // overwrite the pending target editors during polling: doing so erased
        // freshly selected dynamic Sun/Moon/planet coordinates before the
        // operator could press “指向”.  “取当前” is now the explicit copy action.
        if (auto* check = findChild<QCheckBox*>(QStringLiteral("mountTrackingCheck"))) { check->setEnabled(has(QStringLiteral("Tracking"))); if (has(QStringLiteral("Tracking"))) check->setChecked(get(QStringLiteral("Tracking")).toBool()); }
        if (auto* combo = findChild<QComboBox*>(QStringLiteral("mountTrackingRateCombo"))) { combo->setEnabled(has(QStringLiteral("TrackingRate"))); const int index = combo->findData(get(QStringLiteral("TrackingRate")).toInt()); if (index >= 0) combo->setCurrentIndex(index); }
    } else if (type == QStringLiteral("Guider")) {
        set(QStringLiteral("GuiderSource"), tr("ASCOM PulseGuide"));
        set(QStringLiteral("PHD2State"), tr("不适用")); set(QStringLiteral("PHD2Settle"), tr("不适用"));
        set(QStringLiteral("IsPulseGuiding"), has(QStringLiteral("IsPulseGuiding")) ? yesNo(get(QStringLiteral("IsPulseGuiding")).toBool()) : tr("不支持"));
        set(QStringLiteral("GuideRates"), has(QStringLiteral("GuideRateRightAscension")) && has(QStringLiteral("GuideRateDeclination")) ? QStringLiteral("%1 / %2").arg(get(QStringLiteral("GuideRateRightAscension")).toDouble(), 0, 'f', 2).arg(get(QStringLiteral("GuideRateDeclination")).toDouble(), 0, 'f', 2) : tr("不支持"));
    } else if (type == QStringLiteral("Switch")) {
        if (has(QStringLiteral("MaxSwitch"))) { const int count = std::clamp(get(QStringLiteral("MaxSwitch")).toInt(), 0, 256); if (count != switchRowCount_) rebuildSwitchRows(count); }
        double voltage = std::numeric_limits<double>::quiet_NaN();
        double current = std::numeric_limits<double>::quiet_NaN();
        double ambient = std::numeric_limits<double>::quiet_NaN();
        double dewPoint = std::numeric_limits<double>::quiet_NaN();
        QStringList measuredChannels;
        for (int index = 0; index < switchRowCount_; ++index) {
            auto* name = findChild<QLabel*>(QStringLiteral("switchName_%1").arg(index));
            auto* toggle = findChild<QCheckBox*>(QStringLiteral("switchToggle_%1").arg(index));
            auto* numeric = findChild<QDoubleSpinBox*>(QStringLiteral("switchValue_%1").arg(index));
            const auto key = [index](const char* prefix) { return QString::fromLatin1(prefix) + QString::number(index); };
            if (has(key("Name_"))) name->setText(get(key("Name_")).toString());
            if (has(key("Description_"))) name->setToolTip(get(key("Description_")).toString());
            const bool canWrite = !has(key("CanWrite_")) || get(key("CanWrite_")).toBool();
            const bool numericAvailable = has(key("Minimum_")) && has(key("Maximum_")) && has(key("Step_")) && has(key("Value_"));
            const auto channelName = has(key("Name_")) ? get(key("Name_")).toString() : QString{};
            const auto foldedName = channelName.toCaseFolded();
            if (numericAvailable) {
                const double measured = get(key("Value_")).toDouble();
                measuredChannels << QStringLiteral("%1 %2").arg(channelName).arg(measured, 0, 'f', 3);
                if (foldedName.contains(QStringLiteral("voltage")) ||
                    foldedName.contains(QStringLiteral("volt")) ||
                    foldedName.contains(QStringLiteral("电压"))) voltage = measured;
                if (foldedName.contains(QStringLiteral("current")) ||
                    foldedName.contains(QStringLiteral("amp")) ||
                    foldedName.contains(QStringLiteral("电流"))) current = measured;
                if (foldedName.contains(QStringLiteral("dew")) ||
                    foldedName.contains(QStringLiteral("露点"))) dewPoint = measured;
                else if (foldedName.contains(QStringLiteral("ambient")) ||
                         foldedName.contains(QStringLiteral("temperature")) ||
                         foldedName.contains(QStringLiteral("温度"))) ambient = measured;
            }
            toggle->setProperty("numericSwitchApi", numericAvailable);
            toggle->setProperty("minimumSwitchValue", get(key("Minimum_")));
            toggle->setProperty("maximumSwitchValue", get(key("Maximum_")));
            const bool analog = numericAvailable && get(key("Maximum_")).toDouble() - get(key("Minimum_")).toDouble() > get(key("Step_")).toDouble() + 1e-9;
            if (analog) { numeric->setVisible(true); toggle->setVisible(false); numeric->setEnabled(canWrite); numeric->setRange(get(key("Minimum_")).toDouble(), get(key("Maximum_")).toDouble()); numeric->setSingleStep(std::max(0.001, get(key("Step_")).toDouble())); numeric->setValue(get(key("Value_")).toDouble()); }
            else { numeric->setVisible(false); toggle->setVisible(true); toggle->setEnabled(canWrite); if (numericAvailable) toggle->setChecked(get(key("Value_")).toDouble() > (get(key("Minimum_")).toDouble() + get(key("Maximum_")).toDouble()) * 0.5); else if (has(key("Boolean_"))) toggle->setChecked(get(key("Boolean_")).toBool()); }
        }
        const bool hasPower = std::isfinite(voltage) && std::isfinite(current);
        const bool hasDew = std::isfinite(ambient) && std::isfinite(dewPoint);
        if (hasPower || hasDew) {
            PowerTelemetrySample sample;
            sample.ambientTemperature = ambient;
            sample.dewPoint = dewPoint;
            if (hasPower) sample.channels.push_back({"bus", voltage, current, true});
            powerHistory_.append(std::move(sample));
            const auto summary = powerHistory_.latestSummary();
            QStringList summaryParts;
            if (hasPower) summaryParts << tr("总功率 %1 W（%2 V / %3 A）")
                .arg(summary.totalWatts, 0, 'f', 2).arg(voltage, 0, 'f', 2).arg(current, 0, 'f', 2);
            if (hasDew) summaryParts << tr("露点余量 %1°C%2")
                .arg(summary.dewMargin, 0, 'f', 1).arg(summary.dewRisk ? tr("（风险）") : QString{});
            powerSummaryLabel_->setText(summaryParts.join(QStringLiteral(" · ")));
            powerSummaryLabel_->setVisible(true);
            double minimumWatts = std::numeric_limits<double>::infinity();
            double maximumWatts = 0.0;
            for (const auto& historySample : powerHistory_.samples()) {
                if (historySample.channels.empty()) continue;
                const auto& channel = historySample.channels.front();
                const double watts = channel.voltage * channel.current;
                minimumWatts = std::min(minimumWatts, watts);
                maximumWatts = std::max(maximumWatts, watts);
            }
            if (std::isfinite(minimumWatts)) {
                powerHistoryLabel_->setText(tr("历史 %1 点 · 功率范围 %2–%3 W")
                    .arg(powerHistory_.samples().size()).arg(minimumWatts, 0, 'f', 2)
                    .arg(maximumWatts, 0, 'f', 2));
                powerHistoryLabel_->setVisible(true);
            }
        } else {
            powerSummaryLabel_->hide();
            powerHistoryLabel_->hide();
        }
    } else if (type == QStringLiteral("CoverCalibrator")) {
        set(QStringLiteral("CoverState"), has(QStringLiteral("CoverState")) ? coverStateText(get(QStringLiteral("CoverState")).toInt()) : tr("不支持"));
        set(QStringLiteral("CalibratorState"), has(QStringLiteral("CalibratorState")) ? coverStateText(get(QStringLiteral("CalibratorState")).toInt()) : tr("不支持"));
        set(QStringLiteral("Brightness"), has(QStringLiteral("Brightness")) ? QString::number(get(QStringLiteral("Brightness")).toInt()) : tr("不支持"));
        if (has(QStringLiteral("MaxBrightness"))) if (auto* spin = findChild<QSpinBox*>(QStringLiteral("calibratorBrightnessSpin"))) spin->setMaximum(get(QStringLiteral("MaxBrightness")).toInt());
    } else if (type == QStringLiteral("ObservingConditions")) {
        const struct { const char* key; const char* unit; int decimals; } items[] = {{"Temperature", "°C", 1}, {"Humidity", "%", 0}, {"Pressure", "hPa", 1}, {"DewPoint", "°C", 1}, {"WindSpeed", "m/s", 1}, {"CloudCover", "%", 0}};
        for (const auto& item : items) { const auto key = QString::fromLatin1(item.key); set(key, has(key) ? fixed(get(key).toDouble(), QString::fromUtf8(item.unit), item.decimals) : tr("不支持")); }
    } else if (type == QStringLiteral("Dome")) {
        set(QStringLiteral("Azimuth"), has(QStringLiteral("Azimuth")) ? fixed(get(QStringLiteral("Azimuth")).toDouble(), QStringLiteral("°"), 1) : tr("不支持"));
        set(QStringLiteral("ShutterStatus"), has(QStringLiteral("ShutterStatus")) ? shutterStateText(get(QStringLiteral("ShutterStatus")).toInt()) : tr("不支持"));
        set(QStringLiteral("Slewing"), has(QStringLiteral("Slewing")) ? yesNo(get(QStringLiteral("Slewing")).toBool()) : tr("不支持"));
        set(QStringLiteral("DomePosition"), tr("归零 %1 / 驻停 %2").arg(has(QStringLiteral("AtHome")) ? yesNo(get(QStringLiteral("AtHome")).toBool()) : tr("不支持"), has(QStringLiteral("AtPark")) ? yesNo(get(QStringLiteral("AtPark")).toBool()) : tr("不支持")));
    } else if (type == QStringLiteral("SafetyMonitor")) {
        const bool safe = get(QStringLiteral("IsSafe")).toBool();
        set(QStringLiteral("IsSafe"), has(QStringLiteral("IsSafe")) ? (safe ? tr("安全") : tr("不安全")) : tr("读取失败"));
        if (auto* label = statusLabels_.value(QStringLiteral("IsSafe"))) label->setProperty("safe", safe && has(QStringLiteral("IsSafe")));
    }
    connectionLabel_->setText(tr("已连接 · 刷新 %1 ms").arg(refreshLatencyMilliseconds_));
}

void AscomOperationPanel::refreshNow()
{
    if (session_->operationType() == QStringLiteral("Focuser")) refreshFocuserSteps();
    if (refreshing_) return;
    session_->refreshActionTimeout();
    if (session_->busy() || mountJogActive_) {
        setControlsBusy(true);
        const auto action = session_->actionSnapshot();
        connectionLabel_->setText(
            mountJogActive_
                ? tr("轴移动中 · 可点停止")
                : action.phase == DeviceActionPhase::TimedOut
                ? tr("命令已超时，等待驱动返回…")
                : tr("命令执行中…"));
        return;
    }
    refreshing_ = true;
    const bool connected = session_->connected();
    setControlsBusy(false);
    controls_->setEnabled(connected);
    if (!connected) {
        mountRatesRequested_ = false;
        primaryAxisRates_.clear();
        secondaryAxisRates_.clear();
    } else if (session_->operationType() == QStringLiteral("Telescope")) {
        requestMountAxisRates();
    }
    connectionLabel_->setText(connected ? tr("已连接") : tr("未连接"));
    connectionLabel_->setProperty("connected", connected);
    style()->unpolish(connectionLabel_);
    style()->polish(connectionLabel_);
    if (!connected) {
        for (auto* label : statusLabels_) label->setText(QStringLiteral("—"));
        refreshing_ = false;
        return;
    }

    if (session_->backendKind() == QStringLiteral("ascom")) {
        refreshAscomAsync();
        return;
    }

    const auto type = session_->operationType();
    auto set = [this](const QString& key, const QString& text) {
        if (auto* label = statusLabels_.value(key)) label->setText(text);
    };
    auto read = [this](const QString& member, bool* ok = nullptr) {
        return readProperty(member, ok);
    };
    if (type == QStringLiteral("FilterWheel")) {
        bool namesOk = false;
        const auto namesValue = read(QStringLiteral("Names"), &namesOk);
        QStringList names = namesValue.toStringList();
        if (names.isEmpty()) {
            for (const auto& item : namesValue.toList()) names.push_back(item.toString());
        }
        bool positionOk = false;
        const int position = read(QStringLiteral("Position"), &positionOk).toInt();
        auto* target = findChild<QComboBox*>(QStringLiteral("filterTargetCombo"));
        if (namesOk && target && target->count() != names.size()) {
            const QSignalBlocker blocker(target);
            target->clear();
            target->addItems(names);
        }
        set(QStringLiteral("Position"), positionOk ? QString::number(position + 1) : tr("不支持"));
        set(QStringLiteral("FilterName"), positionOk && position >= 0 && position < names.size()
                                                  ? names.at(position) : QStringLiteral("—"));
        if (target && positionOk && position >= 0 && position < target->count()) {
            const QSignalBlocker blocker(target);
            target->setCurrentIndex(position);
        }
    } else if (type == QStringLiteral("Focuser")) {
        bool ok = false;
        const int position = read(QStringLiteral("Position"), &ok).toInt();
        set(QStringLiteral("Position"), ok ? QString::number(position) : tr("相对式电调"));
        if (auto* target = findChild<QSpinBox*>(QStringLiteral("focuserTargetSpin")); ok) {
            if (!target->hasFocus()) target->setValue(position);
        }
        const auto moving = read(QStringLiteral("IsMoving"), &ok);
        set(QStringLiteral("IsMoving"), ok ? yesNo(moving.toBool()) : tr("不支持"));
        const auto temperature = read(QStringLiteral("Temperature"), &ok);
        set(QStringLiteral("Temperature"), ok ? fixed(temperature.toDouble(), QStringLiteral("°C"), 1)
                                                : tr("不支持"));
        const int maximum = read(QStringLiteral("MaxStep"), &ok).toInt();
        set(QStringLiteral("MaxStep"), ok ? QString::number(maximum) : tr("不支持"));
        if (auto* target = findChild<QSpinBox*>(QStringLiteral("focuserTargetSpin")); ok)
            target->setMaximum(maximum);
        const auto tempComp = read(QStringLiteral("TempComp"), &ok);
        if (auto* check = findChild<QCheckBox*>(QStringLiteral("focuserTempCompCheck"))) {
            check->setEnabled(ok);
            if (ok) check->setChecked(tempComp.toBool());
        }
    } else if (type == QStringLiteral("Rotator")) {
        bool ok = false;
        set(QStringLiteral("Position"), fixed(read(QStringLiteral("Position"), &ok).toDouble(), QStringLiteral("°")));
        set(QStringLiteral("TargetPosition"), fixed(read(QStringLiteral("TargetPosition"), &ok).toDouble(), QStringLiteral("°")));
        set(QStringLiteral("IsMoving"), yesNo(read(QStringLiteral("IsMoving"), &ok).toBool()));
        const auto reverse = read(QStringLiteral("Reverse"), &ok);
        if (auto* check = findChild<QCheckBox*>(QStringLiteral("rotatorReverseCheck"))) {
            check->setEnabled(ok);
            if (ok) check->setChecked(reverse.toBool());
        }
    } else if (type == QStringLiteral("Telescope")) {
        bool ok = false;
        const double ra = read(QStringLiteral("RightAscension"), &ok).toDouble();
        const double dec = read(QStringLiteral("Declination"), &ok).toDouble();
        set(QStringLiteral("Coordinates"), QStringLiteral("%1 h / %2°").arg(ra, 0, 'f', 3).arg(dec, 0, 'f', 2));
        const double alt = read(QStringLiteral("Altitude"), &ok).toDouble();
        const double az = read(QStringLiteral("Azimuth"), &ok).toDouble();
        set(QStringLiteral("Horizontal"), QStringLiteral("%1° / %2°").arg(alt, 0, 'f', 1).arg(az, 0, 'f', 1));
        set(QStringLiteral("Slewing"), yesNo(read(QStringLiteral("Slewing"), &ok).toBool()));
        set(QStringLiteral("AtPark"), yesNo(read(QStringLiteral("AtPark"), &ok).toBool()));
        // Keep the operator's pending target untouched here as well as in the
        // ASCOM async snapshot path above.  Simulator/internal backends use
        // this synchronous refresh branch, and used to erase a freshly loaded
        // dynamic Sun/Moon/planet coordinate on the next one-second poll.
        // The read-only Coordinates row displays the live mount position;
        // copying it into the target editors is an explicit “取当前” action.
        const auto tracking = read(QStringLiteral("Tracking"), &ok);
        if (auto* check = findChild<QCheckBox*>(QStringLiteral("mountTrackingCheck"))) {
            check->setEnabled(ok);
            if (ok) check->setChecked(tracking.toBool());
        }
        const int trackingRate = read(QStringLiteral("TrackingRate"), &ok).toInt();
        if (auto* combo = findChild<QComboBox*>(QStringLiteral("mountTrackingRateCombo"))) {
            combo->setEnabled(ok);
            if (ok) {
                const int index = combo->findData(trackingRate);
                if (index >= 0) combo->setCurrentIndex(index);
            }
        }
    } else if (type == QStringLiteral("Guider")) {
        QString source;
        const bool phd2 = session_->backendKind() == QStringLiteral("phd2");
        if (phd2) {
            source = tr("PHD2 本机服务");
            bool stateOk = false;
            const auto state = read(QStringLiteral("PHD2State"), &stateOk).toString();
            set(QStringLiteral("PHD2State"), stateOk ? state : tr("读取失败"));
            bool settleOk = false;
            const auto settle = read(QStringLiteral("PHD2SettleSummary"),
                                     &settleOk).toString();
            set(QStringLiteral("PHD2Settle"), settleOk ? settle : tr("读取失败"));
        } else if (session_->backendKind().startsWith(QStringLiteral("internal-"))) {
            source = read(QStringLiteral("PHD2State")).toString();
            set(QStringLiteral("PHD2State"), tr("不适用"));
            set(QStringLiteral("PHD2Settle"), tr("不适用"));
        } else {
            source = tr("ASCOM PulseGuide");
            set(QStringLiteral("PHD2State"), tr("不适用"));
            set(QStringLiteral("PHD2Settle"), tr("不适用"));
        }
        set(QStringLiteral("GuiderSource"), source);
        bool ok = false;
        set(QStringLiteral("IsPulseGuiding"), yesNo(read(QStringLiteral("IsPulseGuiding"), &ok).toBool()));
        const double ra = read(QStringLiteral("GuideRateRightAscension"), &ok).toDouble();
        const double dec = read(QStringLiteral("GuideRateDeclination"), &ok).toDouble();
        set(QStringLiteral("GuideRates"), QStringLiteral("%1 / %2").arg(ra, 0, 'f', 2).arg(dec, 0, 'f', 2));
        QString settleStatus;
        if (phd2) {
            settleStatus = read(QStringLiteral("PHD2SettleStatus")).toString();
        }
        for (const auto& name : {QStringLiteral("phd2GuideButton"),
                                 QStringLiteral("phd2DitherButton"),
                                 QStringLiteral("phd2StopButton")}) {
            if (auto* button = findChild<QPushButton*>(name)) {
                button->setVisible(phd2);
                button->setEnabled(name == QStringLiteral("phd2StopButton") ||
                                   settleStatus != QStringLiteral("pending"));
            }
        }
        for (int direction = 0; direction < 4; ++direction) {
            if (auto* button = findChild<QPushButton*>(
                    QStringLiteral("guidePulse_%1").arg(direction))) {
                button->setVisible(!phd2);
            }
        }
    } else if (type == QStringLiteral("Switch")) {
        bool ok = false;
        const int count = std::clamp(read(QStringLiteral("MaxSwitch"), &ok).toInt(), 0, 256);
        if (ok && count != switchRowCount_) rebuildSwitchRows(count);
        for (int index = 0; index < switchRowCount_; ++index) {
            auto* name = findChild<QLabel*>(QStringLiteral("switchName_%1").arg(index));
            auto* toggle = findChild<QCheckBox*>(QStringLiteral("switchToggle_%1").arg(index));
            auto* numeric = findChild<QDoubleSpinBox*>(QStringLiteral("switchValue_%1").arg(index));
            QVariant value;
            QString error;
            if (session_->invoke(QStringLiteral("GetSwitchName"), {index}, &value, &error)) name->setText(value.toString());
            if (session_->invoke(QStringLiteral("GetSwitchDescription"), {index}, &value, &error)) {
                name->setToolTip(value.toString());
            }
            bool canWrite = true;
            if (session_->invoke(QStringLiteral("CanWrite"), {index}, &value, &error)) {
                canWrite = value.toBool();
            }
            QVariant minimumValue;
            QVariant maximumValue;
            QVariant stepValue;
            QVariant currentValue;
            const bool numericAvailable =
                session_->invoke(QStringLiteral("MinSwitchValue"), {index}, &minimumValue, &error) &&
                session_->invoke(QStringLiteral("MaxSwitchValue"), {index}, &maximumValue, &error) &&
                session_->invoke(QStringLiteral("SwitchStep"), {index}, &stepValue, &error) &&
                session_->invoke(QStringLiteral("GetSwitchValue"), {index}, &currentValue, &error);
            toggle->setProperty("numericSwitchApi", numericAvailable);
            toggle->setProperty("minimumSwitchValue", minimumValue);
            toggle->setProperty("maximumSwitchValue", maximumValue);
            const double numericSpan = maximumValue.toDouble() - minimumValue.toDouble();
            const bool analogChannel = numericAvailable &&
                                       numericSpan > stepValue.toDouble() + 1e-9;
            if (analogChannel && numeric) {
                numeric->setVisible(true);
                toggle->setVisible(false);
                numeric->setEnabled(canWrite);
                numeric->setRange(minimumValue.toDouble(), maximumValue.toDouble());
                numeric->setSingleStep(std::max(0.001, stepValue.toDouble()));
                numeric->setValue(currentValue.toDouble());
                name->setText(tr("%1  ·  %2").arg(name->text()).arg(currentValue.toDouble(), 0, 'f', 2));
            } else {
                if (numeric) numeric->setVisible(false);
                toggle->setVisible(true);
                if (numericAvailable) {
                    const double midpoint =
                        (minimumValue.toDouble() + maximumValue.toDouble()) * 0.5;
                    toggle->setChecked(currentValue.toDouble() > midpoint);
                } else if (session_->invoke(QStringLiteral("GetSwitch"), {index},
                                            &value, &error)) {
                    toggle->setChecked(value.toBool());
                }
                toggle->setEnabled(canWrite);
                if (numericAvailable) {
                    name->setText(tr("%1  ·  %2").arg(name->text())
                                      .arg(currentValue.toDouble(), 0, 'f', 0));
                }
            }
        }
    } else if (type == QStringLiteral("CoverCalibrator")) {
        bool ok = false;
        set(QStringLiteral("CoverState"), coverStateText(read(QStringLiteral("CoverState"), &ok).toInt()));
        set(QStringLiteral("CalibratorState"), coverStateText(read(QStringLiteral("CalibratorState"), &ok).toInt()));
        set(QStringLiteral("Brightness"), QString::number(read(QStringLiteral("Brightness"), &ok).toInt()));
        const int maximum = read(QStringLiteral("MaxBrightness"), &ok).toInt();
        if (ok) findChild<QSpinBox*>(QStringLiteral("calibratorBrightnessSpin"))->setMaximum(maximum);
    } else if (type == QStringLiteral("ObservingConditions")) {
        bool ok = false;
        set(QStringLiteral("Temperature"), fixed(read(QStringLiteral("Temperature"), &ok).toDouble(), QStringLiteral("°C"), 1));
        set(QStringLiteral("Humidity"), fixed(read(QStringLiteral("Humidity"), &ok).toDouble(), QStringLiteral("%"), 0));
        set(QStringLiteral("Pressure"), fixed(read(QStringLiteral("Pressure"), &ok).toDouble(), QStringLiteral("hPa"), 1));
        set(QStringLiteral("DewPoint"), fixed(read(QStringLiteral("DewPoint"), &ok).toDouble(), QStringLiteral("°C"), 1));
        set(QStringLiteral("WindSpeed"), fixed(read(QStringLiteral("WindSpeed"), &ok).toDouble(), QStringLiteral("m/s"), 1));
        set(QStringLiteral("CloudCover"), fixed(read(QStringLiteral("CloudCover"), &ok).toDouble(), QStringLiteral("%"), 0));
    } else if (type == QStringLiteral("Dome")) {
        bool azimuthOk = false;
        const auto azimuth = read(QStringLiteral("Azimuth"), &azimuthOk);
        set(QStringLiteral("Azimuth"),
            azimuthOk ? fixed(azimuth.toDouble(), QStringLiteral("°"), 1)
                      : tr("不支持"));
        bool shutterOk = false;
        const auto shutter = read(QStringLiteral("ShutterStatus"), &shutterOk);
        set(QStringLiteral("ShutterStatus"),
            shutterOk ? shutterStateText(shutter.toInt()) : tr("不支持"));
        bool slewingOk = false;
        const auto slewing = read(QStringLiteral("Slewing"), &slewingOk);
        set(QStringLiteral("Slewing"),
            slewingOk ? yesNo(slewing.toBool()) : tr("不支持"));
        bool homeOk = false;
        const bool home = read(QStringLiteral("AtHome"), &homeOk).toBool();
        bool parkOk = false;
        const bool park = read(QStringLiteral("AtPark"), &parkOk).toBool();
        const auto homeText = homeOk ? yesNo(home) : tr("不支持");
        const auto parkText = parkOk ? yesNo(park) : tr("不支持");
        set(QStringLiteral("DomePosition"),
            tr("回零 %1 / 驻停 %2").arg(homeText, parkText));
    } else if (type == QStringLiteral("SafetyMonitor")) {
        bool ok = false;
        const bool safe = read(QStringLiteral("IsSafe"), &ok).toBool();
        set(QStringLiteral("IsSafe"), ok ? (safe ? tr("安全") : tr("不安全")) : tr("读取失败"));
        if (auto* label = statusLabels_.value(QStringLiteral("IsSafe"))) label->setProperty("safe", safe && ok);
    }
    lastRevision_ = session_->revision();
    refreshing_ = false;
}

} // namespace planetcapture::ui
