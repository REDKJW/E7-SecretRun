#pragma once

#include "recognition.h"
#include "shop.h"

namespace shop_layout {

inline constexpr double default_item_similarity = 0.88;

struct Assets {
    std::array<std::array<recognition::Template, 2>, 2> items;
    recognition::Template purchase_title;
    recognition::Template shop_title;
    recognition::Template reroll_button;
    recognition::Template reroll_prompt;
};

struct Row {
    RECT item_image;
    std::optional<RECT> buy_button;
};

struct PurchaseDialog {
    RECT item_image;
    RECT confirm_button;
};

using Rows = std::array<std::optional<Row>, shop::slot_count>;

struct PurchaseTarget {
    std::size_t index;
    shop::Item item;
    shop::Edge edge;
};

constexpr shop::Edge purchase_edge(std::size_t index) {
    return index < 4 ? shop::Edge::top : shop::Edge::bottom;
}

std::vector<PurchaseTarget> purchase_plan(const shop::Slots& top, const shop::Slots& bottom);
std::optional<std::size_t> choose_slot(const shop::Slots& slots, std::size_t selected, bool allow_fallback = true);

Assets load_assets();
bool is_shop(const desktop::Frame& frame, const Assets& assets);
Rows locate_rows(const desktop::Frame& frame, const Assets& assets, std::optional<shop::Edge> edge);
std::optional<int> changed_visible_items(const desktop::Frame& before, const desktop::Frame& after,
                                         const Assets& assets, std::optional<shop::Edge> edge = {});

struct ScrollOverlap {
    std::array<int, 2> different_samples;
    bool matches() const;
};

std::optional<ScrollOverlap> compare_scroll_overlap(const desktop::Frame& top, const desktop::Frame& bottom,
                                                    const Assets& assets);
bool same_list_end(const desktop::Frame& before, const desktop::Frame& after, const Assets& assets, shop::Edge edge);
std::optional<PurchaseDialog> locate_purchase(const desktop::Frame& frame, const Assets& assets);
std::optional<RECT> locate_reroll_button(const desktop::Frame& frame, const Assets& assets);
std::optional<RECT> locate_reroll_confirmation(const desktop::Frame& frame, const Assets& assets);
bool active_buy_button(const desktop::Frame& frame, RECT region);
std::optional<recognition::Match> match_item(const desktop::Frame& frame, const Assets& assets, shop::Item item,
                                             RECT region, double threshold,
                                             const recognition::Template* custom = nullptr);

} // namespace shop_layout
