#include "main_window.hpp"
#include "ascom_device_session.hpp"
#include "planetcapture/core/logging.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QJsonArray>
#include <QLabel>
#include <QSettings>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace planetcapture::ui {
QWidget* MainWindow::createGuideDriftControls(QWidget* parent)
{
    guideDriftConfig_ = new QWidget(parent);
    auto* box = new QVBoxLayout(guideDriftConfig_);
    box->setContentsMargins(0, 0, 0, 0);
    guideDriftEnabled_ = new QCheckBox(tr("启用周期漂移（Drizzle）"), guideDriftConfig_);
    guideDriftEnabled_->setObjectName("guideDriftEnabled");
    box->addWidget(guideDriftEnabled_);
    auto* fields = new QWidget(guideDriftConfig_);
    auto* form = new QFormLayout(fields);
    form->setContentsMargins(0, 0, 0, 0);
    guideDriftPattern_ = new QComboBox(fields);
    guideDriftPattern_->setObjectName("guideDriftPattern");
    for (const auto& [name, pattern] : {std::pair{tr("圆形"), GuideDriftPattern::Circle},
             {tr("水平往返"), GuideDriftPattern::Horizontal}, {tr("垂直往返"), GuideDriftPattern::Vertical},
             {tr("菱形"), GuideDriftPattern::Diamond}})
        guideDriftPattern_->addItem(name, static_cast<int>(pattern));
    guideDriftDistance_ = new QDoubleSpinBox(fields);
    guideDriftDistance_->setObjectName("guideDriftDistance");
    guideDriftDistance_->setRange(0.05, 1024.);
    guideDriftDistance_->setSingleStep(0.25);
    guideDriftDistance_->setSuffix(tr(" px"));
    guideDriftDistance_->setToolTip(tr("相对启动锁点的最大偏移，单位为当前导星画面的像素。靠近画面或局部搜索框边缘时自动缩小。"));
    guideDriftSpeed_ = new QDoubleSpinBox(fields);
    guideDriftSpeed_->setObjectName("guideDriftSpeed");
    guideDriftSpeed_->setDecimals(3);
    guideDriftSpeed_->setRange(0.001, 20.);
    guideDriftSpeed_->setSingleStep(0.05);
    guideDriftSpeed_->setSuffix(tr(" px/s"));
    form->addRow(tr("轨迹"), guideDriftPattern_);
    form->addRow(tr("最大漂移距离"), guideDriftDistance_);
    form->addRow(tr("目标速度"), guideDriftSpeed_);
    auto* period = new QLabel(fields);
    period->setWordWrap(true);
    period->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    form->addRow(period);
    box->addWidget(fields);
    QSettings settings;
    guideDriftEnabled_->setChecked(settings.value("guiding/drift/enabled", false).toBool());
    guideDriftPattern_->setCurrentIndex(std::max(0, guideDriftPattern_->findData(settings.value("guiding/drift/pattern", 0))));
    guideDriftDistance_->setValue(settings.value("guiding/drift/radius", std::max(3., 2. * guideMinimumMove_->value())).toDouble());
    guideDriftSpeed_->setValue(settings.value("guiding/drift/speed", 0.2).toDouble());
    fields->setVisible(guideDriftEnabled_->isChecked());
    const auto refresh = [this, period] {
        GuideDriftPath path;
        const double dist = guideDriftDistance_->value();
        path.start(static_cast<GuideDriftPattern>(guideDriftPattern_->currentData().toInt()), dist,
                   guideDriftSpeed_->value(), dist, dist);
        QString text = tr("每周期 %1 秒").arg(path.periodSeconds(), 0, 'f', 1);
        if (guideDetectionControl_->currentIndex() != 2 && dist <= guideMinimumMove_->value())
            text += tr(" · 距离在导星死区内，可能不会产生位移");
        period->setText(text);
    };
    connect(guideDriftEnabled_, &QCheckBox::toggled, fields, [fields](bool on) {
        fields->setVisible(on);
        QSettings{}.setValue("guiding/drift/enabled", on);
    });
    connect(guideDriftPattern_, &QComboBox::currentIndexChanged, this, [this, refresh] {
        QSettings{}.setValue("guiding/drift/pattern", guideDriftPattern_->currentData()); refresh();
    });
    connect(guideDriftDistance_, &QDoubleSpinBox::valueChanged, this, [refresh](double value) {
        QSettings{}.setValue("guiding/drift/radius", value); refresh();
    });
    connect(guideDriftSpeed_, &QDoubleSpinBox::valueChanged, this, [refresh](double value) {
        QSettings{}.setValue("guiding/drift/speed", value); refresh();
    });
    connect(guideMinimumMove_, &QDoubleSpinBox::valueChanged, this, refresh);
    connect(guideDetectionControl_, &QComboBox::currentIndexChanged, this, refresh);
    refresh();
    phd2DriftTimer_ = new QTimer(this);
    phd2DriftTimer_->setInterval(250);
    connect(phd2DriftTimer_, &QTimer::timeout, this, &MainWindow::updatePhd2GuideDrift);
    return guideDriftConfig_;
}

void MainWindow::setGuideConfigurationLocked(bool locked)
{
    guideDetectionControl_->setEnabled(!locked);
    guideDriftConfig_->setEnabled(!locked);
    if (!locked) {
        phd2DriftTimer_->stop();
        guideDrift_.pause();
        guideSurfaceReference_.store({});
        ++guideRunId_;
    }
}

void MainWindow::startGuideDrift(double x, double y, const QRectF& allowed)
{
    const double rx = std::min(x - allowed.left(), allowed.right() - x);
    const double ry = std::min(y - allowed.top(), allowed.bottom() - y);
    guideDrift_.start(static_cast<GuideDriftPattern>(guideDriftPattern_->currentData().toInt()),
                      guideDriftEnabled_->isChecked() ? guideDriftDistance_->value() : 0.,
                      guideDriftSpeed_->value(), rx, ry);
    guideLastAcceptedOffset_ = {};
    guidePulseOffset_ = {};
    if (guideDriftEnabled_->isChecked())
        Logger::instance().write(LogLevel::Info, "guiding.drift",
            tr("%1：锁点 (%2, %3)，实际半径 %4 px，目标速度 %5 px/s，周期 %6 s")
                .arg(guideDriftPattern_->currentText()).arg(x).arg(y).arg(guideDrift_.radius())
                .arg(guideDriftSpeed_->value()).arg(guideDrift_.periodSeconds()).toStdString());
}
void MainWindow::updatePhd2GuideDrift()
{
    const auto session = primaryGuiderSession_;
    if (!guidingActive_ || !guideDriftEnabled_->isChecked() || guideDetectionControl_->currentIndex() != 2) {
        phd2DriftTimer_->stop();
        return;
    }
    const auto fail = [this](const QString& error) {
        phd2DriftTimer_->stop();
        guideDrift_.pause();
        guideStatus_->setText(tr("PHD2 周期漂移已停止：%1").arg(error));
        Logger::instance().write(LogLevel::Warning, "guiding.drift", error.toStdString());
    };
    QString error;
    const auto* state = session && session->connected() ? session->pollPhd2State(&error) : nullptr;
    if (!state) { fail(error.isEmpty() ? tr("导星器已断开") : error); return; }
    if (state->appState() != "Guiding" || state->settlePhase() == Phd2ProtocolState::SettlePhase::Pending) {
        guideDrift_.pause();
        guideStatus_->setText(tr("PHD2 漂移等待锁星和稳定"));
        return;
    }
    if (phd2DriftWriting_) return;
    const auto request = [this, session, fail](const QString& method, const QJsonValue& params, auto accept) {
        phd2DriftWriting_ = true;
        session->requestPhd2Async(method, params, this,
            [this, session, token = guideRunId_, fail, accept](QJsonValue value, QString reason) {
                if (guideRunId_ != token || session != primaryGuiderSession_ || !phd2DriftTimer_->isActive()) return;
                phd2DriftWriting_ = false;
                if (!reason.isEmpty()) { fail(reason); return; }
                accept(value);
            });
    };
    if (phd2DriftFrame_.isEmpty()) {
        request("get_camera_frame_size", {}, [this, fail](const QJsonValue& value) {
            const auto size = value.toArray();
            if (size.size() == 2) phd2DriftFrame_ = QSize(size[0].toInt(), size[1].toInt());
            if (phd2DriftFrame_.isEmpty()) fail(tr("未取得导星相机画幅"));
        });
        return;
    }
    if (phd2MaximumGapSeconds_ == 0.) {
        request("get_exposure", {}, [this](const QJsonValue& value) {
            phd2MaximumGapSeconds_ = std::max(3., 3. * value.toDouble() / 1000. + 1.);
        });
        return;
    }
    if (state->lockUpdates() != phd2DriftLockUpdate_) {
        phd2DriftLockUpdate_ = state->lockUpdates();
        if (!state->lockPosition() || QLineF(*state->lockPosition(), phd2LastLock_).length() > 0.02)
            phd2DriftInitialized_ = false;
    }
    if (!phd2DriftInitialized_) {
        request("get_lock_position", {}, [this, fail](const QJsonValue& value) {
            const auto lock = value.toArray();
            if (value.isNull()) return;
            if (lock.size() != 2 || !lock[0].isDouble() || !lock[1].isDouble()) {
                fail(tr("PHD2 锁点坐标无效")); return;
            }
            guideTargetX_ = lock[0].toDouble(); guideTargetY_ = lock[1].toDouble();
            phd2LastLock_ = {guideTargetX_, guideTargetY_};
            startGuideDrift(guideTargetX_, guideTargetY_, QRectF(0, 0, phd2DriftFrame_.width()-1, phd2DriftFrame_.height()-1));
            phd2DriftInitialized_ = true;
        });
        return;
    }
    if (phd2DriftStep_ == state->guideSteps()) return;
    phd2DriftStep_ = state->guideSteps();
    guideDrift_.advance(GuideDriftPath::Clock::now(), phd2MaximumGapSeconds_);
    const auto [dx, dy] = guideDrift_.offset();
    const QPointF target(guideTargetX_ + dx, guideTargetY_ + dy);
    guideStatus_->setText(tr("PHD2 漂移目标 ΔX %1 / ΔY %2 px · 半径 %3 px")
        .arg(dx, 0, 'f', 2).arg(dy, 0, 'f', 2).arg(guideDrift_.radius()));
    if (QLineF(target, phd2LastLock_).length() < 0.001) return;
    request("set_lock_position", QJsonArray{target.x(), target.y(), true},
        [this, target, fail](const QJsonValue& result) {
            if (result.toInt(-1) != 0) { fail(tr("PHD2 未接受新锁点")); return; }
            phd2LastLock_ = target;
        });
}
} // namespace planetcapture::ui
