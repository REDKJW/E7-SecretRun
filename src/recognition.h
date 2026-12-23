#pragma once

#include "windows_backend.h"

#include <array>
#include <optional>

namespace recognition {

inline constexpr double match_threshold = 0.93;

struct Sample {
    POINT offset;
    std::array<std::uint8_t, 3> bgr;
};

struct Template {
    SIZE size;
    std::vector<Sample> anchors;
    std::vector<Sample> detail;
    std::vector<Sample> dense;
};

struct Match {
    RECT bounds;
    double similarity;
};

Template make_template(const desktop::Frame& frame, RECT bounds);
std::optional<Match> find(const desktop::Frame& frame, const Template& reference, RECT search);
std::optional<Match> find_scaled(const desktop::Frame& frame, const Template& reference, RECT search,
                                 double base_scale, double minimum_similarity);

} // namespace recognition
