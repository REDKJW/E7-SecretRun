#include "overseer.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace overseer {
namespace {

struct Probe {
    std::size_t offset;
    std::array<std::uint8_t, 3> bgr;
};

int error(const std::uint8_t* origin, const std::vector<Probe>& probes, int maximum) {
    int sum = 0;
    for (const auto& probe : probes) {
        const auto* pixel = origin + probe.offset;
        sum += std::abs(pixel[0] - probe.bgr[0]) + std::abs(pixel[1] - probe.bgr[1]) +
               std::abs(pixel[2] - probe.bgr[2]);
        if (sum > maximum) {
            break;
        }
    }
    return sum;
}

int limit(std::size_t size, double threshold) {
    return static_cast<int>((1.0 - threshold) * (size * 765.0));
}

bool matches_shape(const std::uint8_t* origin, const std::vector<Probe>& probes) {
    // Center each color channel so a similarly dark or bright patch cannot win on color alone.
    std::array<double, 3> target_sum{}, sample_sum{};
    double target_square = 0, sample_square = 0, cross = 0;
    for (const auto& probe : probes) {
        const auto* pixel = origin + probe.offset;
        for (std::size_t channel = 0; channel < 3; ++channel) {
            const double target = pixel[channel];
            const double sample = probe.bgr[channel];
            target_sum[channel] += target;
            sample_sum[channel] += sample;
            target_square += target * target;
            sample_square += sample * sample;
            cross += target * sample;
        }
    }
    const auto count = static_cast<double>(probes.size());
    for (std::size_t channel = 0; channel < 3; ++channel) {
        target_square -= target_sum[channel] * target_sum[channel] / count;
        sample_square -= sample_sum[channel] * sample_sum[channel] / count;
        cross -= target_sum[channel] * sample_sum[channel] / count;
    }
    return target_square > 0 && sample_square > 0 && cross >= 0.70 * std::sqrt(target_square * sample_square);
}

RECT list_region(RECT client, int right_percent = 86) {
    const auto width = client.right - client.left;
    const auto height = client.bottom - client.top;
    return {client.left + width * 30 / 100, client.top + height * 9 / 100,
            client.left + width * right_percent / 100, client.bottom};
}

std::optional<std::size_t> associate(const shop_layout::Rows& rows, RECT bounds, int tolerance) {
    std::optional<std::size_t> nearest;
    const auto y = (bounds.top + bounds.bottom) / 2;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i]) {
            const auto icon = rows[i]->item_image;
            const auto difference = std::abs((icon.top + icon.bottom) / 2 - y);
            if (difference <= tolerance) {
                nearest = i;
                tolerance = difference - 1;
            }
        }
    }
    return nearest;
}

bool observed_active(const desktop::Frame& frame, const shop_layout::Row& row, RECT match) {
    if (row.buy_button) {
        return true;
    }
    const auto client = frame.client_area;
    const auto w = client.right - client.left;
    const auto h = client.bottom - client.top;
    const auto y = (match.top + match.bottom) / 2;
    const RECT neighborhood{client.left + w * 82 / 100, std::max(client.top, y - h / 100),
                            client.left + w * 98 / 100, std::min(client.bottom, y + h * 9 / 100)};
    return shop_layout::active_buy_button(frame, neighborhood);
}

template<class CanIgnore>
std::optional<recognition::Match> scan(const desktop::Frame& frame, const recognition::Template& reference,
                                       RECT area, double threshold, std::stop_token stop, CanIgnore ignore) {
    if (reference.dense.empty() || reference.size.cx <= 0 || reference.size.cy <= 0) {
        return std::nullopt;
    }
    constexpr std::array scales{1.00, 0.95, 1.05, 0.90, 1.10, 0.85, 1.15, 0.80, 1.20, 0.75, 1.25, 0.70, 1.30, 0.65, 1.35};
    const auto base_size = (frame.client_area.right - frame.client_area.left) * (57.0 / 890.0);
    const auto scale_to_fit = base_size / std::max(reference.size.cx, reference.size.cy);
    const auto* pixels = frame.bgra.data();
    const auto origin = [&](int x, int y) { return pixels + (static_cast<std::size_t>(y) * frame.width + x) * 4; };
    const auto refine_floor = threshold - 0.045;

    for (double scale : scales) {
        const auto w = static_cast<int>(std::lround(reference.size.cx * scale * scale_to_fit));
        const auto h = static_cast<int>(std::lround(reference.size.cy * scale * scale_to_fit));
        if (w < 6 || h < 6 || w > area.right - area.left || h > area.bottom - area.top) {
            continue;
        }
        std::vector<Probe> dense;
        std::vector<Probe> coarse;
        dense.reserve(reference.dense.size());
        const auto stride = std::max<std::size_t>(1, reference.dense.size() / 28);
        for (std::size_t i = 0; i < reference.dense.size(); ++i) {
            const auto& sample = reference.dense[i];
            const auto x = (2 * sample.offset.x + 1) * w / (2 * reference.size.cx);
            const auto y = (2 * sample.offset.y + 1) * h / (2 * reference.size.cy);
            const Probe probe{(static_cast<std::size_t>(y) * frame.width + x) * 4, sample.bgr};
            dense.push_back(probe);
            if (i % stride == stride / 2) {
                coarse.push_back(probe);
            }
        }
        const auto max_coarse = limit(coarse.size(), threshold - 0.11);
        const auto max_refine = limit(dense.size(), refine_floor);
        const auto max_match = limit(dense.size(), threshold);
        for (int y = area.top; y <= area.bottom - h && !stop.stop_requested(); y += 3) {
            for (int x = area.left; x <= area.right - w; x += 3) {
                const auto* at = origin(x, y);
                if (error(at, coarse, max_coarse) > max_coarse || error(at, dense, max_refine) > max_refine) {
                    continue;
                }
                auto best_score = max_match + 1;
                RECT best{};
                const auto last_y = area.bottom - h - y <= 2 ? area.bottom - h : y + 1;
                const auto last_x = area.right - w - x <= 2 ? area.right - w : x + 1;
                for (int yy = std::max<int>(area.top, y - 1); yy <= last_y; ++yy) {
                    for (int xx = std::max<int>(area.left, x - 1); xx <= last_x; ++xx) {
                        const auto value = error(origin(xx, yy), dense, best_score - 1);
                        if (value < best_score) {
                            best_score = value;
                            best = {xx, yy, xx + w, yy + h};
                        }
                    }
                }
                if (best_score <= max_match && matches_shape(origin(best.left, best.top), dense) && !ignore(best)) {
                    return recognition::Match{best, 1.0 - best_score / (dense.size() * 765.0)};
                }
            }
        }
        if (stop.stop_requested()) {
            return std::nullopt;
        }
    }
    return std::nullopt;
}

} // namespace

bool same_list_view(const desktop::Frame& first, const desktop::Frame& second) {
    if (first.width != second.width || first.height != second.height ||
        !EqualRect(&first.client_area, &second.client_area)) {
        return false;
    }
    const auto equal_pixels = [&](RECT area) {
        const auto stride = static_cast<std::size_t>(first.width) * 4;
        const auto bytes = static_cast<std::size_t>(area.right - area.left) * 4;
        for (long y = area.top; y < area.bottom; ++y) {
            const auto start = y * stride + static_cast<std::size_t>(area.left) * 4;
            if (std::memcmp(first.bgra.data() + start, second.bgra.data() + start, bytes) != 0) {
                return false;
            }
        }
        return true;
    };
    const auto client = first.client_area;
    const auto w = client.right - client.left;
    const auto h = client.bottom - client.top;
    const RECT title{client.left + w * 2 / 100, client.top, client.left + w * 17 / 100,
                     client.top + h * 10 / 100};
    return equal_pixels(title) && equal_pixels(list_region(client, 98));
}

Result inspect(const desktop::Frame& frame, const shop_layout::Assets& assets, shop::Edge edge,
               std::span<const shop_layout::PurchaseTarget> receipts, double threshold, std::stop_token stop,
               const recognition::Template* mystic_reference, const recognition::Template* covenant_reference) {
    const auto rows = shop_layout::locate_rows(frame, assets, edge);
    if (stop.stop_requested() || shop_layout::locate_purchase(frame, assets) ||
        shop_layout::locate_reroll_confirmation(frame, assets)) {
        return {State::unverified};
    }
    for (std::size_t slot = 0; slot < rows.size(); ++slot) {
        if (shop_layout::purchase_edge(slot) == edge && !rows[slot]) {
            return {State::unverified};
        }
    }
    const auto area = list_region(frame.client_area);
    const auto tolerance = MulDiv(28, frame.client_area.bottom - frame.client_area.top, 501);
    constexpr std::array items{shop::Item::mystic_bookmark, shop::Item::covenant_bookmark};
    const std::array custom{mystic_reference, covenant_reference};
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto item = items[i];
        const auto ignore = [&](RECT bounds) {
            const auto slot = associate(rows, bounds, tolerance);
            return slot && !observed_active(frame, *rows[*slot], bounds) &&
                std::any_of(receipts.begin(), receipts.end(), [&](const auto& receipt) {
                    return receipt.index == *slot && receipt.item == item;
                });
        };
        const std::array refs{&assets.items[i][0], &assets.items[i][1], custom[i]};
        for (const auto* reference : refs) {
            if (reference) {
                if (const auto hit = scan(frame, *reference, area, threshold, stop, ignore)) {
                    const auto slot = associate(rows, hit->bounds, tolerance);
                    const auto state = slot && observed_active(frame, *rows[*slot], hit->bounds)
                        ? State::item_remaining : State::unverified;
                    return {state, item, slot, hit};
                }
            }
            if (stop.stop_requested()) {
                return {State::unverified};
            }
        }
    }
    return {State::clear};
}

} // namespace overseer
