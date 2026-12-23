#include "diagnostic_timing.h"

#include <condition_variable>
#include <cstdint>
#include <limits>
#include <mutex>

namespace diagnostic_timing {

Profile defaults() {
    Profile profile{};
    for (std::size_t i = 0; i < fields.size(); ++i) {
        profile[i] = {fields[i].default_delay, true};
    }
    return profile;
}

std::optional<Setting> parse(const Field& field, std::wstring_view input) {
    const auto first = input.find_first_not_of(L" \t\r\n");
    if (first == std::wstring_view::npos) {
        return Setting{field.default_delay, true};
    }
    input = input.substr(first, input.find_last_not_of(L" \t\r\n") - first + 1);
    constexpr auto maximum = std::numeric_limits<std::uint32_t>::max();
    std::uint64_t value = 0;
    for (const auto character : input) {
        if (character < L'0' || character > L'9') {
            return std::nullopt;
        }
        value = value * 10 + static_cast<unsigned>(character - L'0');
        if (value > maximum) {
            return std::nullopt;
        }
    }
    return Setting{std::chrono::milliseconds{static_cast<std::chrono::milliseconds::rep>(value)}, false};
}

bool wait(std::chrono::milliseconds delay, std::stop_token stop) {
    if (delay.count() == 0 || stop.stop_requested()) {
        return !stop.stop_requested();
    }
    std::mutex mutex;
    std::unique_lock lock(mutex);
    std::condition_variable_any changed;
    changed.wait_for(lock, stop, delay, [] { return false; });
    return !stop.stop_requested();
}

} // namespace diagnostic_timing
