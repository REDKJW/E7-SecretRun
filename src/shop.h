#pragma once

#include <array>
#include <cstddef>
#include <optional>

namespace shop {

enum class Item { other, mystic_bookmark, covenant_bookmark };
enum class Edge { top, bottom };
enum class Refresh { refreshed, insufficient_skystones, unverified };
enum class Purchase { purchased, insufficient_gold, unverified };
enum class Stop { round_limit, insufficient_skystones, insufficient_gold, unverified_screen };

inline constexpr std::size_t slot_count = 6;
// Physical slots 1–6, in order. nullopt means off-screen or unreadable.
using Slots = std::array<std::optional<Item>, slot_count>;

class Shop {
public:
    virtual ~Shop() = default;
    // Return success only after verifying the reroll outcome on screen.
    virtual Refresh refresh() = 0;
    // Scroll to the requested edge and classify a new, settled screenshot.
    virtual std::optional<Slots> scan(Edge edge) = 0;
    // Validate the item and confirmation UI at the current edge before spending.
    // Report success only after observing the purchase outcome.
    virtual Purchase buy(std::size_t slot, Item expected) = 0;
};

struct Result {
    Stop reason;
    std::size_t refreshes = 0;
    std::size_t purchases = 0;
};

Result run(Shop& shop, std::size_t max_rounds);

} // namespace shop
