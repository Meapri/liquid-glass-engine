#pragma once

// The arithmetic of the bridge. No GTK and no Wayland, so tests can call it directly.
#include "wire.hpp" // of qt-bridge: one encoder for one protocol

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace lumen::gtk4 {

struct Rect {
    double x{}, y{}, w{}, h{};
    [[nodiscard]] bool empty() const noexcept { return !(w > 0 && h > 0); }
    [[nodiscard]] double right() const noexcept { return x + w; }
    [[nodiscard]] double bottom() const noexcept { return y + h; }
    [[nodiscard]] Rect moved(double dx, double dy) const noexcept { return {x + dx, y + dy, w, h}; }
    bool operator==(const Rect&) const = default;
};
[[nodiscard]] inline Rect intersect(const Rect& a, const Rect& b) noexcept {
    const double x = std::max(a.x, b.x), y = std::max(a.y, b.y);
    const Rect r{x, y, std::min(a.right(), b.right()) - x, std::min(a.bottom(), b.bottom()) - y};
    return r.empty() ? Rect{} : r;
}

struct Color {
    double r{}, g{}, b{}, a{1};
    bool operator==(const Color&) const = default;
};
// Light ink belongs on dark glass. Colors are display values, and so is the result.
[[nodiscard]] inline bool isLightInk(const Color& ink) noexcept {
    return 0.2126 * ink.r + 0.7152 * ink.g + 0.0722 * ink.b > 0.5;
}
[[nodiscard]] inline wire::Style styleOf(bool lightInk) noexcept {
    return lightInk ? wire::Style::LightInk : wire::Style::DarkInk;
}

// What one commit carries.
struct Batch {
    int width{}, height{}; // of the wl_surface, with the shadow margin around the window
    std::vector<wire::CardWords> cards;
    bool operator==(const Batch&) const = default;
    // The same islands, wherever they are.
    [[nodiscard]] bool sameIslands(const Batch& o) const noexcept {
        return std::ranges::equal(cards, o.cards, {}, [](const auto& c) { return c[0]; }, [](const auto& c) { return c[0]; });
    }
    [[nodiscard]] std::vector<unsigned char> bytes() const {
        std::vector<unsigned char> out(cards.size() * wire::cardBytes);
        for (std::size_t i = 0; i < cards.size(); ++i)
            wire::store(cards[i], out.data() + i * wire::cardBytes);
        return out;
    }
};

// A corner of radius r leaves the box diagonally at r * (1 - 1/sqrt 2).
[[nodiscard]] inline double radiusFromDiagonal(double inset) noexcept { return inset / (1.0 - std::sqrt(0.5)); }

// An accent as its window sees it. Corner order: top left, top right, bottom right, bottom left.
struct Hole {
    Rect box;
    double radius{};      // of the glass, 0 for a plain strip
    bool outer[4]{};      // corners the window itself rounds off
    bool operator==(const Hole&) const = default;
};

// Everything of `bounds` outside the holes, as disjoint boxes on whole pixels.
[[nodiscard]] inline std::vector<Rect> around(const Rect& bounds, const std::vector<Hole>& holes) {
    std::vector<Rect> rest{bounds};
    for (const auto& hole : holes) {
        const double x = std::round(hole.box.x), y = std::round(hole.box.y);
        const Rect cut{x, y, std::round(hole.box.right()) - x, std::round(hole.box.bottom()) - y};
        std::vector<Rect> next;
        for (const auto& r : rest) {
            const auto c = intersect(r, cut);
            if (c.empty()) {
                next.push_back(r);
                continue;
            }
            for (const Rect piece : {Rect{r.x, r.y, r.w, c.y - r.y}, Rect{r.x, c.y, c.x - r.x, c.h},
                                     Rect{c.right(), c.y, r.right() - c.right(), c.h}, Rect{r.x, c.bottom(), r.w, r.bottom() - c.bottom()}})
                if (!piece.empty())
                    next.push_back(piece);
        }
        rest = std::move(next);
    }
    return rest;
}

// Locale independent: a German printf would write "0,5".
[[nodiscard]] inline std::string number(double v) {
    const long long milli = std::llround(v * 1000);
    const long long whole = std::llabs(milli) / 1000, rest = std::llabs(milli) % 1000;
    char text[48];
    std::snprintf(text, sizeof text, "%s%lld.%03lld", milli < 0 ? "-" : "", whole, rest);
    return text;
}
[[nodiscard]] inline std::string css(const Color& c, double alpha = 1) {
    return "rgba(" + number(std::round(c.r * 255)) + "," + number(std::round(c.g * 255)) + "," + number(std::round(c.b * 255)) + "," + number(c.a * alpha) + ")";
}

// The background of a widget, in its own color, everywhere but where the glass shows. Boxes that end at the
// right or bottom edge run far past it, so that resizing a window leaves the style sheet alone.
// `corners`: also fills what a rounded glass leaves free at corners that lie inside the window.
[[nodiscard]] inline std::string holedBackground(const std::string& selector, const Rect& bounds, const std::vector<Hole>& holes,
                                                 const Color& color, bool corners) {
    constexpr double beyond = 16384;
    std::string image, position, size;
    const auto layer = [&](const std::string& what, const Rect& r) {
        const char* const comma = image.empty() ? "" : ",";
        image += comma + what;
        position += comma + number(r.x) + "px " + number(r.y) + "px";
        size += comma + number(r.w) + "px " + number(r.h) + "px";
    };
    if (corners)
        for (const auto& h : holes) {
            const double r = h.radius;
            if (r < 0.5)
                continue;
            const struct { double x, y; const char* center; } at[4] = {{h.box.x, h.box.y, "100% 100%"}, {h.box.right() - r, h.box.y, "0% 100%"},
                {h.box.right() - r, h.box.bottom() - r, "0% 0%"}, {h.box.x, h.box.bottom() - r, "100% 0%"}};
            for (int i = 0; i < 4; ++i)
                if (!h.outer[i])
                    layer("radial-gradient(circle " + number(r) + "px at " + at[i].center + "," + css(color, 0) + " " + number(r - 0.5) + "px," + css(color) + " " + number(r) + "px)",
                          {at[i].x - bounds.x, at[i].y - bounds.y, r, r});
        }
    for (auto r : around(bounds, holes)) {
        if (r.right() >= bounds.right() - 0.5)
            r.w = beyond;
        if (r.bottom() >= bounds.bottom() - 0.5)
            r.h = beyond;
        layer("image(" + css(color) + ")", r.moved(-bounds.x, -bounds.y));
    }
    std::string out = selector + "{background-color:transparent;";
    if (image.empty())
        return out + "background-image:none;}\n";
    return out + "background-image:" + image + ";background-position:" + position + ";background-size:" + size +
        ";background-repeat:no-repeat;background-origin:border-box;background-clip:border-box;}\n";
}

} // namespace lumen::gtk4
