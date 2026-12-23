#pragma once

#include <deque>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

class RunLog {
public:
    RunLog();
    explicit RunLog(std::filesystem::path path);

    void add(std::wstring_view message);
    std::optional<std::wstring> read(std::size_t& displayed) const;

private:
    std::filesystem::path path_;
    mutable std::mutex mutex_;
    std::deque<std::wstring> lines_;
    std::size_t revision_ = 0;
    bool reported_error_ = false;
};
