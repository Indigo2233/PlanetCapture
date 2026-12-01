#include "script_drag_views.hpp"

#include <QDrag>
#include <QDragEnterEvent>
#include <QMimeData>
#include <QPainter>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QUuid>
#include <algorithm>

namespace planetcapture::ui
{
namespace
{
void dragLabel(QWidget *source, QMimeData *data, Qt::DropAction action, const QString &label)
{
    if (!data)
        return;
    auto *drag = new QDrag(source);
    drag->setMimeData(data);
    const auto metrics = source->fontMetrics();
    QPixmap preview(metrics.horizontalAdvance(label) + 24, metrics.height() + 12);
    preview.fill(source->palette().highlight().color());
    QPainter painter(&preview);
    painter.setFont(source->font());
    painter.setPen(source->palette().highlightedText().color());
    painter.drawText(preview.rect(), Qt::AlignCenter, label);
    painter.end();
    drag->setPixmap(preview);
    drag->setHotSpot(QPoint(8, preview.height() / 2));
    drag->exec(action, action);
    drag->deleteLater();
}
} // namespace

ScriptPartTree::ScriptPartTree(const QString &format, QWidget *parent)
    : QTreeWidget(parent), format_(format)
{
    setDragDropMode(DragOnly);
}

QMimeData *ScriptPartTree::mimeData(const QList<QTreeWidgetItem *> &items) const
{
    if (items.size() != 1 || !items.front()->parent() || !isEnabled())
        return nullptr;
    const auto command = commandFor(items.front());
    if (command.isEmpty())
        return nullptr;
    auto *mime = new QMimeData;
    mime->setData(format_, command.toUtf8());
    return mime;
}

void ScriptPartTree::startDrag(Qt::DropActions)
{
    if (currentItem())
        dragLabel(this, mimeData(selectedItems()), Qt::CopyAction, currentItem()->text(0));
}

ScriptStepsTable::ScriptStepsTable(QPlainTextEdit *source, QWidget *parent)
    : QTableWidget(0, 3, parent), source_(source)
{
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    partFormat_ = "application/x-planetcapture-part-" + id;
    rowFormat_ = "application/x-planetcapture-step-" + id;
    setDragDropMode(DragDrop);
    setDragDropOverwriteMode(false);
    setDropIndicatorShown(false);
    setVerticalScrollMode(ScrollPerPixel);
    // The view's built-in drop model overwrites table cells. The script owns
    // complete source lines, so scrolling and the between-row marker follow our gap.
    scrollTimer_.setInterval(45);
    connect(&scrollTimer_, &QTimer::timeout, this, [this] {
        const int margin = std::min(28, viewport()->height() / 4);
        int dy = 0;
        if (dragPoint_.y() < margin)
            dy = dragPoint_.y() - margin;
        else if (dragPoint_.y() >= viewport()->height() - margin)
            dy = dragPoint_.y() - viewport()->height() + margin + 1;
        if (!dy)
            return;
        verticalScrollBar()->setValue(verticalScrollBar()->value() + dy);
        gap_ = insertionIndex(dragPoint_);
        viewport()->update();
    });
}

QMimeData *ScriptStepsTable::mimeData(const QList<QTableWidgetItem *> &items) const
{
    if (items.isEmpty() || source_->isReadOnly())
        return nullptr;
    auto *mime = new QMimeData;
    mime->setData(rowFormat_, QByteArray::number(items.first()->row()) + ':' +
                                  QByteArray::number(source_->document()->revision()));
    return mime;
}

void ScriptStepsTable::startDrag(Qt::DropActions)
{
    if (currentRow() >= 0)
        dragLabel(this, mimeData(selectedItems()), Qt::MoveAction, item(currentRow(), 0)->text());
}

int ScriptStepsTable::insertionIndex(const QPoint &point) const
{
    const int row = rowAt(point.y());
    if (row < 0)
        return point.y() < 0 ? 0 : rowCount();
    return row + (point.y() >= rowViewportPosition(row) + rowHeight(row) / 2);
}

bool ScriptStepsTable::acceptDrag(QDropEvent *event) const
{
    Qt::DropAction action = Qt::IgnoreAction;
    if (event->mimeData()->hasFormat(rowFormat_))
        action = Qt::MoveAction;
    else if (event->mimeData()->hasFormat(partFormat_))
        action = Qt::CopyAction;
    if (source_->isReadOnly() || !(event->possibleActions() & action))
    {
        event->ignore();
        return false;
    }
    event->setDropAction(action);
    event->accept();
    return true;
}

void ScriptStepsTable::dragEnterEvent(QDragEnterEvent *event)
{
    dragMoveEvent(event);
}

void ScriptStepsTable::dragMoveEvent(QDragMoveEvent *event)
{
    if (!acceptDrag(event))
    {
        resetIndicator();
        return;
    }
    dragPoint_ = event->position().toPoint();
    gap_ = insertionIndex(dragPoint_);
    if (!scrollTimer_.isActive())
        scrollTimer_.start();
    viewport()->update();
}

void ScriptStepsTable::dragLeaveEvent(QDragLeaveEvent *event)
{
    resetIndicator();
    event->accept();
}

void ScriptStepsTable::resetIndicator()
{
    scrollTimer_.stop();
    gap_ = -1;
    viewport()->update();
}

void ScriptStepsTable::dropEvent(QDropEvent *event)
{
    resetIndicator();
    if (!acceptDrag(event))
        return;
    const int gap = insertionIndex(event->position().toPoint());
    if (event->dropAction() == Qt::CopyAction)
    {
        insertStep(gap, QString::fromUtf8(event->mimeData()->data(partFormat_)));
        return;
    }
    const auto parts = event->mimeData()->data(rowFormat_).split(':');
    bool validRow = false, validRevision = false;
    const int from = parts.value(0).toInt(&validRow);
    const int revision = parts.value(1).toInt(&validRevision);
    if (!validRow || !validRevision || from < 0 || from >= rowCount() ||
        revision != source_->document()->revision())
    {
        event->ignore();
        return;
    }
    moveStep(from, gap > from ? gap - 1 : gap);
}

void ScriptStepsTable::paintEvent(QPaintEvent *event)
{
    QTableWidget::paintEvent(event);
    if (gap_ < 0)
        return;
    int y = 1;
    if (gap_ < rowCount())
        y = rowViewportPosition(gap_);
    else if (rowCount())
        y = rowViewportPosition(rowCount() - 1) + rowHeight(rowCount() - 1);
    y = std::clamp(y, 1, std::max(1, viewport()->height() - 2));
    QPainter painter(viewport());
    painter.setPen(QPen(QColor("#68b1ff"), 3));
    painter.drawLine(1, y, viewport()->width() - 2, y);
}
} // namespace planetcapture::ui
