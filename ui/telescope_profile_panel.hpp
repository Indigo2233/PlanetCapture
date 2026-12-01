#pragma once
#include <QWidget>
#include <QJsonArray>
#include <functional>
class QComboBox; class QLineEdit; class QDoubleSpinBox; class QLabel; class QPushButton;
namespace planetcapture::ui {
// Optical assemblies are user configurations, not ASCOM Telescope (mount) drivers.
class TelescopeProfilePanel final : public QWidget {
public:
    explicit TelescopeProfilePanel(QWidget* parent = nullptr);
    QLineEdit* nameControl() const { return name_; }
    QDoubleSpinBox* focalLengthControl() const { return focal_; }
    QDoubleSpinBox* apertureControl() const { return aperture_; }
    QLabel* focalRatioLabel() const { return ratio_; }
    QString selectedId() const;
    bool selectProfile(const QString& id);
    QString addProfile(const QString& name);
    bool removeSelectedProfile();
    std::function<void()> onOpticsChanged;
    std::function<bool()> mayPersist;
private:
    void restore(); void populate(const QString& selected); void activate(); void edited(); void persist();
    QComboBox* selector_{}; QLineEdit* name_{}; QDoubleSpinBox* focal_{}; QDoubleSpinBox* aperture_{};
    QLabel* ratio_{}; QLabel* status_{}; QPushButton* remove_{};
    QJsonArray profiles_;
};
}
