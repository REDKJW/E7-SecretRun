#pragma once

#include <array>
#include <chrono>
#include <optional>
#include <stop_token>
#include <string_view>

namespace diagnostic_timing {

enum class Stage {
    after_scroll, before_purchase_confirm, after_purchase_confirm,
    overseer_recapture, before_reroll_confirm, after_reroll_confirm
};

struct Field {
    Stage stage;
    std::wstring_view label;
    std::chrono::milliseconds default_delay;
};

inline constexpr std::array fields{
    Field{Stage::after_scroll, L"스크롤 후", std::chrono::milliseconds{120}},
    Field{Stage::before_purchase_confirm, L"구매 확인창 → 클릭", std::chrono::milliseconds{350}},
    Field{Stage::after_purchase_confirm, L"구매 확인 후", std::chrono::milliseconds{400}},
    Field{Stage::overseer_recapture, L"오버시어 재캡처", std::chrono::milliseconds{150}},
    Field{Stage::before_reroll_confirm, L"리롤 확인창 → 클릭", std::chrono::milliseconds{750}},
    Field{Stage::after_reroll_confirm, L"리롤 확인 후", std::chrono::milliseconds{500}}
};

struct Setting {
    std::chrono::milliseconds delay;
    bool use_default;
    bool operator==(const Setting&) const = default;
};

using Profile = std::array<Setting, fields.size()>;

Profile defaults();
std::optional<Setting> parse(const Field& field, std::wstring_view input);
bool wait(std::chrono::milliseconds delay, std::stop_token stop);

template<class Observe, class Pause>
auto observe_after_wait(Observe observe, Pause pause) -> decltype(observe()) {
    if (!observe() || !pause()) {
        return {};
    }
    return observe();
}

} // namespace diagnostic_timing
