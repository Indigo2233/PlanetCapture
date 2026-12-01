#pragma once

#include <QDockWidget>
#include <QPointer>

class QMainWindow;
class QWidget;

namespace planetcapture::ui {

enum class DockGuidePosition {
    None,
    Top,
    Right,
    Bottom,
    Left,
    Center,
};

class DockGuideOverlay;
class WorkspaceDockGuideOverlay;

class GuidedDockWidget final : public QDockWidget {
public:
    GuidedDockWidget(const QString& title, QMainWindow* host);
    ~GuidedDockWidget() override;

    [[nodiscard]] QSize minimumSizeHint() const override;
    [[nodiscard]] QSize sizeHint() const override;

    void beginGuidedDrag(const QPoint& globalPosition);
    void updateGuidedDrag(const QPoint& globalPosition);
    void finishGuidedDrag(const QPoint& globalPosition);
    void toggleFloatingState();
    void prepareForProgrammaticDocking();
    bool dockRelativeTo(QDockWidget* target, DockGuidePosition position);
    bool dockToWorkspaceEdge(DockGuidePosition position);
    [[nodiscard]] bool saveVisibleGuideOverlay(const QString& outputPath) const;
    [[nodiscard]] bool saveVisibleWorkspaceGuideOverlay(const QString& outputPath) const;

    [[nodiscard]] static constexpr int guidePositionCount() noexcept { return 5; }
    [[nodiscard]] static constexpr int workspaceGuidePositionCount() noexcept { return 4; }

private:
    [[nodiscard]] QDockWidget* dockTargetAt(const QPoint& globalPosition) const;
    void clearGuide();

    QMainWindow* host_{};
    QPointer<DockGuideOverlay> overlay_;
    QPointer<WorkspaceDockGuideOverlay> workspaceOverlay_;
    QPointer<QDockWidget> target_;
    QByteArray dragStartState_;
    Qt::DockWidgetArea previousArea_{Qt::LeftDockWidgetArea};
};

} // namespace planetcapture::ui
