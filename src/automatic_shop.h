#pragma once

#include "shop_layout.h"

#include <functional>
#include <stop_token>

namespace automatic_shop {

enum class Stage { scanning, buying, checking, opening_refresh, confirming_refresh, checking_new_list };

inline constexpr std::array stages{Stage::scanning, Stage::buying, Stage::checking, Stage::opening_refresh,
                                  Stage::confirming_refresh, Stage::checking_new_list};

using Selection = std::array<bool, stages.size()>;
inline constexpr Selection all_stages{true, true, true, true, true, true};
inline constexpr Selection runner_stages{true, true, false, true, true, true};

constexpr bool selected(const Selection& selection, Stage stage) {
    return selection[static_cast<std::size_t>(stage)];
}

struct PurchaseCounts {
    std::size_t covenant = 0;
    std::size_t mystic = 0;
    bool operator==(const PurchaseCounts&) const = default;
};

inline constexpr std::size_t covenant_per_purchase = 5;
inline constexpr std::size_t mystic_per_purchase = 50;

struct Step {
    bool success;
    std::wstring message;
    std::optional<std::size_t> conflicting_purchase = std::nullopt;
};

struct Scan {
    std::optional<std::vector<shop_layout::PurchaseTarget>> plan;
    std::wstring message;
};

struct Actions {
    std::function<Scan()> scan;
    std::function<Step(const shop_layout::PurchaseTarget&)> buy;
    std::function<Step(const std::vector<shop_layout::PurchaseTarget>&)> verify;
    std::function<Step()> open_refresh;
    std::function<Step()> confirm_refresh;
    std::function<Step()> check_new_list;
    std::function<void(Stage, std::size_t, std::optional<std::size_t>)> progress;
    std::function<Scan()> use_saved_plan;
    std::function<void(PurchaseCounts)> counts_changed;
};

struct Result {
    std::size_t rounds = 0;
    std::size_t refreshes = 0;
    std::size_t purchases = 0;
    PurchaseCounts items;
    std::wstring reason;
};

Result run(const Actions& actions, std::stop_token stop, std::size_t round_limit = 0,
           const Selection& selection = all_stages);

} // namespace automatic_shop
