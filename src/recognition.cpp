#include "recognition.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace recognition {
namespace {

const std::uint8_t* pixel(const desktop::Frame& frame, long x, long y) {
    return frame.bgra.data() + (static_cast<std::size_t>(y) * frame.width + x) * 4;
}

std::vector<Sample> sample_grid(const desktop::Frame& frame, RECT bounds, long steps) {
    const auto columns = std::min(steps, bounds.right - bounds.left);
    const auto rows = std::min(steps, bounds.bottom - bounds.top);
    std::vector<Sample> samples;
    samples.reserve(columns * rows);
    for (long row = 0; row < rows; ++row) {
        for (long column = 0; column < columns; ++column) {
            const POINT offset{(2 * column + 1) * (bounds.right - bounds.left) / (2 * columns),
                               (2 * row + 1) * (bounds.bottom - bounds.top) / (2 * rows)};
            const auto* bgr = pixel(frame, bounds.left + offset.x, bounds.top + offset.y);
            samples.push_back({offset, {bgr[0], bgr[1], bgr[2]}});
        }
    }
    return samples;
}

int error_limit(std::size_t samples, double similarity) {
    return static_cast<int>(std::floor((1.0 - similarity) * (samples * 3 * 255) + 1e-6));
}

int color_error(const desktop::Frame& frame, POINT origin, const std::vector<Sample>& samples, int limit) {
    int error = 0;
    for (const auto& sample : samples) {
        const auto* bgr = pixel(frame, origin.x + sample.offset.x, origin.y + sample.offset.y);
        error += std::abs(bgr[0] - sample.bgr[0]) + std::abs(bgr[1] - sample.bgr[1]) +
                 std::abs(bgr[2] - sample.bgr[2]);
        if (error > limit) {
            break;
        }
    }
    return error;
}

std::optional<Match> find_at_size(const desktop::Frame& frame, const Template& reference, RECT search,
                                  double minimum_similarity) {
    RECT bounds{};
    if (!IntersectRect(&bounds, &search, &frame.client_area)) {
        return std::nullopt;
    }
    // A looser first pass rejects obvious mismatches before checking the denser grid.
    const auto anchor_limit = error_limit(reference.anchors.size(), minimum_similarity - 0.09);
    auto best_error = error_limit(reference.detail.size(), minimum_similarity) + 1;
    std::optional<Match> best;
    for (long y = bounds.top; y <= bounds.bottom - reference.size.cy; ++y) {
        for (long x = bounds.left; x <= bounds.right - reference.size.cx; ++x) {
            if (color_error(frame, {x, y}, reference.anchors, anchor_limit) > anchor_limit) {
                continue;
            }
            const auto error = color_error(frame, {x, y}, reference.detail, best_error - 1);
            if (error < best_error) {
                best_error = error;
                best = Match{{x, y, x + reference.size.cx, y + reference.size.cy},
                             1.0 - error / (reference.detail.size() * 3.0 * 255.0)};
                if (error == 0) {
                    return best;
                }
            }
        }
    }
    return best;
}

Template resize(const Template& reference, SIZE size) {
    Template result{size, reference.anchors, reference.detail, {}};
    const auto scale_samples = [&](std::vector<Sample>& samples) {
        for (auto& sample : samples) {
            sample.offset.x = (2 * sample.offset.x + 1) * size.cx / (2 * reference.size.cx);
            sample.offset.y = (2 * sample.offset.y + 1) * size.cy / (2 * reference.size.cy);
        }
    };
    scale_samples(result.anchors);
    scale_samples(result.detail);
    return result;
}

} // namespace

Template make_template(const desktop::Frame& frame, RECT bounds) {
    RECT valid{};
    if (!IntersectRect(&valid, &bounds, &frame.client_area) || !EqualRect(&valid, &bounds) ||
        bounds.right - bounds.left < 6 || bounds.bottom - bounds.top < 6) {
        throw std::invalid_argument("Select at least a 6 x 6 pixel area inside the client image.");
    }
    return {{bounds.right - bounds.left, bounds.bottom - bounds.top},
            sample_grid(frame, bounds, 5), sample_grid(frame, bounds, 18), sample_grid(frame, bounds, 30)};
}

std::optional<Match> find(const desktop::Frame& frame, const Template& reference, RECT search) {
    return find_at_size(frame, reference, search, match_threshold);
}

std::optional<Match> find_scaled(const desktop::Frame& frame, const Template& reference, RECT search,
                                 double base_scale, double minimum_similarity) {
    constexpr std::array scales{1.0, 0.96, 1.04, 0.92, 1.08, 0.88, 1.12, 0.84, 1.16, 0.80, 1.20, 0.76, 1.24};
    std::optional<Match> best;
    for (const auto factor : scales) {
        const auto scale = base_scale * factor;
        const SIZE size{std::lround(reference.size.cx * scale), std::lround(reference.size.cy * scale)};
        if (size.cx < 6 || size.cy < 6 || size.cx > search.right - search.left || size.cy > search.bottom - search.top) {
            continue;
        }
        if (auto match = find_at_size(frame, resize(reference, size), search,
                                      best ? best->similarity : minimum_similarity);
            match && (!best || match->similarity > best->similarity)) {
            best = match;
            if (best->similarity == 1.0) {
                break;
            }
        }
    }
    return best;
}

} // namespace recognition
