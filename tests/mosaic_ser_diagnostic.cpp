#include "mosaic_registration.hpp"

#include <QCoreApplication>
#include <QImage>

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {

std::uint32_t readU32(std::istream& input)
{
    std::array<unsigned char, 4> bytes{};
    input.read(reinterpret_cast<char*>(bytes.data()), bytes.size());
    if (!input) throw std::runtime_error("truncated SER header");
    return static_cast<std::uint32_t>(bytes[0]) |
        (static_cast<std::uint32_t>(bytes[1]) << 8U) |
        (static_cast<std::uint32_t>(bytes[2]) << 16U) |
        (static_cast<std::uint32_t>(bytes[3]) << 24U);
}

QImage readFrame(const std::filesystem::path& path, std::uint32_t index)
{
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("cannot open SER");
    std::array<char, 14> magic{};
    input.read(magic.data(), magic.size());
    if (std::string_view(magic.data(), magic.size()) != "LUCAM-RECORDER")
        throw std::runtime_error("invalid SER magic");
    static_cast<void>(readU32(input));
    const auto colorId = readU32(input);
    static_cast<void>(readU32(input));
    const auto width = readU32(input);
    const auto height = readU32(input);
    const auto depth = readU32(input);
    const auto frames = readU32(input);
    if (width == 0 || height == 0 || width > 20'000 || height > 20'000 ||
        (depth != 8 && depth != 16) || index >= frames ||
        (colorId != 0 && (colorId < 8 || colorId > 11)))
        throw std::runtime_error("unsupported SER geometry, format or index");
    const auto bytesPerSample = depth / 8U;
    const auto frameBytes = static_cast<std::uint64_t>(width) * height *
        bytesPerSample;
    input.seekg(178 + static_cast<std::streamoff>(frameBytes * index));
    std::vector<unsigned char> data(static_cast<std::size_t>(frameBytes));
    input.read(reinterpret_cast<char*>(data.data()),
               static_cast<std::streamsize>(data.size()));
    if (!input) throw std::runtime_error("truncated SER frame");
    QImage image(static_cast<int>(width), static_cast<int>(height),
                 QImage::Format_Grayscale8);
    for (std::uint32_t y = 0; y < height; ++y) {
        auto* row = image.scanLine(static_cast<int>(y));
        const auto* source = data.data() +
            static_cast<std::size_t>(y) * width * bytesPerSample;
        for (std::uint32_t x = 0; x < width; ++x)
            row[x] = source[x * bytesPerSample + bytesPerSample - 1U];
    }
    return image;
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    const auto arguments = application.arguments();
    if (arguments.size() != 5 && arguments.size() != 6) {
        std::cerr << "usage: mosaic_ser_diagnostic first.ser second.ser "
                     "first-index second-index [output-directory]\n";
        return 2;
    }
    try {
        const auto first = readFrame(
            std::filesystem::path(arguments[1].toStdWString()),
            arguments[3].toUInt());
        const auto second = readFrame(
            std::filesystem::path(arguments[2].toStdWString()),
            arguments[4].toUInt());
        const auto forward = planetcapture::ui::registerMosaicTranslation(
            first, second);
        const auto reverse = planetcapture::ui::registerMosaicTranslation(
            second, first);
        std::cout << "forward valid=" << forward.valid << " dx="
                  << forward.cameraCenterDisplacementPixels.x() << " dy="
                  << forward.cameraCenterDisplacementPixels.y() << " score="
                  << forward.score << " overlap=" << forward.overlap << '\n'
                  << "reverse valid=" << reverse.valid << " dx="
                  << reverse.cameraCenterDisplacementPixels.x() << " dy="
                  << reverse.cameraCenterDisplacementPixels.y() << " score="
                  << reverse.score << " overlap=" << reverse.overlap << '\n';
        if (arguments.size() == 6) {
            first.scaled(600, 600, Qt::KeepAspectRatio,
                         Qt::SmoothTransformation)
                .save(arguments[5] + QStringLiteral("/first.png"));
            second.scaled(600, 600, Qt::KeepAspectRatio,
                          Qt::SmoothTransformation)
                .save(arguments[5] + QStringLiteral("/second.png"));
        }
        return forward.valid && reverse.valid ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
