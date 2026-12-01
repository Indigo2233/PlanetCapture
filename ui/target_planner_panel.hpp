#pragma once

#include "planetcapture/processing/plate_solver.hpp"

#include <QWidget>

#include <cstdint>
#include <functional>
#include <optional>
#include <tuple>
#include <vector>

class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QNetworkAccessManager;
class QPushButton;
class QTableWidget;

namespace planetcapture::ui {

class TargetSkyChart;

struct TargetSatelliteEphemeris {
    QString name;
    double rightAscensionHours{};
    double declinationDegrees{};
    double magnitude{};
};

class TargetPlannerPanel final : public QWidget {
public:
    using OpticsProvider =
        std::function<std::tuple<double, double, std::uint32_t, std::uint32_t>()>;
    using TargetAction = std::function<void(
        double, double, std::function<void(bool, const QString&)>)>;
    using SelectionHandler = std::function<void(const QString&, double, double)>;
    using SatelliteHandler =
        std::function<void(std::vector<TargetSatelliteEphemeris>)>;
    using StatusHandler = std::function<void(const QString&, bool)>;

    explicit TargetPlannerPanel(QWidget* parent = nullptr);

    void setOpticsProvider(OpticsProvider provider);
    void setSlewHandler(TargetAction handler);
    void setCenterHandler(TargetAction handler);
    void setSelectionHandler(SelectionHandler handler);
    void setSatelliteHandler(SatelliteHandler handler);
    void setStatusHandler(StatusHandler handler);
    void setPlateSolution(const PlateSolveResult& solution);
    void refreshOptics();
    [[nodiscard]] bool selectTargetByName(const QString& name);
    void slewSunForAutomation(std::function<void(bool, const QString&)> completion);

private:
    void filterCatalog();
    void selectRow(int row);
    void selectCoordinates(double raHours, double decDegrees,
                           const QString& name = {});
    void resolveOnline();
    void resolveSolarSystem(const QString& command);
    void resolveSatellites(const QString& primaryCommand);
    void resolveSesame(const QString& query);
    void runTargetAction(bool closedLoop);
    void updateFieldOfView();
    void setStatus(const QString& message, bool error = false);

    OpticsProvider opticsProvider_;
    TargetAction slewHandler_;
    TargetAction centerHandler_;
    SelectionHandler selectionHandler_;
    SatelliteHandler satelliteHandler_;
    StatusHandler statusHandler_;
    QNetworkAccessManager* network_{};
    QLineEdit* search_{};
    QTableWidget* results_{};
    QDoubleSpinBox* ra_{};
    QDoubleSpinBox* dec_{};
    QLabel* selectedName_{};
    QLabel* fieldOfView_{};
    QLabel* status_{};
    QPushButton* slewButton_{};
    QPushButton* centerButton_{};
    TargetSkyChart* chart_{};
    QString selectedNameText_;
    QString selectedHorizonsCommand_;
    bool selectedSolarWarning_{};
    bool resolving_{};
    std::uint64_t targetRequestGeneration_{};
    std::uint64_t satelliteRequestGeneration_{};
};

} // namespace planetcapture::ui
