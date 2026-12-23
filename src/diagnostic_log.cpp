#include "diagnostic_log.h"

#include <windows.h>
#include <winrt/base.h>

#include <fstream>
#include <iomanip>
#include <sstream>

namespace {

std::filesystem::path executable_log_path() {
    std::wstring module(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
    if (!length || length >= module.size()) {
        return L"secret-shop.log";
    }
    module.resize(length);
    return std::filesystem::path(module).parent_path() / L"secret-shop.log";
}

} // namespace

RunLog::RunLog() : RunLog(executable_log_path()) {}

RunLog::RunLog(std::filesystem::path path) : path_(std::move(path)) {}

void RunLog::add(std::wstring_view message) {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    std::wostringstream text;
    text << std::setfill(L'0') << std::setw(4) << now.wYear << L'-' << std::setw(2) << now.wMonth << L'-'
         << std::setw(2) << now.wDay << L' ' << std::setw(2) << now.wHour << L':' << std::setw(2) << now.wMinute
         << L':' << std::setw(2) << now.wSecond << L'.' << std::setw(3) << now.wMilliseconds << L' ' << message << L"\r\n";
    auto line = text.str();
    std::lock_guard lock(mutex_);
    std::ofstream output(path_, std::ios::binary | std::ios::app);
    output << winrt::to_string(line);
    output.close();
    if (!output && !reported_error_) {
        lines_.push_back(L"로그 파일 저장 실패 · " + path_.wstring() + L"\r\n");
        reported_error_ = true;
    }
    lines_.push_back(std::move(line));
    while (lines_.size() > 100) {
        lines_.pop_front();
    }
    ++revision_;
}

std::optional<std::wstring> RunLog::read(std::size_t& displayed) const {
    std::lock_guard lock(mutex_);
    if (displayed == revision_) {
        return std::nullopt;
    }
    displayed = revision_;
    std::wstring text;
    for (const auto& line : lines_) {
        text += line;
    }
    return text;
}
