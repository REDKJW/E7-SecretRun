#include "shop_layout.h"

#include <wincodec.h>
#include <winrt/base.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace shop_layout {
namespace {

constexpr int client_width = 890;
constexpr int client_height = 501;
constexpr int row_pitch = 101;
constexpr int top_first_center = 114;
constexpr int bottom_first_center = 467 - row_pitch * (static_cast<int>(shop::slot_count) - 1);

recognition::Template read_template(int resource) {
    const auto module = GetModuleHandleW(nullptr);
    const auto resource_data = FindResourceW(module, MAKEINTRESOURCEW(resource), RT_RCDATA);
    if (!resource_data) {
        throw std::runtime_error("Could not load an embedded shop image.");
    }
    const auto binary = LoadResource(module, resource_data);
    auto* memory = static_cast<BYTE*>(LockResource(binary));
    if (!memory) {
        throw std::runtime_error("Could not read an embedded shop image.");
    }
    auto factory = winrt::create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
    winrt::com_ptr<IWICStream> stream;
    winrt::check_hresult(factory->CreateStream(stream.put()));
    winrt::check_hresult(stream->InitializeFromMemory(memory, SizeofResource(module, resource_data)));
    winrt::com_ptr<IWICBitmapDecoder> decoder;
    winrt::check_hresult(factory->CreateDecoderFromStream(stream.get(), nullptr, WICDecodeMetadataCacheOnLoad,
                                                           decoder.put()));
    winrt::com_ptr<IWICBitmapFrameDecode> source;
    winrt::check_hresult(decoder->GetFrame(0, source.put()));
    winrt::com_ptr<IWICFormatConverter> converter;
    winrt::check_hresult(factory->CreateFormatConverter(converter.put()));
    winrt::check_hresult(converter->Initialize(source.get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                                                nullptr, 0, WICBitmapPaletteTypeCustom));
    UINT width = 0, height = 0;
    winrt::check_hresult(converter->GetSize(&width, &height));
    const RECT area{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    desktop::Frame frame{static_cast<int>(width), static_cast<int>(height), area,
                         std::vector<std::uint8_t>(static_cast<std::size_t>(width) * height * 4)};
    winrt::check_hresult(converter->CopyPixels(nullptr, width * 4, static_cast<UINT>(frame.bgra.size()), frame.bgra.data()));
    return recognition::make_template(frame, area);
}

RECT client_rect(RECT client, RECT area) {
    const auto w = client.right - client.left;
    const auto h = client.bottom - client.top;
    return {client.left + MulDiv(area.left, w, client_width), client.top + MulDiv(area.top, h, client_height),
            client.left + MulDiv(area.right, w, client_width), client.top + MulDiv(area.bottom, h, client_height)};
}

bool is_green(const desktop::Frame& frame, long x, long y) {
    const auto* pixel = frame.bgra.data() + (static_cast<std::size_t>(y) * frame.width + x) * 4;
    return pixel[1] >= 38 && pixel[1] - pixel[2] >= 15 && pixel[1] - pixel[0] >= 15;
}

bool is_blue(const desktop::Frame& frame, long x, long y) {
    const auto* pixel = frame.bgra.data() + (static_cast<std::size_t>(y) * frame.width + x) * 4;
    return pixel[1] >= 65 && pixel[0] - pixel[1] >= 27 && pixel[1] - pixel[2] >= 20;
}

bool is_white(const desktop::Frame& frame, long x, long y) {
    const auto* pixel = frame.bgra.data() + (static_cast<std::size_t>(y) * frame.width + x) * 4;
    const auto [low, high] = std::minmax({pixel[0], pixel[1], pixel[2]});
    return low >= 165 && high - low <= 30;
}

bool well_inside(RECT outer, RECT inner) {
    return inner.left >= outer.left && inner.right <= outer.right && inner.top >= outer.top && inner.bottom <= outer.bottom;
}

bool contains_color(const desktop::Frame& frame, RECT area, bool (*matches)(const desktop::Frame&, long, long)) {
    if (!well_inside(frame.client_area, area) || IsRectEmpty(&area)) {
        return false;
    }
    int hits = 0;
    for (int y = 1; y <= 6; ++y) {
        for (int x = 1; x <= 6; ++x) {
            if (matches(frame, area.left + (area.right - area.left) * x / 7,
                        area.top + (area.bottom - area.top) * y / 7) && ++hits == 3) {
                return true;
            }
        }
    }
    return false;
}

std::vector<RECT> button_bands(const desktop::Frame& frame) {
    const auto bounds = client_rect(frame.client_area, {738, 48, 866, 501});
    const auto left = client_rect(frame.client_area, {750, 0, 751, 1}).left;
    const auto middle = client_rect(frame.client_area, {806, 0, 807, 1}).left;
    const auto right = client_rect(frame.client_area, {852, 0, 853, 1}).left;
    const auto height = frame.client_area.bottom - frame.client_area.top;
    const auto min_height = MulDiv(24, height, client_height);
    const auto max_height = MulDiv(44, height, client_height);
    std::vector<RECT> bands;
    auto start = bounds.top;
    for (auto y = bounds.top; y <= bounds.bottom; ++y) {
        if (y < bounds.bottom && static_cast<int>(is_green(frame, left, y)) + is_green(frame, middle, y) +
                                     is_green(frame, right, y) >= 2) {
            continue;
        }
        if (y - start >= min_height && y - start <= max_height) {
            bands.push_back({bounds.left, start, bounds.right, y});
        }
        start = y + 1;
    }
    return bands;
}

} // namespace

Assets load_assets() {
    return {{{{read_template(101), read_template(102)}, {read_template(103), read_template(104)}}},
            read_template(105), read_template(106), read_template(107), read_template(108)};
}

std::vector<PurchaseTarget> purchase_plan(const shop::Slots& top, const shop::Slots& bottom) {
    std::vector<PurchaseTarget> result;
    for (std::size_t index = 0; index < shop::slot_count; ++index) {
        const auto edge = purchase_edge(index);
        const auto item = (edge == shop::Edge::top ? top : bottom)[index];
        if (item && *item != shop::Item::other) {
            result.push_back({index, *item, edge});
        }
    }
    return result;
}

std::optional<std::size_t> choose_slot(const shop::Slots& slots, std::size_t selected, bool allow_fallback) {
    const auto available = [](const auto& item) { return item && *item != shop::Item::other; };
    if (selected < slots.size() && available(slots[selected])) {
        return selected;
    }
    if (!allow_fallback || std::count_if(slots.begin(), slots.end(), available) != 1) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(std::find_if(slots.begin(), slots.end(), available) - slots.begin());
}

bool is_shop(const desktop::Frame& frame, const Assets& assets) {
    const auto client = frame.client_area;
    const auto w = client.right - client.left;
    const auto h = client.bottom - client.top;
    return h > 0 && w >= 1.65 * h && w <= 1.90 * h &&
        contains_color(frame, client_rect(client, {44, 7, 116, 36}), is_white) &&
        recognition::find_scaled(frame, assets.shop_title, client_rect(client, {26, 0, 143, 48}),
                                  static_cast<double>(w) / client_width, 0.88).has_value();
}

Rows locate_rows(const desktop::Frame& frame, const Assets& assets, std::optional<shop::Edge> edge) {
    Rows rows{};
    const auto client = frame.client_area;
    const auto h = client.bottom - client.top;
    if (!is_shop(frame, assets)) {
        return rows;
    }
    const auto bands = button_bands(frame);
    if (bands.empty()) {
        return rows;
    }
    const auto relative_y = [&](RECT band) {
        return MulDiv((band.top + band.bottom) / 2 - client.top, client_height, h);
    };
    const auto align = [&](int first) -> std::optional<int> {
        const auto minimum_hits = bands.size() > 1 ? 2 : 1;
        int hits = 0;
        int offsets = 0;
        for (const auto& band : bands) {
            const auto y = relative_y(band);
            const auto index = (y - first + row_pitch / 2) / row_pitch;
            const auto offset = y - (first + index * row_pitch);
            if (index >= 0 && index < static_cast<int>(rows.size()) && std::abs(offset) <= 8) {
                ++hits;
                offsets += offset;
            }
        }
        return hits >= minimum_hits ? std::optional<int>(first + offsets / hits) : std::nullopt;
    };
    const auto upper = align(top_first_center);
    const auto lower = align(bottom_first_center);
    const auto first = edge == shop::Edge::top ? upper : (edge == shop::Edge::bottom ? lower : (upper ? upper : lower));
    if (!first || (upper && lower)) {
        return rows;
    }

    const auto list = client_rect(client, {0, 47, 890, 501});
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto center = *first + static_cast<int>(i) * row_pitch;
        const auto item = client_rect(client, {379, center - 58, 458, center + 23});
        if (!well_inside(list, item)) {
            continue;
        }
        const auto button = std::find_if(bands.begin(), bands.end(), [&](RECT band) {
            return std::abs(relative_y(band) - center) <= 8;
        });
        rows[i] = Row{item, button == bands.end() ? std::nullopt : std::optional<RECT>(*button)};
    }
    return rows;
}

namespace {

constexpr int minimum_sample_differences = 12;

int count_different_samples(const desktop::Frame& before, RECT original, const desktop::Frame& after, RECT current) {
    const auto pixel = [](const desktop::Frame& frame, RECT region, int x, int y) {
        const auto px = region.left + (region.right - region.left) * x / 8;
        const auto py = region.top + (region.bottom - region.top) * y / 8;
        return frame.bgra.data() + (static_cast<std::size_t>(py) * frame.width + px) * 4;
    };
    int different = 0;
    for (int y = 1; y < 8; ++y) {
        for (int x = 1; x < 8; ++x) {
            const auto* first = pixel(before, original, x, y);
            const auto* second = pixel(after, current, x, y);
            different += std::abs(first[0] - second[0]) + std::abs(first[1] - second[1]) +
                         std::abs(first[2] - second[2]) > 75;
        }
    }
    return different;
}

std::optional<int> changed_rows(const desktop::Frame& before, const desktop::Frame& after,
                                const Rows& original, const Rows& current, std::optional<shop::Edge> edge) {
    int changes = 0;
    int compared = 0;
    for (std::size_t i = 0; i < original.size(); ++i) {
        if (!original[i] || !current[i]) {
            if (edge && purchase_edge(i) == *edge) {
                return std::nullopt;
            }
            continue;
        }
        ++compared;
        changes += count_different_samples(before, original[i]->item_image, after, current[i]->item_image)
            >= minimum_sample_differences;
    }
    return compared >= 2 ? std::optional(changes) : std::nullopt;
}

} // namespace

std::optional<int> changed_visible_items(const desktop::Frame& before, const desktop::Frame& after,
                                         const Assets& assets, std::optional<shop::Edge> edge) {
    if (!EqualRect(&before.client_area, &after.client_area)) {
        return std::nullopt;
    }
    return changed_rows(before, after, locate_rows(before, assets, edge), locate_rows(after, assets, edge), edge);
}

bool ScrollOverlap::matches() const {
    return std::ranges::max(different_samples) < minimum_sample_differences;
}

std::optional<ScrollOverlap> compare_scroll_overlap(const desktop::Frame& top, const desktop::Frame& bottom,
                                                    const Assets& assets) {
    if (!EqualRect(&top.client_area, &bottom.client_area)) {
        return std::nullopt;
    }
    constexpr std::array shared_slots{2, 3};
    const auto upper = locate_rows(top, assets, shop::Edge::top);
    const auto lower = locate_rows(bottom, assets, shop::Edge::bottom);
    if (std::ranges::any_of(shared_slots, [&](auto slot) { return !upper[slot] || !lower[slot]; })) {
        return std::nullopt;
    }
    const auto compare = [&](int dx, int dy) {
        ScrollOverlap scores{};
        for (std::size_t i = 0; i < shared_slots.size(); ++i) {
            const auto slot = shared_slots[i];
            auto region = lower[slot]->item_image;
            OffsetRect(&region, dx, dy);
            scores.different_samples[i] = well_inside(bottom.client_area, region)
                ? count_different_samples(top, upper[slot]->item_image, bottom, region) : 49;
        }
        return scores;
    };
    auto best = compare(0, 0);
    if (best.matches()) {
        return best;
    }
    const auto client = bottom.client_area;
    const auto horizontal = std::max(1, MulDiv(4, client.right - client.left, client_width));
    const auto vertical = std::max(1, MulDiv(8, client.bottom - client.top, client_height));
    // The button bands can shift the image crops by a few pixels. Both slots must agree at one offset.
    for (int dy = -vertical; dy <= vertical; ++dy) {
        for (int dx = -horizontal; dx <= horizontal; ++dx) {
            const auto candidate = compare(dx, dy);
            if (candidate.matches()) {
                return candidate;
            }
            if (std::ranges::max(candidate.different_samples) < std::ranges::max(best.different_samples)) {
                best = candidate;
            }
        }
    }
    return best;
}

bool same_list_end(const desktop::Frame& before, const desktop::Frame& after, const Assets& assets, shop::Edge edge) {
    if (!EqualRect(&before.client_area, &after.client_area)) {
        return false;
    }
    const auto first = locate_rows(before, assets, edge);
    const auto second = locate_rows(after, assets, edge);
    const auto tolerance = std::max(1, MulDiv(2, before.client_area.bottom - before.client_area.top, client_height));
    for (std::size_t i = 0; i < first.size(); ++i) {
        if (purchase_edge(i) == edge &&
            (!first[i] || !second[i] || std::abs(first[i]->item_image.top - second[i]->item_image.top) > tolerance)) {
            return false;
        }
    }
    return changed_rows(before, after, first, second, edge) == 0;
}

std::optional<PurchaseDialog> locate_purchase(const desktop::Frame& frame, const Assets& assets) {
    const auto client = frame.client_area;
    if (!contains_color(frame, client_rect(client, {455, 361, 652, 409}), is_green)) {
        return std::nullopt;
    }
    const auto scale = static_cast<double>(client.right - client.left) / client_width;
    // At 763 × 429 the title rasterizes differently enough to fall just below 0.92.
    const auto title = recognition::find_scaled(frame, assets.purchase_title,
                                                client_rect(client, {290, 40, 596, 166}), scale, 0.91);
    if (!title) {
        return std::nullopt;
    }
    const auto bounds = title->bounds;
    const auto relative = [&](RECT offsets) -> RECT {
        const auto size = bounds.right - bounds.left;
        return {bounds.left + MulDiv(offsets.left, size, 88), bounds.top + MulDiv(offsets.top, size, 88),
                bounds.left + MulDiv(offsets.right, size, 88), bounds.top + MulDiv(offsets.bottom, size, 88)};
    };
    const auto item = relative({-64, 113, 13, 189});
    const auto button = relative({13, 237, 223, 281});
    if (!well_inside(client, item) || !well_inside(client, button)) {
        return std::nullopt;
    }
    const auto lower = button.top + (button.bottom - button.top) * 3 / 4;
    const auto width = button.right - button.left;
    if (!is_green(frame, button.left + width * 2 / 3, lower) ||
        !is_green(frame, button.left + width * 5 / 6, lower)) {
        return std::nullopt;
    }
    return PurchaseDialog{item, button};
}

std::optional<RECT> locate_reroll_button(const desktop::Frame& frame, const Assets& assets) {
    const auto client = frame.client_area;
    const auto scale = static_cast<double>(client.right - client.left) / client_width;
    if (!contains_color(frame, client_rect(client, {123, 449, 242, 480}), is_green) || !is_shop(frame, assets)) {
        return std::nullopt;
    }
    const auto label = recognition::find_scaled(frame, assets.reroll_button,
                                                client_rect(client, {126, 432, 245, 489}), scale, 0.91);
    return label ? std::optional<RECT>(label->bounds) : std::nullopt;
}

std::optional<RECT> locate_reroll_confirmation(const desktop::Frame& frame, const Assets& assets) {
    const auto client = frame.client_area;
    if (!contains_color(frame, client_rect(client, {475, 326, 565, 342}), is_blue)) {
        return std::nullopt;
    }
    const auto scale = static_cast<double>(client.right - client.left) / 889.0;
    const auto prompt = recognition::find_scaled(frame, assets.reroll_prompt,
                                                 client_rect(client, {292, 190, 601, 263}), scale, 0.92);
    if (!prompt) {
        return std::nullopt;
    }
    const auto width = prompt->bounds.right - prompt->bounds.left;
    const RECT button{prompt->bounds.left + MulDiv(117, width, 226), prompt->bounds.top + MulDiv(84, width, 226),
                      prompt->bounds.left + MulDiv(256, width, 226), prompt->bounds.top + MulDiv(127, width, 226)};
    if (well_inside(client, button) && contains_color(frame, button, is_blue)) {
        return button;
    }
    return std::nullopt;
}

bool active_buy_button(const desktop::Frame& frame, RECT region) {
    return contains_color(frame, region, is_green);
}

std::optional<recognition::Match> match_item(const desktop::Frame& frame, const Assets& assets, shop::Item item,
                                             RECT region, double threshold, const recognition::Template* custom) {
    const auto target_size = std::min(region.right - region.left, region.bottom - region.top) * 0.74;
    const auto match = [&](const recognition::Template& reference) {
        return recognition::find_scaled(frame, reference, region,
                                        target_size / std::max(reference.size.cx, reference.size.cy), threshold);
    };
    const auto index = item == shop::Item::mystic_bookmark ? 0 : 1;
    auto first = match(assets.items[index][0]);
    const auto second = match(assets.items[index][1]);
    if (second && (!first || second->similarity > first->similarity)) {
        first = second;
    }
    if (custom) {
        const auto extra = match(*custom);
        if (extra && (!first || extra->similarity > first->similarity)) {
            first = extra;
        }
    }
    return first;
}

} // namespace shop_layout
