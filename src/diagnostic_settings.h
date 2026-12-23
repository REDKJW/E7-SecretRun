#pragma once

#include "diagnostic_timing.h"

#include <filesystem>

namespace diagnostic_settings {

inline constexpr int default_overseer_percent = 88;
inline constexpr int min_overseer_percent = 70;
inline constexpr int max_overseer_percent = 100;

struct Values {
    diagnostic_timing::Profile timing = diagnostic_timing::defaults();
    int overseer_percent = default_overseer_percent;
    bool operator==(const Values&) const = default;
};

std::filesystem::path user_path();
std::optional<Values> load(const std::filesystem::path& path);
void save(const std::filesystem::path& path, const Values& values);

} // namespace diagnostic_settings
