#include "automatic_shop.h"

#include <algorithm>
#include <utility>

namespace automatic_shop {

Result run(const Actions& actions, std::stop_token stop, std::size_t round_limit, const Selection& selection) {
    Result result;
    if (std::none_of(selection.begin(), selection.end(), [](bool enabled) { return enabled; })) {
        result.reason = L"자동 진행 단계를 하나 이상 선택하세요.";
        return result;
    }

    const auto count = [&](shop::Item item, bool add) {
        if (item == shop::Item::other) {
            return;
        }
        // Standard Secret Shop quantities per confirmed purchase.
        auto& amount = item == shop::Item::covenant_bookmark ? result.items.covenant : result.items.mystic;
        const auto lot = item == shop::Item::covenant_bookmark ? covenant_per_purchase : mystic_per_purchase;
        if (add) {
            amount += lot;
            ++result.purchases;
        } else {
            amount -= lot;
            --result.purchases;
        }
        if (actions.counts_changed) {
            actions.counts_changed(result.items);
        }
    };

    while (!stop.stop_requested()) {
        const auto round = result.rounds + 1;
        Scan scan{std::vector<shop_layout::PurchaseTarget>{}, {}};
        if (selected(selection, Stage::scanning)) {
            actions.progress(Stage::scanning, round, std::nullopt);
            scan = actions.scan();
        } else if (selected(selection, Stage::buying)) {
            scan = actions.use_saved_plan ? actions.use_saved_plan()
                                          : Scan{std::nullopt, L"구매하려면 상·하단을 먼저 저장하거나 상품 인식을 선택하세요."};
        }
        if (!scan.plan) {
            result.reason = scan.message;
            break;
        }

        std::vector<shop_layout::PurchaseTarget> receipts;
        if (selected(selection, Stage::buying)) {
            for (const auto& item : *scan.plan) {
                if (stop.stop_requested()) {
                    break;
                }
                actions.progress(Stage::buying, round, item.index);
                const auto bought = actions.buy(item);
                if (!bought.success) {
                    result.reason = bought.message;
                    break;
                }
                receipts.push_back(item);
                count(item.item, true);
            }
            if (receipts.size() != scan.plan->size()) {
                break;
            }
        }
        if (stop.stop_requested()) {
            break;
        }
        if (selected(selection, Stage::checking)) {
            actions.progress(Stage::checking, round, std::nullopt);
            const auto cleared = actions.verify(receipts);
            if (!cleared.success) {
                if (cleared.conflicting_purchase) {
                    const auto receipt = std::find_if(receipts.begin(), receipts.end(), [&](const auto& item) {
                        return item.index == *cleared.conflicting_purchase;
                    });
                    if (receipt != receipts.end()) {
                        count(receipt->item, false);
                    }
                }
                result.reason = cleared.message;
                break;
            }
        }
        const std::array refresh_stages{
            std::pair{Stage::opening_refresh, &actions.open_refresh},
            std::pair{Stage::confirming_refresh, &actions.confirm_refresh},
            std::pair{Stage::checking_new_list, &actions.check_new_list}
        };
        bool failed = false;
        for (const auto& [stage, action] : refresh_stages) {
            if (stop.stop_requested() || !selected(selection, stage)) {
                continue;
            }
            actions.progress(stage, round, std::nullopt);
            const auto step = (*action)();
            if (!step.success) {
                result.reason = step.message;
                failed = true;
                break;
            }
        }
        if (failed || stop.stop_requested()) {
            break;
        }
        if (selected(selection, Stage::confirming_refresh) && selected(selection, Stage::checking_new_list)) {
            ++result.refreshes;
        }
        ++result.rounds;
        if (round_limit && result.rounds == round_limit) {
            result.reason = L"설정한 반복 횟수를 완료했습니다.";
            return result;
        }
    }
    if (stop.stop_requested()) {
        result.reason = L"사용자가 정지했습니다.";
    }
    return result;
}

} // namespace automatic_shop
