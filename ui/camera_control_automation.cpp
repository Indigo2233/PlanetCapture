#include "camera_control_panel.hpp"
#include "automation_controls.hpp"
#include <QPushButton>
#include <QSignalBlocker>
#include <cmath>

namespace planetcapture::ui {
QJsonArray CameraControlPanel::automationActions() const
{
    QJsonArray result;
    QJsonArray fields;
    for (auto* w : {static_cast<QWidget*>(imageFormatControl_), static_cast<QWidget*>(imageBinningControl_),
            static_cast<QWidget*>(roiXControl_), static_cast<QWidget*>(roiYControl_), static_cast<QWidget*>(roiWidthControl_),
            static_cast<QWidget*>(roiHeightControl_), static_cast<QWidget*>(imageFrameRateControl_)}) fields.append(automationField(w));
    result.append(QJsonObject{{"id", "image"}, {"label", tr("应用格式 / ROI / 帧率")}, {"fields", fields}, {"available", true}});
    result.append(QJsonObject{{"id", "fullFrame"}, {"label", tr("最大分辨率")}, {"fields", QJsonArray{}}, {"available", true}});
    for (const auto& row : rows_) {
        if (!row.descriptor.writable) continue;
        QJsonArray inputs;
        if (!row.descriptor.momentary) {
            auto f=automationField(row.value,"value");f.insert("label",QString::fromStdString(row.descriptor.displayName));inputs.append(f);
            if (row.descriptor.automaticSupported) inputs.append(QJsonObject{{"name","automatic"},{"label",tr("SDK 自动模式")},{"type","bool"},{"value",row.automatic->isChecked()}});
        }
        result.append(QJsonObject{{"id","control/"+QString::fromStdString(row.descriptor.key)},
            {"label",QString::fromStdString(row.descriptor.displayName)}, {"fields",inputs}, {"available",true}});
    }
    return result;
}
std::pair<bool,QString> CameraControlPanel::runAutomationAction(const QString& action,const QJsonObject& parameters)
{
    if (!camera_ || !camera_->isConnected() || !editingEnabled_) return {false,tr("相机未连接或参数不可编辑")};
    setProperty("automationError",QString{});
    if (action=="image") {
        if (!imageEditingEnabled_ || !applyImageButton_->isEnabled()) return {false,tr("相机图像参数正忙")};
        const auto fields=automationActions().first().toObject().value("fields").toArray();
        const auto error=applyAutomationFields(this,fields,parameters);if(!error.isEmpty())return {false,error};
        applyImageSettings();
    } else if (action=="fullFrame") {
        if (!fullFrameButton_->isEnabled()) return {false,tr("最大分辨率当前不可用")};
        fullFrameButton_->click();
    } else {
        bool found=false;
        for (auto& row:rows_) {
            if (action!="control/"+QString::fromStdString(row.descriptor.key))continue;
            found=true;if(!row.descriptor.writable)return {false,tr("相机参数只读")};
            if (row.descriptor.momentary) applyRow(row,1,false);
            else {
                const double value=parameters.value("value").toDouble(std::numeric_limits<double>::quiet_NaN());
                if (!std::isfinite(value)||value<row.value->minimum()||value>row.value->maximum()) return {false,tr("相机参数超出 SDK 范围")};
                const bool automatic=parameters.value("automatic").toBool(false);
                if(automatic&&!row.descriptor.automaticSupported)return {false,tr("此相机参数不支持自动模式")};
                const double scale=row.descriptor.displayScale==0?1:row.descriptor.displayScale;
                applyRow(row,static_cast<std::int64_t>(std::llround(value/scale)),automatic);
            }
            break;
        }
        if(!found)return {false,tr("相机参数动作不存在，请重新读取动作列表")};
    }
    const auto error=property("automationError").toString();return {error.isEmpty(),error.isEmpty()?tr("相机设置已应用"):error};
}
}
