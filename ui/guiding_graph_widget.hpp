#pragma once

#include <QPointF>
#include <QWidget>

#include <vector>

namespace planetcapture::ui {

class GuidingGraphWidget final : public QWidget {
public:
    explicit GuidingGraphWidget(QWidget* parent = nullptr);
    void setHistory(std::vector<QPointF> values);
    void clear();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::vector<QPointF> values_;
};

} // namespace planetcapture::ui
