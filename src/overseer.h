#pragma once

#include "shop_layout.h"

#include <span>
#include <stop_token>

namespace overseer {

enum class State { clear, item_remaining, unverified };

struct Result {
    State state;
    std::optional<shop::Item> item;
    std::optional<std::size_t> slot;
    std::optional<recognition::Match> match;
};

bool same_list_view(const desktop::Frame& first, const desktop::Frame& second);

Result inspect(const desktop::Frame& frame, const shop_layout::Assets& assets, shop::Edge edge,
               std::span<const shop_layout::PurchaseTarget> receipts, double threshold, std::stop_token stop = {},
               const recognition::Template* mystic_reference = nullptr,
               const recognition::Template* covenant_reference = nullptr);

} // namespace overseer
