#include "diagnostic_audit.h"

#include "overseer.h"

#include <algorithm>

namespace shop_session {

automatic_shop::Step audit_frame(const FramePtr& frame, const shop_layout::Assets& assets, const References& refs,
                                 shop::Edge edge, std::span<const shop_layout::PurchaseTarget> receipts,
                                 double threshold, double audit_threshold, std::stop_token token,
                                 Update& preview, int view) {
    if (!frame) {
        return {false, L"오버시어가 상단 또는 하단 화면을 확보하지 못했습니다."};
    }
    const auto verdict = overseer::inspect(*frame, assets, edge, receipts, audit_threshold, token,
        refs[mystic] ? &*refs[mystic] : nullptr, refs[covenant] ? &*refs[covenant] : nullptr);
    if (verdict.state == overseer::State::clear) {
        return {true, {}};
    }
    if (!verdict.match || token.stop_requested()) {
        return {false, L"오버시어가 목록 전체 또는 구매 상태를 확인하지 못했습니다."};
    }
    const auto label = verdict.item == shop::Item::mystic_bookmark ? mystic : covenant;
    auto reason = L"오버시어: " + std::wstring(label_names[label]) + L" " + percent(verdict.match->similarity);
    if (verdict.slot) {
        reason += L" · " + std::to_wstring(*verdict.slot + 1) + L"번";
    }
    reason += verdict.state == overseer::State::item_remaining ? L" 구매 가능" : L" 구매 결과 미확인";
    if (verdict.slot) {
        preview.select_slot = verdict.slot;
    }
    preview.snapshots[view] = analyze(frame, assets, refs, {}, edge, threshold);
    preview.snapshots[view]->highlights.push_back({*verdict.match, label});
    preview.snapshots[view]->report = reason + L"\r\n\r\n" + preview.snapshots[view]->report;
    preview.select_frame = view;
    const auto conflict = verdict.state == overseer::State::item_remaining && verdict.slot &&
        std::any_of(receipts.begin(), receipts.end(), [&](const auto& receipt) {
            return receipt.index == *verdict.slot && receipt.item == verdict.item;
        });
    return {false, reason, conflict ? verdict.slot : std::nullopt};
}

automatic_shop::Step audit_shop(const desktop::Window& window, const shop_layout::Assets& assets,
                                const References& refs, double threshold, double audit_threshold,
                                ScrollMode scroll, const RunTiming& timing, std::stop_token token,
                                const std::vector<shop_layout::PurchaseTarget>& receipts, FramePtr& audited_top,
                                Update& preview) {
    const auto check = [&](const FramePtr& frame, shop::Edge edge) {
        return audit_frame(frame, assets, refs, edge, receipts, threshold, audit_threshold, token, preview, 0);
    };
    for (const auto edge : {shop::Edge::bottom, shop::Edge::top}) {
        const auto first = reach_shop_edge(window, assets, edge, scroll, token, timing);
        if (auto result = check(first, edge); !result.success) {
            return result;
        }
        const auto second = timing.pause(diagnostic_timing::Stage::overseer_recapture, token)
            ? capture_window(window, token) : nullptr;
        if (!second || !EqualRect(&first->client_area, &second->client_area)) {
            return {false, L"오버시어 검사 중 화면 크기나 캡처 상태가 바뀌었습니다."};
        }
        if (!overseer::same_list_view(*first, *second)) {
            if (auto result = check(second, edge); !result.success) {
                return result;
            }
        }
        if (edge == shop::Edge::top) {
            audited_top = second;
        }
    }
    return {true, {}};
}

} // namespace shop_session
