#pragma once
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QSpinBox>
#include <cmath>
#include <limits>

namespace planetcapture::ui {
inline QString automationLabel(QWidget* widget)
{
    const QHash<QString, QString> labels{
        {"filterTargetCombo", "目标滤镜"}, {"cameraImageFormat", "像素格式"}, {"cameraImageBinning", "像素合并"},
        {"cameraRoiX", "ROI 起点 X"}, {"cameraRoiY", "ROI 起点 Y"}, {"cameraRoiWidth", "ROI 宽度"},
        {"cameraRoiHeight", "ROI 高度"}, {"cameraImageFps", "目标帧率"},
        {"focuserTargetSpin", "目标位置"}, {"rotatorTargetSpin", "目标角度 (°)"},
        {"mountRaTarget", "赤经 (小时)"}, {"mountDecTarget", "赤纬 (°)"},
        {"mountPulseDurationSpin", "移动时长 (ms)"}, {"mountCommonTargetCombo", "目标"},
        {"mountTrackingRateCombo", "跟踪速率"}, {"mountSlewRateCombo", "移动档位"},
        {"guiderDurationSpin", "脉冲时长 (ms)"}, {"calibratorBrightnessSpin", "亮度"},
        {"domeAzimuthSpin", "方位角 (°)"}, {"focuser", "电调焦实例"},
        {"step", "扫描步长"}, {"settleMs", "停稳等待 (ms)"}};
    if (labels.contains(widget->objectName())) return labels.value(widget->objectName());
    if (auto* box = qobject_cast<QCheckBox*>(widget)) return box->text();
    for (auto* label : widget->parentWidget()->findChildren<QLabel*>())
        if (label->buddy() == widget) return label->text();
    return widget->objectName();
}
inline QJsonObject automationField(QWidget* w, const QString& overrideName = {})
{
    QJsonObject f{{"name", overrideName.isEmpty() ? w->objectName() : overrideName},
                  {"label", automationLabel(w)}};
    if (auto* spin = qobject_cast<QSpinBox*>(w)) {
        f.insert("type", "number"); f.insert("value", spin->value());
        f.insert("minimum", spin->minimum()); f.insert("maximum", spin->maximum()); f.insert("decimals", 0);
    } else if (auto* decimal = qobject_cast<QDoubleSpinBox*>(w)) {
        f.insert("type", "number"); f.insert("value", decimal->value());
        f.insert("minimum", decimal->minimum()); f.insert("maximum", decimal->maximum()); f.insert("decimals", decimal->decimals());
    } else if (auto* combo = qobject_cast<QComboBox*>(w)) {
        QJsonArray choices;
        for (int i = 0; i < combo->count(); ++i) choices.append(combo->itemText(i));
        f.insert("type", "choice"); f.insert("options", choices); f.insert("value", combo->currentIndex());
    } else if (auto* check = qobject_cast<QCheckBox*>(w)) {
        f.insert("type", "bool"); f.insert("value", check->isChecked());
    } else if (auto* edit = qobject_cast<QLineEdit*>(w)) {
        f.insert("type", "text"); f.insert("value", edit->text());
    } else return {};
    return f;
}
inline QJsonArray automationFields(QWidget* scope)
{
    QJsonArray result;
    for (auto* w : scope->findChildren<QWidget*>()) {
        if (w->objectName().isEmpty() || w->objectName().startsWith("qt_") ||
            w->objectName().startsWith("switchValue_") || qobject_cast<QCheckBox*>(w)) continue;
        const auto field = automationField(w);
        if (!field.isEmpty()) result.append(field);
    }
    return result;
}
// Validate the entire parameter set before changing any control.
inline QString applyAutomationFields(QWidget* scope, const QJsonArray& fields, const QJsonObject& values)
{
    for (auto it = values.begin(); it != values.end(); ++it) {
        QJsonObject field;
        for (const auto& f : fields) if (f.toObject().value("name") == it.key()) field = f.toObject();
        auto* w = scope->findChild<QWidget*>(it.key());
        if (!w || field.isEmpty() || !w->isEnabled()) return QStringLiteral("参数不可用：") + it.key();
        const auto type = field.value("type").toString();
        if (type == "number" || type == "choice") {
            const double n = it.value().toDouble(std::numeric_limits<double>::quiet_NaN());
            const double min = type == "choice" ? 0 : field.value("minimum").toDouble();
            const double max = type == "choice" ? field.value("options").toArray().size() - 1 : field.value("maximum").toDouble();
            if (!std::isfinite(n) || n < min || n > max ||
                ((type == "choice" || field.value("decimals").toInt() == 0) && std::floor(n) != n))
                return QStringLiteral("参数超出范围：") + it.key();
        } else if ((type == "bool" && !it.value().isBool()) || (type == "text" && !it.value().isString()))
            return QStringLiteral("参数类型错误：") + it.key();
    }
    for (auto it = values.begin(); it != values.end(); ++it) {
        auto* w = scope->findChild<QWidget*>(it.key());
        if (auto* spin = qobject_cast<QSpinBox*>(w)) spin->setValue(it.value().toInt());
        else if (auto* decimal = qobject_cast<QDoubleSpinBox*>(w)) decimal->setValue(it.value().toDouble());
        else if (auto* combo = qobject_cast<QComboBox*>(w)) combo->setCurrentIndex(it.value().toInt());
        else if (auto* edit = qobject_cast<QLineEdit*>(w)) edit->setText(it.value().toString());
    }
    return {};
}
}
