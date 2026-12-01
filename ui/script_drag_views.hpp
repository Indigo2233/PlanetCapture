#pragma once

#include <QTableWidget>
#include <QTimer>
#include <QTreeWidget>
#include <functional>

class QPlainTextEdit;

namespace planetcapture::ui
{

class ScriptPartTree final : public QTreeWidget
{
  public:
    ScriptPartTree(const QString &format, QWidget *parent);
    std::function<QString(const QTreeWidgetItem *)> commandFor;

  protected:
    QMimeData *mimeData(const QList<QTreeWidgetItem *> &items) const override;
    void startDrag(Qt::DropActions actions) override;

  private:
    QString format_;
};

class ScriptStepsTable final : public QTableWidget
{
  public:
    ScriptStepsTable(QPlainTextEdit *source, QWidget *parent);
    const QString &partFormat() const
    {
        return partFormat_;
    }
    std::function<void(int, const QString &)> insertStep;
    std::function<void(int, int)> moveStep;

  protected:
    QMimeData *mimeData(const QList<QTableWidgetItem *> &items) const override;
    void startDrag(Qt::DropActions actions) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

  private:
    int insertionIndex(const QPoint &point) const;
    bool acceptDrag(QDropEvent *event) const;
    void resetIndicator();
    QPlainTextEdit *source_;
    QString partFormat_;
    QString rowFormat_;
    int gap_{-1};
    QPoint dragPoint_;
    QTimer scrollTimer_;
};
} // namespace planetcapture::ui
