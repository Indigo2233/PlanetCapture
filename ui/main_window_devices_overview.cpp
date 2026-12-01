#include "main_window.hpp"
#include "multi_camera_workspace.hpp"
#include "telescope_profile_panel.hpp"

#include <QAbstractButton>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QPainter>
#include <QPushButton>
#include <QStackedWidget>
#include <QTableWidget>
#include <algorithm>

namespace planetcapture::ui {
namespace {
void showConnectionBadge(QAbstractButton* button, bool connected)
{
    if (button->property("categoryConnected").isValid() &&
        button->property("categoryConnected").toBool() == connected) return;
    auto* badge = button->findChild<QLabel*>("devicePowerBadge");
    if (connected && !badge) {
        QPixmap icon(32, 32);
        icon.setDevicePixelRatio(2);
        icon.fill(Qt::transparent);
        QPainter painter(&icon);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(QColor("#66ddaa"), 1.8, Qt::SolidLine, Qt::RoundCap));
        painter.drawArc(QRectF(2.5, 3, 11, 11), 125 * 16, 290 * 16);
        painter.drawLine(QPointF(8, 1.5), QPointF(8, 8));
        painter.end();
        badge = new QLabel(button);
        badge->setObjectName("devicePowerBadge");
        badge->setStyleSheet("background:transparent;");
        badge->setAttribute(Qt::WA_TransparentForMouseEvents);
        badge->setPixmap(icon);
        auto* layout = new QHBoxLayout(button);
        layout->setContentsMargins(2, 3, 4, 0);
        layout->addWidget(badge, 0, Qt::AlignRight | Qt::AlignTop);
    }
    if (badge) badge->setVisible(connected);
    button->setProperty("categoryConnected", connected);
    const auto state = connected ? QObject::tr("已连接") : QObject::tr("未连接");
    button->setAccessibleDescription(state);
    button->setToolTip(button->property("categoryTitle").toString() + " · " + state);
}
}

void MainWindow::refreshDeviceOverview()
{
    if (!deviceOverviewTable_ || !devicePages_ || !deviceNavigation_ || !multiCameraWorkspace_) return;
    const auto query = deviceSearchControl_->text().trimmed();
    const bool connectedOnly = connectedDevicesOnly_->isChecked();
    const auto state = stateMachine_.state();
    const bool cameraConnected = state == DeviceState::Idle || state == DeviceState::Streaming ||
                                 state == DeviceState::Recording || state == DeviceState::Recovering;
    int rowIndex = 0;
    auto show = [&](const QString& category, const QString& saved, const QString& live,
                    bool connected, bool optical = false) {
        const QStringList cells{category, saved.isEmpty() ? tr("未配置") : saved,
            live.isEmpty() ? (optical ? tr("未选择") : tr("未连接")) : live};
        if ((connectedOnly && !connected) ||
            (!query.isEmpty() && !cells.join(' ').contains(query, Qt::CaseInsensitive))) return;
        if (rowIndex >= deviceOverviewTable_->rowCount()) deviceOverviewTable_->insertRow(rowIndex);
        for (int col = 0; col < cells.size(); ++col) {
            auto* item = deviceOverviewTable_->item(rowIndex, col);
            if (!item) {
                item = new QTableWidgetItem;
                deviceOverviewTable_->setItem(rowIndex, col, item);
            }
            if (item->text() != cells[col]) {
                item->setText(cells[col]);
                item->setToolTip(cells[col]);
            }
            if (col == 2)
                item->setForeground(connected ? QBrush(QColor("#66ddaa")) : QBrush{});
        }
        ++rowIndex;
    };
    const auto main = selectedDeviceProfile_.value("mainCamera").toObject();
    const auto mainName = main.value("displayName").toString(main.value("deviceId").toString());
    show(tr("主相机"), main.value("remembered").toBool() ? mainName : QString{},
         cameraConnected ? QString::fromStdString(connectedCameraName_) : QString{}, cameraConnected);

    const auto labels = multiCameraWorkspace_->availableCameraLabels();
    auto extras = selectedDeviceProfile_.value("additionalCameras").toArray();
    bool anyExtra = false;
    int extraIndex = 0;
    auto extra = [&](const QString& key, const QString& live) {
        const int idx = multiCameraWorkspace_->cameraIndexForConnectionKey(key);
        show(tr("附加相机 %1").arg(++extraIndex),
             idx >= 0 && idx < labels.size() ? labels[idx] : key, live, !live.isEmpty());
    };
    for (auto* section : cameraInstanceSections_) {
        auto* pane = section->findChild<QWidget*>("consoleCameraInstancePanel");
        if (!pane || !pane->property("connected").toBool()) continue;
        anyExtra = true;
        const auto key = section->property("cameraDeviceKey").toString();
        const auto found = std::find(extras.begin(), extras.end(), QJsonValue(key));
        const bool saved = found != extras.end();
        if (saved) extras.erase(found);
        extra(saved ? key : QString{}, section->property("cameraDisplayName").toString());
    }
    for (const auto& key : extras) extra(key.toString(), {});
    if (!extraIndex) show(tr("附加相机"), {}, {}, false);
    bool anyConnected = cameraConnected || anyExtra;
    bool pending = false;
    const auto peripherals = selectedDeviceProfile_.value("peripherals").toArray();
    for (int i = 0; i < devicePages_->count(); ++i) {
        auto* page = devicePages_->widget(i);
        auto* button = deviceNavigation_->button(i);
        if (!button || page == deviceOverview_) continue;
        const auto type = page->property("operationType").toString();
        const auto title = button->property("categoryTitle").toString();
        if (type == "Camera") {
            showConnectionBadge(button, cameraConnected || anyExtra);
            continue;
        }
        if (page == telescopeProfilePanel_) {
            auto* selector = page->findChild<QComboBox*>("telescopeProfileSelector");
            const auto savedId = selectedDeviceProfile_.value("telescopeProfileId").toString();
            const int index = selector->findData(savedId);
            show(title, index >= 0 ? selector->itemText(index) : QString{},
                 selector->currentText(), false, true);
            continue;
        }
        QMap<int, QString> saved, live;
        for (const auto& value : peripherals) {
            const auto record = value.toObject();
            if (record["operationType"].toString() != type) continue;
            const auto id = record["instance"].toInt();
            saved[id] = record["displayName"].toString(record["progId"].toString());
        }
        for (auto* row : page->findChildren<QFrame*>("deviceInstance")) {
            const auto id = row->property("instanceIndex").toInt();
            auto* driver = row->findChild<QComboBox*>("deviceInstanceDriver");
            pending |= row->property("connectionPending").toBool();
            if (!driver) continue;
            // Old suites store the ProgID only. Resolve it without changing the selected driver.
            if (saved.contains(id)) {
                const int index = driver->findData(saved.value(id), Qt::UserRole + 1);
                if (index >= 0) saved[id] = driver->itemText(index).trimmed();
            }
            if (row->property("connected").toBool()) live[id] = driver->currentText().trimmed();
        }
        showConnectionBadge(button, !live.isEmpty());
        anyConnected |= !live.isEmpty();
        QMap<int, QString> instances = saved;
        instances.insert(live);
        if (instances.isEmpty()) show(title, {}, {}, false);
        for (int id : instances.keys()) {
            show(tr("%1 %2").arg(title).arg(id), saved.value(id), live.value(id), live.contains(id));
        }
    }
    deviceOverviewTable_->setRowCount(rowIndex);
    disconnectDevicesButton_->setEnabled(anyConnected && !pending && !disconnectingDevices_ &&
                                        rememberedConnectionRequested_ == 0);
}

void MainWindow::disconnectAllDevices()
{
    if (disconnectingDevices_ || rememberedConnectionRequested_ || !rememberedConnectionQueue_.empty()) return;
    disconnectingDevices_ = true;
    disconnectDevicesButton_->setEnabled(false);
    connectRememberedDevicesButton_->setEnabled(false);
    if (stateMachine_.state() != DeviceState::Disconnected) disconnectCamera();
    multiCameraWorkspace_->disconnectCameras();
    for (auto* button : devicePages_->findChildren<QPushButton*>("deviceInstanceConnect")) {
        if (!button->property("connected").toBool()) continue;
        rememberedConnectionQueue_.push_back([guard = QPointer<QPushButton>(button)] {
            if (guard && guard->isEnabled() && guard->property("connected").toBool()) guard->click();
        });
    }
    processNextRememberedConnection();
}
}
