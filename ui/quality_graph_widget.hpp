#pragma once

#include <QWidget>
#include <QString>

#include <vector>

namespace planetcapture::ui {

class QualityGraphWidget final : public QWidget {
public:
    explicit QualityGraphWidget(QWidget* parent = nullptr);
    void setHistory(std::vector<double> values);
    void setPresentation(QString title, bool autoScale, bool lowerIsBetter = false);
    void clear();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::vector<double> values_;
    QString title_;
    bool autoScale_{false};
    bool lowerIsBetter_{false};
};

} // namespace planetcapture::ui
