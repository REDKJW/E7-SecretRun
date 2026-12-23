#include "shop.h"

#include <iostream>
#include <stdexcept>
#include <vector>

namespace {

using namespace shop;
using enum Item;

class Fixture final : public Shop {
public:
    Slots top{other, mystic_bookmark, other, other, std::nullopt, std::nullopt};
    Slots bottom{std::nullopt, std::nullopt, other, other, other, covenant_bookmark};
    bool second_purchase_fails = false;
    bool first_purchase_unverified = false;
    bool first_refresh_unverified = false;
    bool change_before_buy = false;
    int refresh_calls = 0;
    std::vector<Edge> scans;
    std::vector<std::size_t> buys;

    Refresh refresh() override {
        ++refresh_calls;
        if (first_refresh_unverified) {
            return Refresh::unverified;
        }
        return refresh_calls == 1 ? Refresh::refreshed : Refresh::insufficient_skystones;
    }

    std::optional<Slots> scan(Edge edge) override {
        scans.push_back(edge);
        if (change_before_buy && scans.size() == 3) {
            top[1] = other;
        }
        return edge == Edge::top ? top : bottom;
    }

    Purchase buy(std::size_t slot, Item item) override {
        if ((slot == 2 && (scans.back() != Edge::top || item != mystic_bookmark)) ||
            (slot == 6 && (scans.back() != Edge::bottom || item != covenant_bookmark)) ||
            (slot != 2 && slot != 6)) {
            throw std::runtime_error("Unexpected purchase target");
        }
        buys.push_back(slot);
        if (first_purchase_unverified) {
            return Purchase::unverified;
        }
        return second_purchase_fails && slot == 6 ? Purchase::insufficient_gold : Purchase::purchased;
    }
};

void check(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void verify_flow() {
    Fixture normal;
    normal.bottom[1] = mystic_bookmark;
    const auto skystones = run(normal, 4);
    check(skystones.reason == Stop::insufficient_skystones && skystones.refreshes == 1 &&
              skystones.purchases == 2 && normal.refresh_calls == 2 &&
              normal.buys == std::vector<std::size_t>{2, 6} &&
              normal.scans == std::vector<Edge>{Edge::top, Edge::bottom, Edge::top, Edge::bottom},
          "Expected ordered top/bottom scans, both unique purchases, and a stop on insufficient skystones");

    Fixture gold;
    gold.second_purchase_fails = true;
    const auto exhausted = run(gold, 4);
    check(exhausted.reason == Stop::insufficient_gold && exhausted.purchases == 1 && gold.refresh_calls == 1,
          "A gold shortage must stop before the next refresh");

    Fixture incomplete;
    incomplete.bottom[5] = std::nullopt;
    check(run(incomplete, 4).reason == Stop::unverified_screen && incomplete.buys.empty(),
          "Incomplete slot coverage must stop before purchases");

    Fixture disagreeing;
    disagreeing.bottom[2] = covenant_bookmark;
    check(run(disagreeing, 4).reason == Stop::unverified_screen && disagreeing.buys.empty(),
          "Conflicting observations must stop before purchases");

    Fixture changed;
    changed.change_before_buy = true;
    check(run(changed, 4).reason == Stop::unverified_screen && changed.buys.empty(),
          "A changed slot must stop before purchase");

    Fixture uncertain_refresh;
    uncertain_refresh.first_refresh_unverified = true;
    check(run(uncertain_refresh, 4).reason == Stop::unverified_screen && uncertain_refresh.scans.empty(),
          "An uncertain refresh must stop before scanning");

    Fixture uncertain_purchase;
    uncertain_purchase.first_purchase_unverified = true;
    check(run(uncertain_purchase, 4).reason == Stop::unverified_screen &&
              uncertain_purchase.buys == std::vector<std::size_t>{2} && uncertain_purchase.refresh_calls == 1,
          "An uncertain purchase must stop without retrying or refreshing");

    Fixture limited;
    check(run(limited, 1).reason == Stop::round_limit && limited.refresh_calls == 1,
          "The round limit must prevent another refresh");
}

} // namespace

int main() {
    try {
        verify_flow();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "Shop flow checks passed.\n";
}
