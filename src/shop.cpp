#include "shop.h"

namespace shop {

Result run(Shop& shop, std::size_t max_rounds) {
    Result result{Stop::round_limit};
    while (result.refreshes < max_rounds) {
        switch (shop.refresh()) {
        case Refresh::insufficient_skystones:
            result.reason = Stop::insufficient_skystones;
            return result;
        case Refresh::unverified:
            result.reason = Stop::unverified_screen;
            return result;
        case Refresh::refreshed:
            ++result.refreshes;
            break;
        }

        const auto top = shop.scan(Edge::top);
        const auto bottom = shop.scan(Edge::bottom);
        if (!top || !bottom) {
            result.reason = Stop::unverified_screen;
            return result;
        }
        for (std::size_t i = 0; i < slot_count; ++i) {
            const auto& upper = (*top)[i];
            const auto& lower = (*bottom)[i];
            if ((!upper && !lower) || (upper && lower && upper != lower)) {
                result.reason = Stop::unverified_screen;
                return result;
            }
        }

        for (std::size_t i = 0; i < slot_count; ++i) {
            const auto& upper = (*top)[i];
            const auto expected = upper ? *upper : *(*bottom)[i];
            if (expected == Item::other) {
                continue;
            }
            const auto current = shop.scan(upper ? Edge::top : Edge::bottom);
            if (!current || (*current)[i] != expected) {
                result.reason = Stop::unverified_screen;
                return result;
            }
            switch (shop.buy(i + 1, expected)) {
            case Purchase::insufficient_gold:
                result.reason = Stop::insufficient_gold;
                return result;
            case Purchase::unverified:
                result.reason = Stop::unverified_screen;
                return result;
            case Purchase::purchased:
                ++result.purchases;
                break;
            }
        }
    }
    return result;
}

} // namespace shop
