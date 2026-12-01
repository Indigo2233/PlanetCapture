#pragma once
#include <QColor>
#include <QJsonArray>
#include <QPointer>
#include <QWidget>
#include <array>
#include <functional>
#include <vector>
class QDialog;
namespace planetcapture::ui {
struct ColorGradientStop { double position{}; QColor color; double midpoint{0.5}; };
using SolarColorLut = std::array<QRgb,256>;
SolarColorLut makeSolarColorLut(std::vector<ColorGradientStop> stops);
class SolarColorPanel final : public QWidget {
public:
    explicit SolarColorPanel(QWidget* parent=nullptr);
    void setHandler(std::function<void(bool,const SolarColorLut&)> handler);
    void setSolarTargetActive(bool active);
    void openGradientEditor();
private:
    void changed();
    bool active_{true},enabled_{}; int mode_{};
    QColor single_{255,160,45};
    std::vector<ColorGradientStop> stops_;
    QPointer<QDialog> editor_;
    std::function<void(bool,const SolarColorLut&)> handler_;
};
}
