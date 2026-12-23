#pragma once

#include "shop.h"
#include "windows_backend.h"

namespace shop {

struct Action {
    // Zero selects reroll. Purchases use physical slots 1–6.
    std::size_t slot = 0;
    Item item = Item::other;
};

enum class ActionState { waiting, confirmation, succeeded, insufficient_funds, unverified };

struct ActionObservation {
    ActionState state;
    std::optional<POINT> confirm_point;
};

struct ShopView {
    std::optional<Edge> settled_edge;
    POINT wheel_point;
    Slots slots;
};

class ShopVision {
public:
    virtual ~ShopVision() = default;
    // Points are frame pixels. Return empty if the shop or action is ambiguous.
    virtual std::optional<ShopView> read_shop(const desktop::Frame& frame) = 0;
    virtual std::optional<POINT> find_button(const desktop::Frame& frame, Action action) = 0;
    // Use the before/after evidence and verify the selected item in any confirmation.
    virtual ActionObservation observe_action(const desktop::Frame& before, const desktop::Frame& current,
                                             Action action, bool confirmed) = 0;
};

class WindowShop final : public Shop {
public:
    WindowShop(HWND window, ShopVision& vision);
    Refresh refresh() override;
    std::optional<Slots> scan(Edge edge) override;
    Purchase buy(std::size_t slot, Item expected) override;

private:
    ActionState perform(Action action);

    HWND window_;
    desktop::WindowCapture capture_;
    ShopVision& vision_;
};

} // namespace shop
