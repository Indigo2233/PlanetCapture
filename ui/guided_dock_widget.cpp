#include "guided_dock_widget.hpp"

#include "planetcapture/core/logging.hpp"

#include <QApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMainWindow>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QStyle>
#include <QStyleOption>

#include <array>
#include <format>
#include <vector>

namespace planetcapture::ui {

class DockGuideOverlay final : public QWidget {
public:
    explicit DockGuideOverlay(QWidget* transientParent)
        : QWidget(transientParent,
                  Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
                      Qt::NoDropShadowWindowHint)
    {
        setObjectName("dockGuideOverlay");
        setAttribute(Qt::WA_ShowWithoutActivating);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_TranslucentBackground);
        setFixedSize(126, 116);
        hide();
    }

    void showFor(const QRect& targetGlobalGeometry, const QPoint& cursorGlobalPosition)
    {
        move(targetGlobalGeometry.center() - rect().center());
        updateSelection(cursorGlobalPosition);
        show();
        raise();
    }

    DockGuidePosition updateSelection(const QPoint& cursorGlobalPosition)
    {
        const QPoint local = mapFromGlobal(cursorGlobalPosition);
        selected_ = DockGuidePosition::None;
        for (const auto& guide : guides()) {
            if (guide.rectangle.contains(local)) {
                selected_ = guide.position;
                break;
            }
        }
        update();
        return selected_;
    }

    [[nodiscard]] DockGuidePosition selectedPosition() const noexcept { return selected_; }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(10, 13, 18, 218));
        painter.drawRoundedRect(rect().adjusted(1, 1, -1, -1), 10, 10);

        for (const auto& guide : guides()) {
            const bool selected = guide.position == selected_;
            painter.setPen(QPen(selected ? QColor(135, 190, 255) : QColor(92, 151, 222),
                                selected ? 2.0 : 1.0));
            painter.setBrush(selected ? QColor(46, 111, 184, 238)
                                      : QColor(35, 44, 57, 238));
            painter.drawRoundedRect(guide.rectangle, 4, 4);

            QRectF symbol = guide.rectangle.adjusted(8, 8, -8, -8);
            painter.setPen(QPen(QColor(213, 231, 252), 1.5));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(symbol);
            painter.setBrush(QColor(83, 158, 241, 205));
            switch (guide.position) {
            case DockGuidePosition::Top:
                painter.drawRect(QRectF(symbol.left(), symbol.top(), symbol.width(),
                                        symbol.height() / 2.0));
                break;
            case DockGuidePosition::Right:
                painter.drawRect(QRectF(symbol.center().x(), symbol.top(), symbol.width() / 2.0,
                                        symbol.height()));
                break;
            case DockGuidePosition::Bottom:
                painter.drawRect(QRectF(symbol.left(), symbol.center().y(), symbol.width(),
                                        symbol.height() / 2.0));
                break;
            case DockGuidePosition::Left:
                painter.drawRect(QRectF(symbol.left(), symbol.top(), symbol.width() / 2.0,
                                        symbol.height()));
                break;
            case DockGuidePosition::Center:
                painter.drawRect(symbol.adjusted(3, 3, -3, -3));
                break;
            case DockGuidePosition::None:
                break;
            }
        }
    }

private:
    struct Guide {
        DockGuidePosition position;
        QRect rectangle;
    };

    [[nodiscard]] static const std::array<Guide, 5>& guides()
    {
        static const std::array<Guide, 5> value{{
            {DockGuidePosition::Top, QRect(46, 8, 34, 30)},
            {DockGuidePosition::Right, QRect(84, 42, 34, 30)},
            {DockGuidePosition::Bottom, QRect(46, 78, 34, 30)},
            {DockGuidePosition::Left, QRect(8, 42, 34, 30)},
            {DockGuidePosition::Center, QRect(46, 42, 34, 30)},
        }};
        return value;
    }

    DockGuidePosition selected_{DockGuidePosition::None};
};

// The centre guide above is relative to one panel.  This second overlay is
// relative to the complete workspace, matching the outer docking guides used
// by N.I.N.A./Visual Studio: dropping here creates a full-width/full-height
// band instead of splitting only the panel below the cursor.
class WorkspaceDockGuideOverlay final : public QWidget {
public:
    explicit WorkspaceDockGuideOverlay(QWidget* transientParent)
        : QWidget(transientParent,
                  Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
                      Qt::NoDropShadowWindowHint)
    {
        setObjectName("workspaceDockGuideOverlay");
        setAttribute(Qt::WA_ShowWithoutActivating);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_TranslucentBackground);
        hide();
    }

    void showFor(const QRect& workspaceGlobalGeometry,
                 const QPoint& cursorGlobalPosition)
    {
        setGeometry(workspaceGlobalGeometry);
        updateSelection(cursorGlobalPosition);
        show();
        raise();
    }

    DockGuidePosition updateSelection(const QPoint& cursorGlobalPosition)
    {
        const QPoint local = mapFromGlobal(cursorGlobalPosition);
        selected_ = DockGuidePosition::None;
        for (const auto& guide : guides()) {
            if (guide.rectangle.contains(local)) {
                selected_ = guide.position;
                break;
            }
        }
        update();
        return selected_;
    }

    [[nodiscard]] DockGuidePosition selectedPosition() const noexcept
    {
        return selected_;
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        for (const auto& guide : guides()) {
            const bool selected = guide.position == selected_;
            painter.setPen(QPen(selected ? QColor(151, 204, 255)
                                        : QColor(92, 151, 222),
                                selected ? 2.0 : 1.0));
            painter.setBrush(selected ? QColor(46, 111, 184, 238)
                                      : QColor(15, 22, 31, 226));
            painter.drawRoundedRect(guide.rectangle, 5, 5);
            QRectF symbol = guide.rectangle.adjusted(9, 9, -9, -9);
            painter.setPen(QPen(QColor(222, 238, 255), 1.5));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(symbol);
            painter.setBrush(QColor(83, 158, 241, 215));
            switch (guide.position) {
            case DockGuidePosition::Top:
                painter.drawRect(QRectF(symbol.left(), symbol.top(), symbol.width(),
                                        symbol.height() / 2.0));
                break;
            case DockGuidePosition::Right:
                painter.drawRect(QRectF(symbol.center().x(), symbol.top(),
                                        symbol.width() / 2.0, symbol.height()));
                break;
            case DockGuidePosition::Bottom:
                painter.drawRect(QRectF(symbol.left(), symbol.center().y(),
                                        symbol.width(), symbol.height() / 2.0));
                break;
            case DockGuidePosition::Left:
                painter.drawRect(QRectF(symbol.left(), symbol.top(),
                                        symbol.width() / 2.0, symbol.height()));
                break;
            case DockGuidePosition::Center:
            case DockGuidePosition::None:
                break;
            }
        }
    }

private:
    struct Guide {
        DockGuidePosition position;
        QRect rectangle;
    };

    [[nodiscard]] std::array<Guide, 4> guides() const
    {
        constexpr int width = 42;
        constexpr int height = 38;
        constexpr int inset = 12;
        return {{
            {DockGuidePosition::Top,
             QRect((this->width() - width) / 2, inset, width, height)},
            {DockGuidePosition::Right,
             QRect(this->width() - width - inset,
                   (this->height() - height) / 2, width, height)},
            {DockGuidePosition::Bottom,
             QRect((this->width() - width) / 2,
                   this->height() - height - inset, width, height)},
            {DockGuidePosition::Left,
             QRect(inset, (this->height() - height) / 2, width, height)},
        }};
    }

    DockGuidePosition selected_{DockGuidePosition::None};
};

namespace {

class DockTitleBar final : public QWidget {
public:
    DockTitleBar(const QString& title, GuidedDockWidget* dock)
        : QWidget(dock), dock_(dock)
    {
        setObjectName("guidedDockTitleBar");
        setMinimumSize(0, 0);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        auto* layout = new QHBoxLayout(this);
        layout->setContentsMargins(7, 2, 2, 2);
        layout->setSpacing(2);
        auto* label = new QLabel(title, this);
        label->setObjectName("guidedDockTitle");
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        auto* floatButton = new QPushButton(QStringLiteral("◇"), this);
        floatButton->setObjectName("dockTitleButton");
        floatButton->setToolTip(tr("浮动或重新停靠"));
        auto* closeButton = new QPushButton(QStringLiteral("×"), this);
        closeButton->setObjectName("dockTitleButton");
        closeButton->setToolTip(tr("关闭面板（可从顶部按钮重新打开）"));
        floatButton->setFixedSize(20, 20);
        closeButton->setFixedSize(20, 20);
        layout->addWidget(label, 1);
        layout->addWidget(floatButton);
        layout->addWidget(closeButton);
        connect(floatButton, &QPushButton::clicked, dock_,
                [dock] { dock->toggleFloatingState(); });
        connect(closeButton, &QPushButton::clicked, dock_, [dock] { dock->close(); });
    }

    [[nodiscard]] QSize minimumSizeHint() const override { return {0, 0}; }

protected:
    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton) {
            pressed_ = true;
            dragging_ = false;
            pressGlobal_ = event->globalPosition().toPoint();
            dragOffset_ = pressGlobal_ - dock_->frameGeometry().topLeft();
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (!pressed_ || !(event->buttons() & Qt::LeftButton)) {
            QWidget::mouseMoveEvent(event);
            return;
        }
        const QPoint globalPosition = event->globalPosition().toPoint();
        if (!dragging_ &&
            (globalPosition - pressGlobal_).manhattanLength() >=
                QApplication::startDragDistance()) {
            dragging_ = true;
            dock_->beginGuidedDrag(globalPosition);
            dragOffset_ = QPoint(dock_->width() / 2, qMin(height() / 2, 14));
        }
        if (dragging_) {
            dock_->move(globalPosition - dragOffset_);
            dock_->updateGuidedDrag(globalPosition);
        }
        event->accept();
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton && pressed_) {
            if (dragging_) {
                dock_->finishGuidedDrag(event->globalPosition().toPoint());
            }
            pressed_ = false;
            dragging_ = false;
            event->accept();
            return;
        }
        QWidget::mouseReleaseEvent(event);
    }

    void mouseDoubleClickEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton) {
            dock_->toggleFloatingState();
            event->accept();
            return;
        }
        QWidget::mouseDoubleClickEvent(event);
    }

private:
    GuidedDockWidget* dock_{};
    QPoint pressGlobal_;
    QPoint dragOffset_;
    bool pressed_{};
    bool dragging_{};
};

const char* positionName(DockGuidePosition position)
{
    switch (position) {
    case DockGuidePosition::Top: return "top";
    case DockGuidePosition::Right: return "right";
    case DockGuidePosition::Bottom: return "bottom";
    case DockGuidePosition::Left: return "left";
    case DockGuidePosition::Center: return "center-tab";
    case DockGuidePosition::None: return "none";
    }
    return "unknown";
}

} // namespace

GuidedDockWidget::GuidedDockWidget(const QString& title, QMainWindow* host)
    : QDockWidget(title, host), host_(host)
{
    setMinimumSize(0, 0);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    setTitleBarWidget(new DockTitleBar(title, this));
}

GuidedDockWidget::~GuidedDockWidget()
{
    if (overlay_) {
        overlay_->hide();
        delete overlay_.data();
        overlay_.clear();
    }
    if (workspaceOverlay_) {
        workspaceOverlay_->hide();
        delete workspaceOverlay_.data();
        workspaceOverlay_.clear();
    }
}

QSize GuidedDockWidget::minimumSizeHint() const
{
    return {0, 0};
}

QSize GuidedDockWidget::sizeHint() const
{
    const QSize hint = QDockWidget::sizeHint();
    return {qMax(1, hint.width()), qMax(1, hint.height())};
}

void GuidedDockWidget::beginGuidedDrag(const QPoint& globalPosition)
{
    if (!host_) {
        return;
    }
    // Guide overlays are transient native tool windows.  Creating two of them
    // for every dock during application startup left dozens of hidden native
    // windows attached to QMainWindow.  Windows/Qt could then corrupt the dock
    // layout heap while an unrelated panel changed between floating and docked
    // state.  Create only the two overlays used by the active drag and keep
    // them for that dock's later drags.
    if (!overlay_) overlay_ = new DockGuideOverlay(host_);
    if (!workspaceOverlay_) {
        workspaceOverlay_ = new WorkspaceDockGuideOverlay(host_);
    }
    dragStartState_ = host_->saveState(71);
    if (!isFloating()) {
        const auto area = host_->dockWidgetArea(this);
        if (area != Qt::NoDockWidgetArea) {
            previousArea_ = area;
        }
        setFloating(true);
    }
    setAllowedAreas(Qt::NoDockWidgetArea);
    updateGuidedDrag(globalPosition);
}

void GuidedDockWidget::updateGuidedDrag(const QPoint& globalPosition)
{
    if (workspaceOverlay_) {
        const QRect workspaceGeometry(host_->mapToGlobal(QPoint{}), host_->size());
        workspaceOverlay_->showFor(workspaceGeometry, globalPosition);
    }
    target_ = dockTargetAt(globalPosition);
    if (!target_) {
        if (overlay_) overlay_->hide();
        return;
    }
    const QRect targetGeometry(target_->mapToGlobal(QPoint{}), target_->size());
    overlay_->showFor(targetGeometry, globalPosition);
}

void GuidedDockWidget::finishGuidedDrag(const QPoint& globalPosition)
{
    const auto workspacePosition = workspaceOverlay_ && workspaceOverlay_->isVisible()
        ? workspaceOverlay_->updateSelection(globalPosition)
        : DockGuidePosition::None;
    if (workspacePosition != DockGuidePosition::None) {
        clearGuide();
        if (!dockToWorkspaceEdge(workspacePosition) && !dragStartState_.isEmpty()) {
            host_->restoreState(dragStartState_, 71);
            prepareForProgrammaticDocking();
            show();
            raise();
        }
        dragStartState_.clear();
        return;
    }
    if (!overlay_ || !overlay_->isVisible() || !target_) {
        prepareForProgrammaticDocking();
        auto* screen = QGuiApplication::screenAt(globalPosition);
        if (!screen) screen = QGuiApplication::primaryScreen();
        if (screen) {
            const auto available = screen->availableGeometry();
            const auto bounded = frameGeometry().size().boundedTo(available.size());
            resize(bounded);
            move(qBound(available.left(), frameGeometry().left(),
                        available.right() - bounded.width() + 1),
                 qBound(available.top(), frameGeometry().top(),
                        available.bottom() - bounded.height() + 1));
        }
        show();
        raise();
        dragStartState_.clear();
        return;
    }
    const auto position = overlay_->updateSelection(globalPosition);
    auto* target = target_.data();
    clearGuide();
    if (position != DockGuidePosition::None) {
        if (!dockRelativeTo(target, position)) {
            if (!dragStartState_.isEmpty()) host_->restoreState(dragStartState_, 71);
            prepareForProgrammaticDocking();
            show();
            raise();
        }
    } else {
        setAllowedAreas(Qt::AllDockWidgetAreas);
        show();
        raise();
    }
    dragStartState_.clear();
}

void GuidedDockWidget::toggleFloatingState()
{
    if (isFloating()) {
        prepareForProgrammaticDocking();
        host_->addDockWidget(previousArea_, this);
        setFloating(false);
        show();
        raise();
    } else {
        const auto area = host_->dockWidgetArea(this);
        if (area != Qt::NoDockWidgetArea) {
            previousArea_ = area;
        }
        setFloating(true);
    }
}

void GuidedDockWidget::prepareForProgrammaticDocking()
{
    clearGuide();
    setAllowedAreas(Qt::AllDockWidgetAreas);
}

bool GuidedDockWidget::dockRelativeTo(QDockWidget* target, DockGuidePosition position)
{
    if (!host_ || !target || target == this || position == DockGuidePosition::None) {
        return false;
    }
    auto area = host_->dockWidgetArea(target);
    if (area == Qt::NoDockWidgetArea) {
        area = previousArea_;
    }
    prepareForProgrammaticDocking();
    if (position == DockGuidePosition::Center) {
        host_->addDockWidget(area, this);
        setFloating(false);
        host_->tabifyDockWidget(target, this);
    } else {
        // QMainWindow normally turns a split request into another tab when the
        // anchor is already tabified. Rebuild that tab group around the target
        // after splitting so the directional guides always mean a real split.
        struct TabMember {
            QPointer<QDockWidget> dock;
        };
        std::vector<TabMember> tabMembers;
        const auto siblings = host_->tabifiedDockWidgets(target);
        tabMembers.reserve(static_cast<std::size_t>(siblings.size()));
        for (auto* sibling : siblings) {
            if (!sibling || sibling == this) continue;
            tabMembers.push_back({sibling});
            host_->removeDockWidget(sibling);
        }
        host_->removeDockWidget(target);
        host_->removeDockWidget(this);
        if (auto* guidedTarget = dynamic_cast<GuidedDockWidget*>(target))
            guidedTarget->prepareForProgrammaticDocking();
        else
            target->setAllowedAreas(Qt::AllDockWidgetAreas);
        host_->addDockWidget(area, target);
        target->setFloating(false);
        target->show();
        host_->addDockWidget(area, this);
        setFloating(false);
        const auto orientation = position == DockGuidePosition::Left ||
                                         position == DockGuidePosition::Right
                                     ? Qt::Horizontal
                                     : Qt::Vertical;
        if (position == DockGuidePosition::Left || position == DockGuidePosition::Top) {
            host_->splitDockWidget(this, target, orientation);
        } else {
            host_->splitDockWidget(target, this, orientation);
        }
        for (const auto& member : tabMembers) {
            if (!member.dock) continue;
            if (auto* guidedMember = dynamic_cast<GuidedDockWidget*>(member.dock.data()))
                guidedMember->prepareForProgrammaticDocking();
            else
                member.dock->setAllowedAreas(Qt::AllDockWidgetAreas);
            host_->addDockWidget(area, member.dock);
            member.dock->setFloating(false);
            host_->tabifyDockWidget(target, member.dock);
            // A non-current member of a tab group may report an unchecked
            // toggle action on some Qt styles. Never turn that transient state
            // into a hidden/lost panel while rebuilding the split.
            member.dock->show();
        }
        target->show();
        target->raise();
    }
    previousArea_ = area;
    setMinimumSize(0, 0);
    host_->setMinimumSize(0, 0);
    show();
    raise();
    Logger::instance().write(
        LogLevel::Info, "ui.layout",
        std::format("panel={} docked_relative_to={} position={}",
                    windowTitle().toStdString(), target->windowTitle().toStdString(),
                    positionName(position)));
    const bool separated = position == DockGuidePosition::Center
        ? host_->tabifiedDockWidgets(target).contains(this)
        : !host_->tabifiedDockWidgets(target).contains(this);
    return !isFloating() && isVisible() && separated;
}

bool GuidedDockWidget::dockToWorkspaceEdge(DockGuidePosition position)
{
    if (!host_ || (position != DockGuidePosition::Top &&
                   position != DockGuidePosition::Right &&
                   position != DockGuidePosition::Bottom &&
                   position != DockGuidePosition::Left)) {
        return false;
    }
    const auto area = position == DockGuidePosition::Top
        ? Qt::TopDockWidgetArea
        : position == DockGuidePosition::Right
            ? Qt::RightDockWidgetArea
            : position == DockGuidePosition::Bottom
                ? Qt::BottomDockWidgetArea
                : Qt::LeftDockWidgetArea;
    prepareForProgrammaticDocking();
    host_->removeDockWidget(this);

    // Give the chosen band ownership of both adjacent corners so it hugs the
    // complete workspace edge instead of becoming a short local split.  This
    // must happen before insertion so QMainWindow builds the new outer band
    // with the final corner ownership from the start.
    if (position == DockGuidePosition::Left) {
        host_->setCorner(Qt::TopLeftCorner, Qt::LeftDockWidgetArea);
        host_->setCorner(Qt::BottomLeftCorner, Qt::LeftDockWidgetArea);
    } else if (position == DockGuidePosition::Right) {
        host_->setCorner(Qt::TopRightCorner, Qt::RightDockWidgetArea);
        host_->setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);
    } else if (position == DockGuidePosition::Top) {
        host_->setCorner(Qt::TopLeftCorner, Qt::TopDockWidgetArea);
        host_->setCorner(Qt::TopRightCorner, Qt::TopDockWidgetArea);
    } else {
        host_->setCorner(Qt::BottomLeftCorner, Qt::BottomDockWidgetArea);
        host_->setCorner(Qt::BottomRightCorner, Qt::BottomDockWidgetArea);
    }

    // The direction is intentionally perpendicular to the edge: left/right
    // need a new column (horizontal split), while top/bottom need a new row
    // (vertical split).  The previous inverse mapping merely appended the dock
    // inside the existing edge stack, so it covered only one local panel.
    const auto outerBandDirection =
        position == DockGuidePosition::Left ||
                position == DockGuidePosition::Right
            ? Qt::Horizontal
            : Qt::Vertical;
    host_->addDockWidget(area, this, outerBandDirection);
    setFloating(false);
    previousArea_ = area;
    setMinimumSize(0, 0);
    show();
    raise();
    Logger::instance().write(
        LogLevel::Info, "ui.layout",
        std::format("panel={} docked_to_workspace_edge={}",
                    windowTitle().toStdString(), positionName(position)));
    return !isFloating() && isVisible() && host_->dockWidgetArea(this) == area;
}

bool GuidedDockWidget::saveVisibleGuideOverlay(const QString& outputPath) const
{
    return overlay_ && overlay_->isVisible() && overlay_->grab().save(outputPath);
}

bool GuidedDockWidget::saveVisibleWorkspaceGuideOverlay(const QString& outputPath) const
{
    return workspaceOverlay_ && workspaceOverlay_->isVisible() &&
           workspaceOverlay_->grab().save(outputPath);
}

QDockWidget* GuidedDockWidget::dockTargetAt(const QPoint& globalPosition) const
{
    if (!host_) {
        return nullptr;
    }
    QDockWidget* bestTarget = nullptr;
    qsizetype bestArea = 0;
    const auto candidates = host_->findChildren<QDockWidget*>(QString{},
                                                              Qt::FindDirectChildrenOnly);
    for (auto* candidate : candidates) {
        if (!candidate || candidate == this || !candidate->isVisible() ||
            candidate->isFloating()) {
            continue;
        }
        const QRect geometry(candidate->mapToGlobal(QPoint{}), candidate->size());
        if (!geometry.contains(globalPosition)) {
            continue;
        }
        const qsizetype area = static_cast<qsizetype>(geometry.width()) * geometry.height();
        if (!bestTarget || area < bestArea) {
            bestTarget = candidate;
            bestArea = area;
        }
    }
    return bestTarget;
}

void GuidedDockWidget::clearGuide()
{
    target_.clear();
    if (overlay_) {
        overlay_->hide();
    }
    if (workspaceOverlay_) {
        workspaceOverlay_->hide();
    }
}

} // namespace planetcapture::ui
