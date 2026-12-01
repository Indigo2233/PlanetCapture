#include "telescope_profile_panel.hpp"
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFont>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <cmath>
#include <cstdio>
#include <stdexcept>
using namespace planetcapture::ui;
namespace {
void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
bool near(double left, double right) { return std::abs(left - right) < .01; }
QJsonArray profiles() { return QJsonDocument::fromJson(QSettings{}.value("equipment/telescopes/profilesJson").toByteArray()).array(); }
void tests() {
    QSettings settings;
    settings.setValue("plateSolve/focal", 1420.0);
    settings.setValue("science/aperture", 102.0);
    settings.setValue("equipment/optics/name", "Legacy optics");
    TelescopeProfilePanel panel;
    auto* selector = panel.findChild<QComboBox*>("telescopeProfileSelector");
    require(selector && selector->count() == 1, "migrate exactly one optical assembly");
    require(near(panel.focalLengthControl()->value(), 1420) && near(panel.apertureControl()->value(), 102), "preserve legacy focal length/aperture");
    require(panel.nameControl()->text() == "Legacy optics" && !panel.selectedId().isEmpty(), "migrate name and stable ID");
    const auto first = panel.selectedId();
    int notifications{}; panel.onOpticsChanged = [&] { ++notifications; };
    const auto second = panel.addProfile(QStringLiteral("寻星镜"));
    require(!second.isEmpty() && second != first && selector->count() == 2 && panel.selectedId() == second, "add/select optical assembly without connecting");
    panel.focalLengthControl()->setValue(400);
    panel.apertureControl()->setValue(80);
    require(near(settings.value("equipment/optics/focalLengthMm").toDouble(), 400) && near(settings.value("equipment/optics/apertureMm").toDouble(), 80), "legacy global optics mirrors selected assembly");
    require(panel.focalRatioLabel()->text().contains("5.00"), "derive focal ratio");
    panel.nameControl()->setText(QStringLiteral("寻星镜 · 改名"));
    require(selector->currentText() == QStringLiteral("寻星镜 · 改名") && panel.selectedId() == second, "rename keeps assembly identity");
    require(panel.findChild<QLabel*>("telescopeProfileStatus")->text().contains(QStringLiteral("改名")), "rename updates active status");
    require(panel.selectProfile(first) && near(panel.focalLengthControl()->value(), 1420) && near(panel.apertureControl()->value(), 102), "switch restores independent optical parameters");
    const auto before = notifications;
    panel.selectProfile(second);
    require(notifications == before + 1 && near(panel.focalLengthControl()->value(), 400), "switch publishes one coherent optics update");
    require(!panel.selectProfile("deleted-or-missing-id") && panel.selectedId() == second, "missing suite assembly does not change selection");
    require(panel.addProfile(" ").isEmpty() && selector->count() == 2, "empty assembly names are not created");
    {
        TelescopeProfilePanel restored;
        require(restored.selectedId() == second && near(restored.focalLengthControl()->value(), 400) && near(restored.apertureControl()->value(), 80), "restore selected assembly/parameters after reopen");
        require(restored.nameControl()->text() == QStringLiteral("寻星镜 · 改名"), "restore renamed assembly");
        require(restored.removeSelectedProfile() && restored.selectedId() == first && profiles().size() == 1, "delete selected assembly and choose surviving configuration");
        restored.focalLengthControl()->setValue(2260);
        require(near(profiles().first().toObject()["focalLengthMm"].toDouble(), 2260), "programmatic calibration updates the selected profile");
        restored.mayPersist = [] { return false; };
        restored.focalLengthControl()->setValue(3300);
        require(near(settings.value("equipment/optics/focalLengthMm").toDouble(), 2260), "respect headless/test persistence guard");
    }
    TelescopeProfilePanel afterDelete;
    require(afterDelete.findChild<QComboBox*>("telescopeProfileSelector")->count() == 1 && afterDelete.selectedId() == first && near(afterDelete.focalLengthControl()->value(), 2260), "deleted profile stays deleted across reopen");
    require(afterDelete.removeSelectedProfile() && profiles().isEmpty(), "can delete the final custom profile");
    TelescopeProfilePanel empty;
    require(empty.findChild<QComboBox*>("telescopeProfileSelector")->count() == 0 && !empty.nameControl()->isEnabled(), "empty configuration does not remigrate deleted profiles");
    require(!empty.findChild<QPushButton*>("removeTelescopeProfileButton")->isEnabled() && !empty.removeSelectedProfile(), "empty list deletion is safe");
    require(near(empty.focalLengthControl()->value(), 2260), "retain last valid optical scale when no assembly is selected");
    require(!empty.addProfile(QStringLiteral("新主镜")).isEmpty() && profiles().size() == 1, "can add again after deleting every profile");
    const auto artifacts = qEnvironmentVariable("PLANETCAPTURE_ARTIFACT_DIR");
    if (!artifacts.isEmpty()) {
        QDir().mkpath(artifacts); empty.resize(900, 480);
        require(empty.grab().save(QDir(artifacts).filePath("telescope-profile-panel.png")), "render optical equipment page");
    }
}
}
int main(int argc, char** argv) {
    QApplication application(argc, argv); QTemporaryDir directory;
    QFont font = application.font(); font.setFamilies({"Microsoft YaHei UI", "Microsoft YaHei", "Segoe UI"}); font.setPointSize(10); application.setFont(font);
    QCoreApplication::setOrganizationName("PlanetCaptureTelescopeIsolatedTests"); QCoreApplication::setApplicationName("tests");
    QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory.path());
    try { tests(); std::puts("PASS: optical profiles migration, add/delete/rename/switch, persistence, global mirrors, calibration updates"); return 0; }
    catch (const std::exception& error) { std::fprintf(stderr, "FAIL: %s\n", error.what()); return 1; }
}
