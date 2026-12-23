#include "diagnostic_settings.h"

#include <windows.h>

#include <charconv>
#include <fstream>
#include <stdexcept>
#include <system_error>

namespace diagnostic_settings {
namespace {

constexpr std::array<std::string_view, diagnostic_timing::fields.size()> keys{
    "after_scroll", "before_purchase_confirm", "after_purchase_confirm",
    "overseer_recapture", "before_reroll_confirm", "after_reroll_confirm"
};

bool valid_percent(int percent) {
    return percent >= min_overseer_percent && percent <= max_overseer_percent;
}

} // namespace

std::filesystem::path user_path() {
    const auto size = GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
    if (!size) {
        throw std::runtime_error("The local application data directory is unavailable.");
    }
    std::wstring directory(size, L'\0');
    const auto length = GetEnvironmentVariableW(L"LOCALAPPDATA", directory.data(), size);
    if (!length || length >= size) {
        throw std::runtime_error("Could not resolve the local application data directory.");
    }
    directory.resize(length);
    return std::filesystem::path(directory) / L"SecretShopDiagnostics" / L"settings.ini";
}

std::optional<Values> load(const std::filesystem::path& path) {
    if (!std::filesystem::exists(path)) {
        return std::nullopt;
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("Could not open the settings file.");
    }

    Values settings;
    std::string line;
    if (!std::getline(input, line) || (line != "version=1" && line != "version=1\r")) {
        throw std::runtime_error("Unsupported settings file version.");
    }
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        const auto separator = line.find('=');
        if (separator == std::string::npos) {
            continue;
        }
        const std::string_view key(line.data(), separator);
        const auto value = std::string_view(line).substr(separator + 1);
        if (key == "overseer_percent") {
            int percent = 0;
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), percent);
            if (error != std::errc{} || end != value.data() + value.size() || !valid_percent(percent)) {
                throw std::runtime_error("Invalid saved overseer percentage.");
            }
            settings.overseer_percent = percent;
        }
        for (std::size_t i = 0; i < keys.size(); ++i) {
            if (key == keys[i]) {
                const auto setting = diagnostic_timing::parse(diagnostic_timing::fields[i],
                                                              std::wstring(value.begin(), value.end()));
                if (!setting) {
                    throw std::runtime_error("Invalid saved timing value.");
                }
                settings.timing[i] = *setting;
                break;
            }
        }
    }
    if (!input.eof()) {
        throw std::runtime_error("Could not read the complete settings file.");
    }
    return settings;
}

void save(const std::filesystem::path& path, const Values& values) {
    if (!valid_percent(values.overseer_percent)) {
        throw std::invalid_argument("Invalid overseer percentage.");
    }
    if (!path.parent_path().empty()) {
        std::filesystem::create_directories(path.parent_path());
    }
    auto temporary = path;
    temporary += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    try {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        output << "version=1\r\noverseer_percent=" << values.overseer_percent << "\r\n";
        for (std::size_t i = 0; i < keys.size(); ++i) {
            output << keys[i] << '=';
            if (!values.timing[i].use_default) {
                output << values.timing[i].delay.count();
            }
            output << "\r\n";
        }
        output.close();
        if (!output) {
            throw std::runtime_error("Could not write the settings file.");
        }
        if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "MoveFileExW");
        }
    } catch (...) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        throw;
    }
}

} // namespace diagnostic_settings
