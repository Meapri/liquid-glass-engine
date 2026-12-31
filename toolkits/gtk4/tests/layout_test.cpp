// The arithmetic: wire bytes against the compositor's own struct, boxes, colors, style sheets.
#include "check.hpp"
#include "layout.hpp"

#include "DESIGN.hpp"

#include <cstring>

using namespace lumen;
using namespace lumen::gtk4;

static void wireEncoding() {
    const auto words = wire::encode({7, 14.5, 12, 640.25, 47, 15, wire::BalancedOptical, wire::Style::DarkInk});
    CHECK(words);
    Batch batch{668, 520, {*words}};
    const auto bytes = batch.bytes();
    CHECK(bytes.size() == 32 && sizeof(glass::Card) == 32);
    glass::Card card;
    std::memcpy(&card, bytes.data(), sizeof card);
    CHECK(card.id == 7);
    std::int32_t raw[8];
    std::memcpy(raw, bytes.data(), sizeof raw);
    CHECK(raw[1] == 3712 && raw[2] == 3072 && raw[3] == 163904 && raw[4] == 12032 && raw[5] == 3840 && raw[6] == 1024 && raw[7] == 2);
    CHECK(!wire::encode({1, 0, 0, 0, 47, 0}) && !wire::encode({0, 0, 0, 10, 10, 0}));
    CHECK((*wire::encode({1, 0, 0, 100, 20, 50}))[5] == 10 * 256); // never more than half the height
}

static void deduplication() {
    const auto card = [](std::uint32_t id, double w) { return *wire::encode({id, 0, 0, w, 47, 0}); };
    const Batch a{800, 600, {card(1, 800)}}, wider{900, 600, {card(1, 900)}}, more{800, 600, {card(1, 800), card(2, 200)}};
    CHECK(a == a && a != wider && a != more);
    CHECK(a.sameIslands(wider) && !a.sameIslands(more));
    CHECK((a != Batch{801, 600, a.cards})); // the size is part of the request
}

static void ink() {
    CHECK(!isLightInk({0, 0, 0.024, 0.8}) && isLightInk({1, 1, 1, 1}) && !isLightInk({0.2, 0.2, 0.2}) && isLightInk({0.93, 0.93, 0.93}));
    CHECK(static_cast<int>(styleOf(true)) == 1 && static_cast<int>(styleOf(false)) == 2);
}

static void boxes() {
    CHECK((intersect({0, 0, 100, 50}, {-1, 0, 102, 47}) == Rect{0, 0, 100, 47}));
    CHECK(intersect({0, 0, 10, 10}, {20, 0, 5, 5}).empty());
    // A window that draws its own shadow: 14 px left of it, 12 above.
    CHECK((Rect{0, 0, 640, 47}.moved(14, 12) == Rect{14, 12, 640, 47}));
    for (const double r : {12.0, 15.0, 18.0}) // where the diagonal meets the circle
        CHECK(std::abs(radiusFromDiagonal(r - r * std::sqrt(0.5)) - r) < 1e-9);

    // Header over the content, sidebar beside both: the rest is covered once, and nothing else is.
    const Rect window{0, 0, 800, 600};
    const std::vector<Hole> holes{{{0, 0, 220, 600}, 0, {}}, {{220, 0, 580, 47}, 0, {}}};
    const auto rest = around(window, holes);
    double area = 0;
    for (std::size_t i = 0; i < rest.size(); ++i) {
        area += rest[i].w * rest[i].h;
        for (const auto& h : holes)
            CHECK(intersect(rest[i], h.box).empty());
        for (std::size_t j = 0; j < i; ++j)
            CHECK(intersect(rest[i], rest[j]).empty());
    }
    CHECK(area == 580.0 * 553);
    CHECK(around(window, {{window, 0, {}}}).empty());
}

static void styleSheet() {
    const Color color{0.98, 0.98, 0.98, 1};
    const auto header = [&](double w, double h) { return holedBackground(".x", {0, 0, w, h}, {{{0, 0, w, 47}, 0, {}}}, color, true); };
    CHECK(header(800, 600) == header(1200, 700)); // resizing a window with a header bar restyles nothing
    CHECK(header(800, 600).contains("background-position:0.000px 47.000px;"));
    CHECK(!header(800, 600).contains("radial-gradient"));
    const auto rounded = holedBackground(".x", {0, 0, 800, 600}, {{{0, 0, 800, 47}, 15, {true, true, false, false}}}, color, true);
    std::size_t gradients = 0;
    for (auto at = rounded.find("radial"); at != std::string::npos; at = rounded.find("radial", at + 1))
        ++gradients;
    CHECK(gradients == 2); // the two corners inside the window
    CHECK(number(-0.5) == "-0.500" && number(12) == "12.000");
}

int main() {
    wireEncoding();
    deduplication();
    ink();
    boxes();
    styleSheet();
    return finish("layout");
}
