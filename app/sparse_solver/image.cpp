#include "image.hpp"
#include <array>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>

namespace sparse {
namespace {
float median(std::vector<float> &v) {
    const auto mid = v.begin() + v.size() / 2;
    std::nth_element(v.begin(), mid, v.end());
    return *mid;
}
struct Detection {
    Point position;
    double flux;
};
} // namespace

Field detect(const std::filesystem::path &fits, double scale) {
    std::ifstream file(fits, std::ios::binary);
    std::map<std::string, std::string> header;
    bool end = false;
    for (int block = 0; !end; ++block) {
        std::array<char, 2880> data{};
        if (block > 128 || !file.read(data.data(), data.size()))
            throw std::runtime_error("Cannot read FITS primary header");
        for (size_t i = 0; i < data.size(); i += 80) {
            std::string key(data.data() + i, 8);
            key.erase(key.find_last_not_of(' ') + 1);
            if (key == "END") {
                end = true;
                break;
            }
            if (data[i + 8] == '=')
                header[key] = std::string(data.data() + i + 10, 70);
        }
    }
    if (!header.contains("SIMPLE") || std::stoi(header.at("NAXIS")) != 2)
        throw std::runtime_error("Expected a two-dimensional primary FITS image");
    const int w = std::stoi(header.at("NAXIS1")), h = std::stoi(header.at("NAXIS2"));
    const int bits = std::stoi(header.at("BITPIX"));
    if ((bits != 8 && bits != 16) || w < 32 || h < 32 || w > 32768 || h > 32768 ||
        static_cast<long long>(w) * h > 150000000)
        throw std::runtime_error("Expected an 8/16-bit FITS frame within supported dimensions");
    double sign = header.contains("BSCALE") ? std::stod(header.at("BSCALE")) : 1;
    if (!std::isfinite(sign) || sign == 0)
        throw std::runtime_error("Invalid FITS BSCALE");
    sign = sign < 0 ? -1 : 1; // local background subtraction cancels BZERO and the scale magnitude
    // Cropping preserves the PSF sampling. Set the filter size in sky units.
    const int bin = std::clamp(int(std::lround(0.52 / scale)), 1, 4), nx = w / bin, ny = h / bin;
    std::vector<float> sums(size_t(nx) * ny), peak(sums.size(), -1e10f);
    std::vector<unsigned char> row(size_t(w) * (bits / 8));
    for (int y = 0; y < h; ++y) {
        if (!file.read(reinterpret_cast<char *>(row.data()), row.size()))
            throw std::runtime_error("Truncated FITS pixels");
        if (y / bin >= ny)
            continue;
        for (int x = 0; x < nx * bin; ++x) {
            int value = bits == 8 ? row[x] : (row[2 * x] << 8) + row[2 * x + 1];
            if (bits == 16 && value >= 32768)
                value -= 65536;
            float pixel = static_cast<float>(value * sign);
            const auto i = (y / bin) * nx + x / bin;
            sums[i] += pixel;
            peak[i] = std::max(peak[i], pixel);
        }
    }
    if (bin > 1)
        for (size_t i = 0; i < sums.size(); ++i)
            sums[i] -= peak[i]; // suppress isolated hot pixels
    std::vector<float> smooth(sums.size()), signal(sums.size());
    if (bin == 1) {
        for (int y = 1; y < ny - 1; ++y)
            for (int x = 1; x < nx - 1; ++x) {
                const int i = y * nx + x;
                const float neighbour = std::max({sums[i - 1], sums[i + 1], sums[i - nx], sums[i + nx]});
                peak[i] = std::min(sums[i], neighbour);
            }
        sums.swap(peak);
    }
    for (int y = 1; y < ny - 1; ++y)
        for (int x = 1; x < nx - 1; ++x) {
            const int i = y * nx + x;
            smooth[i] = (4 * sums[i] + 2 * (sums[i - 1] + sums[i + 1] + sums[i - nx] + sums[i + nx]) +
                         sums[i - nx - 1] + sums[i - nx + 1] + sums[i + nx - 1] + sums[i + nx + 1]) /
                        16;
        }
    constexpr int tile = 48;
    for (int y0 = 1; y0 < ny - 1; y0 += tile)
        for (int x0 = 1; x0 < nx - 1; x0 += tile) {
            const int xe = std::min(nx - 1, x0 + tile), ye = std::min(ny - 1, y0 + tile);
            std::vector<float> local;
            // Use a full neighbourhood even for a partial tile at the right/bottom edge.
            for (int y = std::max(1, ye - tile); y < ye; ++y)
                for (int x = std::max(1, xe - tile); x < xe; ++x)
                    local.push_back(smooth[y * nx + x]);
            const float sky = median(local);
            for (auto &v : local)
                v = std::abs(v - sky);
            const float noise = std::max(0.3f, 1.4826f * median(local));
            for (int y = y0; y < ye; ++y)
                for (int x = x0; x < xe; ++x)
                    signal[y * nx + x] = (smooth[y * nx + x] - sky) / noise;
        }
    std::vector<Detection> objects;
    std::vector<int> stack;
    for (int i = 0; i < nx * ny; ++i) {
        if (signal[i] < 6)
            continue;
        stack = {i};
        double flux = 0, xsum = 0, ysum = 0, xx = 0, yy = 0, xy = 0;
        int count = 0;
        // Negating on enqueue preserves the weight and prevents revisiting neighbours.
        signal[i] = -signal[i];
        while (!stack.empty()) {
            const int j = stack.back();
            stack.pop_back();
            const int x = j % nx, y = j / nx;
            const double weight = -signal[j] - 2.8, dx = x - i % nx, dy = y - i / nx;
            flux += weight;
            xsum += dx * weight;
            ysum += dy * weight;
            xx += dx * dx * weight;
            yy += dy * dy * weight;
            xy += dx * dy * weight;
            ++count;
            for (int k : {j - 1, j + 1, j - nx, j + nx}) {
                if (signal[k] > 2.8f) {
                    signal[k] = -signal[k];
                    stack.push_back(k);
                }
            }
        }
        const double cx = xsum / flux, cy = ysum / flux;
        const double vx = xx / flux - cx * cx, vy = yy / flux - cy * cy, cov = xy / flux - cx * cy;
        const double sum = vx + vy, spread = std::hypot(vx - vy, 2 * cov);
        if (count < 5 || sum < 0.65 || sum > 250 || spread > 0.9 * sum)
            continue;
        objects.push_back({{(i % nx + cx + 0.5) * bin - w * 0.5, (i / nx + cy + 0.5) * bin - h * 0.5}, flux});
    }
    std::sort(objects.begin(), objects.end(), [](auto &a, auto &b) { return a.flux > b.flux; });
    Field field{w, h, {}};
    for (auto &o : objects) {
        if (field.sources.size() >= 24)
            break;
        field.sources.push_back(o.position);
    }
    return field;
}
} // namespace sparse
