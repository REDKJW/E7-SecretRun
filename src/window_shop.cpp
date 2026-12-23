#include "window_shop.h"

#include <chrono>
#include <stdexcept>
#include <thread>

namespace shop {
namespace {

using namespace std::chrono_literals;

POINT client_point(HWND window, const desktop::Frame& frame, POINT point) {
    if (!PtInRect(&frame.client_area, point)) {
        throw std::invalid_argument("Recognized point is outside the captured client area.");
    }
    RECT current{};
    if (!GetClientRect(window, &current) || current.right != frame.client_area.right - frame.client_area.left ||
        current.bottom != frame.client_area.bottom - frame.client_area.top) {
        throw std::runtime_error("Client dimensions changed since recognition.");
    }
    return {point.x - frame.client_area.left, point.y - frame.client_area.top};
}

} // namespace

WindowShop::WindowShop(HWND window, ShopVision& vision)
    : window_(window), capture_(window), vision_(vision) {}

Refresh WindowShop::refresh() {
    switch (perform({})) {
    case ActionState::succeeded: return Refresh::refreshed;
    case ActionState::insufficient_funds: return Refresh::insufficient_skystones;
    default: return Refresh::unverified;
    }
}

std::optional<Slots> WindowShop::scan(Edge edge) {
    constexpr int max_wheel_steps = 12;
    for (int step = 0; step <= max_wheel_steps; ++step) {
        const auto frame = capture_.capture();
        const auto view = vision_.read_shop(frame);
        if (!view) {
            break;
        }
        if (view->settled_edge == edge) {
            return view->slots;
        }
        if (step < max_wheel_steps) {
            const short delta = edge == Edge::top ? WHEEL_DELTA : -WHEEL_DELTA;
            desktop::post_wheel(window_, client_point(window_, frame, view->wheel_point), delta);
            std::this_thread::sleep_for(150ms);
        }
    }
    return std::nullopt;
}

Purchase WindowShop::buy(std::size_t slot, Item expected) {
    if (slot == 0 || slot > slot_count || expected == Item::other) {
        return Purchase::unverified;
    }
    switch (perform({slot, expected})) {
    case ActionState::succeeded: return Purchase::purchased;
    case ActionState::insufficient_funds: return Purchase::insufficient_gold;
    default: return Purchase::unverified;
    }
}

ActionState WindowShop::perform(Action action) {
    const auto before = capture_.capture();
    if (action.slot != 0) {
        const auto view = vision_.read_shop(before);
        if (!view || !view->settled_edge || view->slots[action.slot - 1] != action.item) {
            return ActionState::unverified;
        }
    }
    const auto point = vision_.find_button(before, action);
    if (!point) {
        return ActionState::unverified;
    }
    desktop::post_click(window_, client_point(window_, before, *point));

    const auto deadline = std::chrono::steady_clock::now() + 4s;
    bool confirmed = false;
    while (std::chrono::steady_clock::now() < deadline) {
        const auto current = capture_.capture();
        const auto observation = vision_.observe_action(before, current, action, confirmed);
        switch (observation.state) {
        case ActionState::confirmation:
            if (!confirmed) {
                if (!observation.confirm_point) {
                    return ActionState::unverified;
                }
                desktop::post_click(window_, client_point(window_, current, *observation.confirm_point));
                confirmed = true;
            }
            break;
        case ActionState::waiting:
            break;
        default:
            return observation.state;
        }
    }
    return ActionState::unverified;
}

} // namespace shop
