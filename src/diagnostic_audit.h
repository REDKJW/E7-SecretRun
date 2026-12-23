#pragma once

#include "shop_session.h"

#include <span>

namespace shop_session {

automatic_shop::Step audit_frame(const FramePtr& frame, const shop_layout::Assets& assets, const References& refs,
                                 shop::Edge edge, std::span<const shop_layout::PurchaseTarget> receipts,
                                 double threshold, double audit_threshold, std::stop_token token,
                                 Update& preview, int view);
automatic_shop::Step audit_shop(const desktop::Window& window, const shop_layout::Assets& assets,
                                const References& refs, double threshold, double audit_threshold,
                                ScrollMode scroll, const RunTiming& timing, std::stop_token token,
                                const std::vector<shop_layout::PurchaseTarget>& receipts, FramePtr& audited_top,
                                Update& preview);

} // namespace shop_session
