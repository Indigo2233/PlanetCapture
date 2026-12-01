#include "match.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>

namespace fs = std::filesystem;
using namespace sparse;
namespace {
int run(const std::vector<fs::path> &args) {
    if (args.size() < 2 || args[1] == "--help") {
        std::cout << "PlanetCapture sparse-field solver\n"
                  << "planetcapture_sparse_solver --image frame.fits --ra-hours H --dec DEG --scale "
                     "ARCSEC_PER_PIXEL "
                     "[--radius DEG] [--catalog DIR] [--output FILE]\n"
                  << "Radius defaults to 3 degrees (0.05 to 6). Output is a FITS WCS key/value listing.\n";
        return args.size() < 2 ? 2 : 0;
    }
    std::map<std::string, fs::path> opts;
    for (size_t i = 1; i < args.size(); i += 2) {
        auto key = args[i].string();
        if (i + 1 == args.size() ||
            (key != "--image" && key != "--ra-hours" && key != "--dec" && key != "--scale" &&
             key != "--radius" && key != "--catalog" && key != "--output"))
            throw std::runtime_error("Invalid option or missing value: " + key);
        opts[key] = args[i + 1];
    }
    if (!opts.contains("--image"))
        throw std::runtime_error("Missing --image");
    if (opts.contains("--output") && fs::exists(opts.at("--output")) &&
        fs::equivalent(opts.at("--output"), opts.at("--image")))
        throw std::runtime_error("Output would overwrite input FITS");
    auto number = [&](const std::string &key, double lo, double hi) {
        if (!opts.contains(key))
            throw std::runtime_error("Missing " + key);
        auto arg = opts[key].string();
        size_t used = 0;
        double value = std::stod(arg, &used);
        if (used != arg.size() || !std::isfinite(value) || value < lo || value > hi)
            throw std::runtime_error("Out-of-range " + key);
        return value;
    };
    std::ostringstream out;
    std::ostringstream inputs;
    inputs << std::setprecision(14);
    out << std::setprecision(14);
    int code = 1;
    try {
        const double ra = number("--ra-hours", 0, 24), dec = number("--dec", -90, 90);
        const double scale = number("--scale", 0.01, 30);
        const double radius = opts.contains("--radius") ? number("--radius", 0.05, 6) : 3;
        inputs << "HINT_RA_H=" << ra << "\nHINT_DEC_DEG=" << dec << "\nRADIUS_DEG=" << radius
               << "\nHINT_SCALE_ARCSEC=" << scale << "\n";
        Tangent hint({ra * 15, dec});
        auto field = detect(opts.at("--image"), scale);
        inputs << "DETECTED=" << field.sources.size() << "\n";
        std::cerr << "Usable image sources (up to 24): " << field.sources.size() << "\n";
        if (field.sources.size() < 4)
            throw std::runtime_error("Fewer than four usable point sources");
        const double diagonal = std::hypot(field.width, field.height) * scale / 3600;
        if (diagonal > 2 || diagonal < 0.012 || std::min(field.width, field.height) * scale / 3600 < 0.008)
            throw std::runtime_error("Field outside the supported narrow-field range");
        auto stars = readCatalog(opts.contains("--catalog") ? opts.at("--catalog") : fs::path("C:/astap"),
                                 hint, radius + 0.57 * diagonal);
        auto outcome = match(field, stars, hint, scale, radius);
        if (!outcome.solution)
            throw std::runtime_error(outcome.message);
        const auto &s = *outcome.solution;
        const Point axis = s.plate.axis * (1. / 3600);
        out << "PLTSOLVD=T\nCTYPE1=RA---TAN\nCTYPE2=DEC--TAN\nCRPIX1=" << (field.width + 1) * 0.5
            << "\nCRPIX2=" << (field.height + 1) * 0.5 << "\nCRVAL1=" << s.center.x
            << "\nCRVAL2=" << s.center.y << "\nCD1_1=" << axis.x << "\nCD2_1=" << axis.y
            << "\nCD1_2=" << -s.plate.parity * axis.y << "\nCD2_2=" << s.plate.parity * axis.x
            << "\nPLTSOLVDN=" << s.count << "\nRMS_ARCSEC=" << s.rms << "\n";
        code = 0;
    } catch (const std::exception &e) {
        out << "PLTSOLVD=F\nERROR=" << e.what() << "\n";
    }
    out << inputs.str();
    std::cout << out.str();
    if (opts.contains("--output")) {
        std::ofstream file(opts.at("--output"), std::ios::trunc);
        file << out.str();
        file.close();
        if (!file)
            throw std::runtime_error("Cannot write result");
    }
    return code;
}
} // namespace
#ifdef _WIN32
int wmain(int argc, wchar_t **argv) {
#else
int main(int argc, char **argv) {
#endif
    try {
        return run(std::vector<fs::path>(argv, argv + argc));
    } catch (const std::exception &e) {
        std::cerr << e.what() << "\n";
        return 2;
    }
}
