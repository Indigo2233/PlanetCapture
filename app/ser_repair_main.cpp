#include "planetcapture/recording/ser_recovery.hpp"

#include <filesystem>
#include <iostream>
#include <string_view>

int main(int argc, char** argv)
{
    if (argc != 2 && argc != 3) {
        std::cerr << "Usage:\n"
                  << "  planetcapture_ser_repair <capture.ser>\n"
                  << "  planetcapture_ser_repair --inspect <capture.ser>\n"
                  << "  planetcapture_ser_repair --mark-little-endian <capture.ser>\n";
        return 2;
    }

    const auto option = argc == 3 ? std::string_view(argv[1]) : std::string_view{};
    if (argc == 3 && option != "--inspect" && option != "--mark-little-endian") {
        std::cerr << "Unknown option: " << option << '\n';
        return 2;
    }
    const std::filesystem::path path(argv[argc - 1]);
    const auto inspection = planetcapture::inspectSerFile(path);
    if (!inspection.validHeader) {
        std::cerr << "Cannot repair: " << inspection.message << '\n';
        return 1;
    }
    if (option == "--inspect") {
        std::cout << "SER " << inspection.format.width << 'x'
                  << inspection.format.height << " depth="
                  << inspection.format.pixelDepthPerPlane << " frames="
                  << inspection.declaredFrames << " pixels="
                  << (inspection.format.littleEndianPixels ? "little-endian" : "big-endian")
                  << " finalized=" << (inspection.finalized ? "yes" : "no")
                  << ". " << inspection.message << '\n';
        return 0;
    }
    if (option == "--mark-little-endian") {
        const auto repair = planetcapture::markSerPixelsLittleEndian(path);
        if (!repair.changed) {
            if (inspection.format.littleEndianPixels) {
                std::cout << "No repair needed: " << repair.message << '\n';
                return 0;
            }
            std::cerr << "Repair failed: " << repair.message << '\n';
            return 1;
        }
        std::cout << repair.message << ": " << path.filename().string() << '\n';
        return 0;
    }
    if (inspection.finalized) {
        std::cout << "No repair needed: " << inspection.message << '\n';
        return 0;
    }

    const auto repair = planetcapture::repairIncompleteSerFile(path);
    if (!repair.repaired) {
        std::cerr << "Repair failed: " << repair.message << '\n';
        return 1;
    }
    std::cout << "Recovered " << repair.recoveredFrames << " frames";
    if (repair.discardedBytes > 0) {
        std::cout << "; discarded " << repair.discardedBytes
                  << " bytes from a partial final frame";
    }
    std::cout << ". " << repair.message << '\n';
    return 0;
}
