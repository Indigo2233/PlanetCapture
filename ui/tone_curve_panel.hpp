#pragma once
#include "display_tone.hpp"
#include <QWidget>
#include <functional>
class QComboBox;
class QSpinBox;
class QCheckBox;
namespace planetcapture::ui {
class ToneCurvePanel final : public QWidget {
public:
    explicit ToneCurvePanel(QWidget* parent=nullptr);
    [[nodiscard]] const DisplayTone& tone() const { return tone_; }
    std::function<void(const DisplayTone&)> onChanged;
private:
    void editPoint(int index, int x, int y);
    void refresh(bool save);
    DisplayTone tone_;
    QComboBox* channel_{};
    QSpinBox *input_{}, *output_{};
    QCheckBox* enabled_{};
    QWidget* canvas_{};
    int selected_{};
};
}
