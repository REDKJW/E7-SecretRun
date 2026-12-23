#pragma once

#include "automatic_shop.h"
#include "diagnostic_log.h"
#include "diagnostic_timing.h"
#include "recognition.h"
#include "windows_backend.h"

#include <system_error>

namespace shop_session {

using FramePtr = std::shared_ptr<const desktop::Frame>;

inline constexpr int frame_count = 3;
inline constexpr int slot_count = 6;

enum Label { mystic, covenant, reroll, reroll_confirm, purchase, purchase_confirm, low_gold, low_skystones, label_count };
enum class SlotReading { other, mystic, covenant, ambiguous };
inline constexpr std::array label_names{L"신비의 메달", L"성약의 책갈피", L"리롤 버튼", L"리롤 확인 버튼", L"구매 버튼",
                                        L"구매 확인 버튼", L"골드 부족", L"하늘석 부족"};
inline constexpr std::array stage_labels{L"상·하단 인식", L"상품 구매", L"오버시어", L"즉시 갱신", L"갱신 확인", L"신규 목록 확인"};

struct Highlight {
    recognition::Match match;
    Label label;
};

using Zones = std::array<std::optional<RECT>, slot_count>;
using References = std::array<std::optional<recognition::Template>, label_count>;

struct PendingPurchase {
    int slot;
    shop::Item item;
};

struct Snapshot {
    FramePtr frame;
    std::vector<Highlight> highlights;
    std::array<std::optional<SlotReading>, slot_count> slots{};
    std::wstring report;
    shop_layout::Rows rows{};
    std::optional<shop_layout::PurchaseDialog> dialog;
    std::optional<RECT> reroll_confirmation;
    std::optional<shop::Edge> list_edge;
};

struct Update {
    std::wstring status;
    std::array<std::optional<Snapshot>, frame_count> snapshots{};
    std::optional<int> select_frame;
    std::wstring comparison;
    bool clear_calibration = false;
    std::optional<PendingPurchase> pending_purchase;
    bool clear_pending_purchase = false;
    bool clear_saved_frames = false;
    std::optional<std::size_t> select_slot;
};

struct RunTiming {
    diagnostic_timing::Profile profile;
    std::shared_ptr<RunLog> log;
    bool pause(diagnostic_timing::Stage stage, std::stop_token stop) const;
};

enum class ScrollMode { wheel, drag, automatic };

struct ItemDecision {
    SlotReading reading = SlotReading::other;
    std::optional<recognition::Match> mystic;
    std::optional<recognition::Match> covenant;
};

std::wstring describe_delay(const diagnostic_timing::Setting& setting);
std::wstring percent(double value);
std::wstring windows_error_text(const std::system_error& error);
std::optional<recognition::Match> match_label(const desktop::Frame& frame, const References& references,
                                             Label label, RECT zone);
ItemDecision identify_item(const desktop::Frame& frame, const shop_layout::Assets& assets, const References& refs,
                           RECT area, double threshold);
std::optional<shop::Item> recognized_item(SlotReading reading);
shop::Slots buyable_slots(const Snapshot& shot);
std::wstring plan_numbers(const std::vector<shop_layout::PurchaseTarget>& plan);
Snapshot analyze(FramePtr frame, const shop_layout::Assets& assets, const References& references,
                 const Zones& zones, std::optional<shop::Edge> edge, double threshold);
std::wstring combine(const Snapshot& top, const Snapshot& bottom);
bool is_game(const desktop::Window& window);
void ensure_target(const desktop::Window& target);
FramePtr capture_window(const desktop::Window& target);
FramePtr capture_window(const desktop::Window& target, std::stop_token stop);
bool wait_for_scroll(const desktop::Window& target, std::stop_token stop);
POINT center(RECT rect);
POINT client_point(const desktop::Window& target, const desktop::Frame& frame, POINT point);
POINT purchase_confirmation_point(RECT button);
bool covers_edge(const shop_layout::Rows& rows, shop::Edge edge);
FramePtr reach_shop_edge(const desktop::Window& target, const shop_layout::Assets& assets,
                         shop::Edge edge, ScrollMode scroll, std::stop_token stop, const RunTiming& timing,
                         std::optional<POINT> anchor = std::nullopt);

template<class Predicate>
FramePtr await_frame(const desktop::Window& target, std::chrono::milliseconds limit,
                     std::stop_token stop, Predicate accepts) {
    if (stop.stop_requested()) {
        return {};
    }
    ensure_target(target);
    desktop::WindowCapture capture(target.handle);
    const auto deadline = std::chrono::steady_clock::now() + limit;
    while (!stop.stop_requested() && std::chrono::steady_clock::now() < deadline) {
        auto frame = capture.capture_for(std::chrono::milliseconds{100});
        if (frame && accepts(*frame)) {
            return std::make_shared<desktop::Frame>(std::move(*frame));
        }
    }
    return {};
}

template<class Predicate>
FramePtr confirmation_after_delay(const desktop::Window& target, std::chrono::milliseconds limit,
                                  diagnostic_timing::Stage stage, const RunTiming& timing,
                                  std::stop_token stop, Predicate accepts) {
    return diagnostic_timing::observe_after_wait([&] { return await_frame(target, limit, stop, accepts); },
                                                [&] { return timing.pause(stage, stop); });
}

automatic_shop::Step buy_one(const desktop::Window& window, const shop_layout::Assets& assets,
                             const References& refs, double threshold, ScrollMode scroll, const RunTiming& timing,
                             std::stop_token token, const shop_layout::PurchaseTarget& item, Update* preview);
struct Options {
    double item_threshold;
    ScrollMode scroll;
    std::size_t round_limit;
    automatic_shop::Selection stages = automatic_shop::all_stages;
    std::optional<std::vector<shop_layout::PurchaseTarget>> saved_plan;
};

using Progress = decltype(automatic_shop::Actions::progress);
using CountsChanged = decltype(automatic_shop::Actions::counts_changed);
using Audit = std::function<automatic_shop::Step(const std::vector<shop_layout::PurchaseTarget>&, FramePtr&)>;

automatic_shop::Result run(const desktop::Window& window, const shop_layout::Assets& assets, const References& refs,
                           const RunTiming& timing, const Options& options, std::stop_token stop,
                           const Progress& progress, const CountsChanged& counts_changed,
                           Update* preview = nullptr, const Audit& audit = {});
std::wstring summary(const automatic_shop::Result& result);

} // namespace shop_session
