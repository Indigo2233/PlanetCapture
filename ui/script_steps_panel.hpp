#pragma once

#include <QWidget>

class QPlainTextEdit;
class QPushButton;
class QTableWidget;

namespace planetcapture::ui {

class ScriptStepsPanel final : public QWidget {
public:
    ScriptStepsPanel(QPlainTextEdit* source, QWidget* parent);

protected:
    void showEvent(QShowEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void reload();
    void updateButtons();
    void moveStep(int from, int to);
    void insertStep(int index, const QString& command);
    void applyLines(const QStringList& lines, int selected);

    QPlainTextEdit* source_;
    QTableWidget* steps_;
    QPushButton* up_;
    QPushButton* down_;
    QPushButton* remove_;
};

}
