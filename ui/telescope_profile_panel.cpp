#include "telescope_profile_panel.hpp"
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSet>
#include <QSignalBlocker>
#include <QUuid>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
namespace planetcapture::ui {
namespace {
constexpr auto profilesKey = "equipment/telescopes/profilesJson";
constexpr auto selectedKey = "equipment/telescopes/selectedId";
double validValue(double value, double fallback, double maximum) {
    return std::isfinite(value) ? std::clamp(value, 1.0, maximum) : fallback;
}
}
TelescopeProfilePanel::TelescopeProfilePanel(QWidget* parent) : QWidget(parent) {
    setObjectName("telescopeDevicePage"); setProperty("operationType", "OpticalTelescope");
    auto* layout = new QVBoxLayout(this); layout->setContentsMargins(14, 12, 14, 12); layout->setSpacing(8);
    auto* title = new QLabel(tr("望远镜"), this); title->setObjectName("pageTitle"); layout->addWidget(title);
    auto* hint = new QLabel(tr("管理望远镜的光学配置，无需连接 ASCOM。选中的望远镜提供全局焦距、口径和焦比；赤道仪连接仍在“赤道仪”分类中。"), this);
    hint->setWordWrap(true); hint->setObjectName("mutedLabel"); layout->addWidget(hint);
    auto* row = new QHBoxLayout;
    selector_ = new QComboBox(this); selector_->setObjectName("telescopeProfileSelector"); selector_->setMinimumContentsLength(16);
    auto* add = new QPushButton(tr("＋ 新建望远镜"), this); add->setObjectName("addTelescopeProfileButton");
    remove_ = new QPushButton(tr("删除所选望远镜"), this); remove_->setObjectName("removeTelescopeProfileButton");
    row->addWidget(new QLabel(tr("设备"), this)); row->addWidget(selector_, 1); row->addWidget(add); row->addWidget(remove_); layout->addLayout(row);
    auto* group = new QGroupBox(tr("望远镜参数"), this); group->setObjectName("globalTelescopeSettings");
    auto* form = new QFormLayout(group);
    name_ = new QLineEdit(group); name_->setObjectName("globalTelescopeName"); name_->setMaxLength(128);
    name_->setPlaceholderText(tr("例如：主镜 / SCT 8 英寸"));
    focal_ = new QDoubleSpinBox(group); focal_->setObjectName("globalTelescopeFocalLength"); focal_->setRange(1, 100000); focal_->setDecimals(1); focal_->setSuffix(tr(" mm"));
    aperture_ = new QDoubleSpinBox(group); aperture_->setObjectName("globalTelescopeAperture"); aperture_->setRange(1, 10000); aperture_->setDecimals(1); aperture_->setSuffix(tr(" mm"));
    ratio_ = new QLabel(group); ratio_->setObjectName("globalTelescopeFocalRatio"); ratio_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow(tr("望远镜名称"), name_); form->addRow(tr("有效焦距"), focal_); form->addRow(tr("有效口径"), aperture_); form->addRow(tr("焦比"), ratio_);
    auto* scope = new QLabel(tr("解析视场、采样率、轮廓反推、马赛克规划和文件元数据统一读取此处。参数修改自动保存，每台望远镜独立记录；相机像元尺寸仍由相机提供。"), group);
    scope->setWordWrap(true); scope->setObjectName("mutedLabel"); form->addRow(scope); layout->addWidget(group);
    status_ = new QLabel(this); status_->setWordWrap(true); status_->setObjectName("telescopeProfileStatus"); status_->setTextFormat(Qt::PlainText);
    layout->addWidget(status_); layout->addStretch();
    restore();
    connect(selector_, &QComboBox::currentIndexChanged, this, [this] { activate(); });
    connect(name_, &QLineEdit::textChanged, this, [this] { edited(); });
    connect(focal_, &QDoubleSpinBox::valueChanged, this, [this] { edited(); });
    connect(aperture_, &QDoubleSpinBox::valueChanged, this, [this] { edited(); });
    connect(add, &QPushButton::clicked, this, [this] {
        bool okay{}; const auto name = QInputDialog::getText(this, tr("新建望远镜"), tr("名称"), QLineEdit::Normal,
            tr("望远镜 %1").arg(profiles_.size() + 1), &okay);
        if (okay && !name.trimmed().isEmpty()) addProfile(name);
    });
    connect(remove_, &QPushButton::clicked, this, [this] {
        if (selectedId().isEmpty()) return;
        if (QMessageBox::question(this, tr("删除望远镜配置"), tr("删除“%1”的望远镜配置？不会删除拍摄文件，也不会操作赤道仪。").arg(selector_->currentText()),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes) removeSelectedProfile();
    });
}
QString TelescopeProfilePanel::selectedId() const { return selector_->currentData().toString(); }
void TelescopeProfilePanel::restore() {
    QSettings settings;
    const double focal = validValue(settings.value("equipment/optics/focalLengthMm", settings.value("plateSolve/focal", 2000.)).toDouble(), 2000, 100000);
    const double aperture = validValue(settings.value("equipment/optics/apertureMm", settings.value("science/aperture", 200.)).toDouble(), 200, 10000);
    focal_->setValue(focal); aperture_->setValue(aperture);
    const auto stored = QJsonDocument::fromJson(settings.value(profilesKey).toByteArray());
    if (!settings.contains(profilesKey)) {
        profiles_.append(QJsonObject{{"id", QUuid::createUuid().toString(QUuid::WithoutBraces)}, {"name", settings.value("equipment/optics/name", tr("主望远镜")).toString()},
            {"focalLengthMm", focal}, {"apertureMm", aperture}});
    } else {
        QSet<QString> seen;
        for (const auto& item : stored.array()) {
            const auto record = item.toObject(); const auto id = record["id"].toString();
            if (!id.isEmpty() && !seen.contains(id)) { seen.insert(id); profiles_.append(record); }
        }
    }
    populate(settings.value(selectedKey).toString()); activate();
}
void TelescopeProfilePanel::populate(const QString& desired) {
    const QSignalBlocker blocker(selector_); selector_->clear();
    for (const auto& item : profiles_) {
        const auto profile = item.toObject(); const auto name = profile["name"].toString().trimmed();
        selector_->addItem(name.isEmpty() ? tr("未命名望远镜") : name, profile["id"].toString());
    }
    int index = selector_->findData(desired); if (index < 0 && !profiles_.isEmpty()) index = 0;
    selector_->setCurrentIndex(index); selector_->setPlaceholderText(tr("未配置望远镜"));
}
void TelescopeProfilePanel::activate() {
    const auto index = selector_->currentIndex(); const bool selected = index >= 0 && index < profiles_.size();
    const QSignalBlocker nameBlock(name_), focalBlock(focal_), apertureBlock(aperture_);
    if (selected) {
        const auto profile = profiles_[index].toObject(); name_->setText(profile["name"].toString());
        focal_->setValue(validValue(profile["focalLengthMm"].toDouble(2000), 2000, 100000));
        aperture_->setValue(validValue(profile["apertureMm"].toDouble(200), 200, 10000));
    } else name_->clear();
    name_->setEnabled(selected); focal_->setEnabled(selected); aperture_->setEnabled(selected); remove_->setEnabled(selected);
    ratio_->setText(tr("f/%1（焦距 ÷ 口径）").arg(focal_->value() / aperture_->value(), 0, 'f', 2));
    status_->setText(selected ? tr("当前全局望远镜：%1；参数自动保存。").arg(selector_->currentText())
        : tr("尚无望远镜配置，请点击“新建望远镜”。其他计算暂沿用最近的有效光学参数，不会自动重建已删除的配置。"));
    persist(); if (onOpticsChanged) onOpticsChanged();
}
void TelescopeProfilePanel::edited() {
    const auto index = selector_->currentIndex(); if (index < 0 || index >= profiles_.size()) return;
    auto record = profiles_[index].toObject(); record["name"] = name_->text().trimmed();
    record["focalLengthMm"] = focal_->value(); record["apertureMm"] = aperture_->value(); profiles_[index] = record;
    selector_->setItemText(index, name_->text().trimmed().isEmpty() ? tr("未命名望远镜") : name_->text().trimmed());
    status_->setText(tr("当前全局望远镜：%1；参数自动保存。").arg(selector_->currentText()));
    ratio_->setText(tr("f/%1（焦距 ÷ 口径）").arg(focal_->value() / aperture_->value(), 0, 'f', 2));
    persist(); if (onOpticsChanged) onOpticsChanged();
}
void TelescopeProfilePanel::persist() {
    if (mayPersist && !mayPersist()) return;
    QSettings settings; settings.setValue(profilesKey, QJsonDocument(profiles_).toJson(QJsonDocument::Compact));
    settings.setValue(selectedKey, selectedId());
    settings.setValue("equipment/optics/name", name_->text().trimmed());
    settings.setValue("equipment/optics/focalLengthMm", focal_->value()); settings.setValue("equipment/optics/apertureMm", aperture_->value());
}
bool TelescopeProfilePanel::selectProfile(const QString& id) {
    const int index = selector_->findData(id); if (index < 0) return false;
    selector_->setCurrentIndex(index); return true;
}
QString TelescopeProfilePanel::addProfile(const QString& name) {
    if (name.trimmed().isEmpty()) return {};
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    profiles_.append(QJsonObject{{"id", id}, {"name", name.trimmed().left(128)}, {"focalLengthMm", focal_->value()}, {"apertureMm", aperture_->value()}});
    populate(id); activate(); return id;
}
bool TelescopeProfilePanel::removeSelectedProfile() {
    const int index = selector_->currentIndex(); if (index < 0 || index >= profiles_.size()) return false;
    profiles_.removeAt(index);
    const auto next = profiles_.isEmpty() ? QString{} : profiles_[std::min(index, static_cast<int>(profiles_.size()) - 1)].toObject()["id"].toString();
    populate(next); activate(); return true;
}
}
