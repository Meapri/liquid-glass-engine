#include "../core.hpp"
#include "../reveal.hpp"
#include "check.hpp"

#include <cmath>
#include <cstring>
#include <limits>
#include <random>

using namespace lumen::glass;

namespace {

Card card(u32 id, int x, int y, int w, int h, int r, int power = 4, Style style = Style::darkInk) {
    return {id, x * unit, y * unit, w * unit, h * unit, r * unit, power * unit, style};
}

void validation() {
    std::vector<Card> cards{card(1, 0, 0, 100, 50, 10), card(2, 10, 60, 40, 40, 20)};
    std::vector<ProfileBinding> profiles{{2, Profile::clearLiquid}};
    Replacement m{{7}, 5, Phase::activate, 200, 200, cards, profiles, 0};
    CHECK(validate(m, 4) == Result::ok);
    CHECK(validate(m, 5) == Result::stale);
    m.serial = std::numeric_limits<u64>::max();
    CHECK(validate(m, m.serial - 1) == Result::ok);
    m.serial = 5;
    const auto invalid = [&](auto change) {
        auto c = cards;
        auto p = profiles;
        auto r = m;
        change(r, c, p);
        r.cards = c;
        r.profiles = p;
        return validate(r, 0) == Result::invalid;
    };
    CHECK(invalid([](auto&, auto& c, auto&) { c[1].id = 1; }));
    CHECK(invalid([](auto&, auto& c, auto&) { c[0].id = 0; }));
    CHECK(invalid([](auto&, auto& c, auto&) { c[0].w = 0; }));
    CHECK(invalid([](auto&, auto& c, auto&) { c[0].r = 26 * unit; }));
    CHECK(invalid([](auto&, auto& c, auto&) { c[0].r = -1; }));
    CHECK(invalid([](auto&, auto& c, auto&) { c[0].power = 2 * unit - 1; }));
    CHECK(invalid([](auto&, auto& c, auto&) { c[0].x = std::numeric_limits<i32>::min(); }));
    CHECK(invalid([](auto&, auto& c, auto&) { c[0].style = static_cast<Style>(3); }));
    CHECK(invalid([](auto&, auto& c, auto&) { c[0].style = packStyle(Style::darkInk, 255); }));
    CHECK(invalid([](auto&, auto& c, auto&) { c[0].style = static_cast<Style>(0x00010002u); }));
    CHECK(invalid([](auto&, auto& c, auto&) { c[0].style = static_cast<Style>(0x00000503u); }));
    CHECK(!invalid([](auto&, auto& c, auto&) { c[0].style = packStyle(Style::neutral, 0); }));
    CHECK(!invalid([](auto&, auto& c, auto&) { c[0].style = packStyle(Style::lightInk, 128); }));
    CHECK(!invalid([](auto&, auto& c, auto&) { c[0].style = packStyle(Style::darkInk, 254); }));
    CHECK(invalid([](auto&, auto& c, auto&) { c.clear(); }));
    CHECK(invalid([](auto&, auto& c, auto&) { c.clear(); for (u32 i = 1; i <= 65; ++i) c.push_back(card(i, 0, 0, 9, 9, 1)); }));
    CHECK(!invalid([](auto&, auto& c, auto& p) { c.clear(); p.clear(); for (u32 i = 1; i <= 64; ++i) c.push_back(card(i, 0, 0, 9, 9, 1)); }));
    CHECK(invalid([](auto&, auto&, auto& p) { p[0].id = 9; }));
    CHECK(invalid([](auto&, auto&, auto& p) { p[0].profile = static_cast<Profile>(3); }));
    CHECK(invalid([](auto&, auto&, auto& p) { p.push_back(p[0]); }));
    CHECK(invalid([](auto& r, auto&, auto&) { r.surfaceWidth = 0; }));
    CHECK(invalid([](auto& r, auto&, auto&) { r.phase = static_cast<Phase>(3); }));
    m.phase = Phase::clear;
    CHECK(validate(m, 0) == Result::invalid);
    m.cards = {};
    m.profiles = {};
    CHECK(validate(m, 0) == Result::ok);
}

void decoding() {
    const Card in{0x01020304, -256, 512, 25600, 12800, 2560, 1024, Style::lightInk};
    const std::array<u32, 8> words{in.id, u32(in.x), u32(in.y), u32(in.w), u32(in.h), u32(in.r), u32(in.power), u32(in.style)};
    std::vector<unsigned char> bytes(1 + 65 * 32);
    for (std::size_t n = 0; n < 65; ++n)
        for (std::size_t i = 0; i < 8; ++i)
            for (std::size_t b = 0; b < 4; ++b)
                bytes[1 + n * 32 + i * 4 + b] = static_cast<unsigned char>(words[i] >> (8 * b));
    std::vector<Card> out;
    CHECK(decodeCards(bytes.data() + 1, 64, out) && out.size() == 2 && out[0] == in && out[1] == in); // unaligned
    CHECK(decodeCards(bytes.data() + 1, 64 * 32, out) && out.size() == 64);
    CHECK(!decodeCards(bytes.data() + 1, 65 * 32, out) && out.empty());
    CHECK(!decodeCards(bytes.data() + 1, 33, out));
    CHECK(!decodeCards(nullptr, 32, out));
    CHECK(decodeCards(nullptr, 0, out) && out.empty());
}

void footprints() {
    std::mt19937 rng(1);
    const auto pick = [&](int a, int b) { return std::uniform_int_distribution<int>(a, b)(rng); };
    for (int i = 0; i < 20000; ++i) {
        const int w = pick(1, 4000), h = pick(1, 3000), d = pick(0, 64);
        const int x = pick(-500, 4200), y = pick(-500, 3200);
        const Rect paint{x, y, x + pick(1, 2000), y + pick(1, 2000)};
        const auto f = footprint(paint, w, h, d);
        if (paint.clip({0, 0, w, h}).empty()) {
            CHECK(f.tile.empty());
            continue;
        }
        const i32 pad = d + filterSupport;
        CHECK(f.paint == paint.clip({0, 0, w, h}));
        CHECK(f.tile.x0 % 4 == 0 && f.tile.y0 % 4 == 0 && f.tile.x1 % 4 == 0 && f.tile.y1 % 4 == 0);
        CHECK(f.tile.x0 <= f.paint.x0 - pad && f.tile.x1 >= f.paint.x1 + pad && f.tile.x0 > f.paint.x0 - pad - 4);
        CHECK(f.read == f.tile.clip({0, 0, w, h}));
        const u64 bytes = Pool::cost(u64(f.tile.x1 - f.tile.x0), u64(f.tile.y1 - f.tile.y0));
        CHECK(bytes >= f.texels() * 4 && bytes <= f.texels() * 4 + f.tile.area() * 4 / 11); // the mips add a third of the coarse level
    }
    CHECK(footprint({0, 0, 9, 9}, 100, 100, maxDisplacement + 1).tile.empty());
    CHECK(footprint({0, 0, 9, 9}, 0, 100, 5).tile.empty());

    // Every read that leaves the card stays inside the reserved margin, at any size and scale.
    for (const auto profile : {Profile::clearLiquid, Profile::balancedOptical, Profile::focusedSheet})
        for (const float scale : {1.0F, 1.25F, 1.5F, 2.0F, 3.0F})
            for (const int side : {12, 24, 44, 64, 100, 160, 340, 700})
                for (const auto style : {Style::darkInk, Style::lightInk}) {
                    const auto lens = makeLens(card(1, 300, 200, side + 90, side, side / 4, 4, style), profile, 0, {0, 0, scale, scale}, 1);
                    const Rect paint = paintBox(lens, {0, 0, 8000, 8000});
                    const auto f = lensFootprint(paint, 8000, 8000, lens);
                    const auto b = finishBlock(lens, defaultPalette(), paint, f.tile, {scale});
                    const float outer = b.v[b.outerAndBlur][2] > 0 ? b.v[b.refraction][2] : 0;
                    const float bleed = b.v[b.bleedParams][3] > 0 ? b.v[b.bleedParams][0] : 0;
                    const float reach = std::max(outer, bleed) * scale;
                    const i32 d = displacement(lens);
                    CHECK(reach <= float(d) && d <= maxDisplacement && b.v[b.refraction][0] < 0);
                    CHECK(f.read.x0 <= f.paint.x0 - d - 24 && f.read.y1 >= f.paint.y1 + d + 24 && f.paint == cardBox(lens, paint));
                    CHECK(f.tile.x0 <= f.read.x0 && f.tile.y0 <= f.read.y0 && f.tile.x1 >= f.read.x1 && f.tile.y1 >= f.read.y1);
                    for (const i32 v : {f.tile.x0, f.tile.y0, f.tile.x1, f.tile.y1})
                        CHECK(v % tileGrid == 0);
                    // on a real screen the tile stops a strip past the edge and still holds all there is to read
                    const auto cut = lensFootprint(paint, 1920, 1200, lens);
                    if (!cut.paint.empty())
                        CHECK(cut.tile.x0 >= -offscreen - tileGrid && cut.tile.y0 >= -offscreen - tileGrid && cut.tile.x1 <= 1920 + offscreen + tileGrid && cut.tile.y1 <= 1200 + offscreen + tileGrid &&
                              cut.tile.clip(cut.read) == cut.read);
                    // the inward bend never crosses the card
                    CHECK(-b.v[b.refraction][0] <= float(side));
                }
}

struct Golden {
    int profile;
    bool dark;
    float scale, side, capture, ovalization;
    float p[19][4];
    float spread;
};
const Golden golden[] = {
#include "ipr/golden.inc"
};

// Every profile is one glass, and all but its blur and the clearness of its face are UiUi's Regular, number by number.
void uiuiParity() {
    double worst = 0;
    std::size_t recipes = 0;
    for (const auto& g : golden) {
        if (static_cast<Profile>(g.profile) != Profile::balancedOptical)
            continue;
        ++recipes;
        const auto side = static_cast<int>(g.side);
        const auto look = [&](Profile p) {
            const auto l = makeLens(card(1, 0, 0, side * 3 / 2, side, 5, 4, g.dark ? Style::lightInk : Style::darkInk), p, 0, {0, 0, g.scale, g.scale}, 1);
            return finishBlock(l, defaultPalette(), {0, 0, 1, 1}, {}, {g.scale});
        };
        const auto b = look(Profile::balancedOptical);
        CHECK(look(Profile::clearLiquid) == b && look(Profile::focusedSheet) == b);
        const auto same = [&](u32 slot, const float (&want)[4], std::array<bool, 4> skip = {}) {
            for (std::size_t i = 0; i < 4; ++i)
                if (!skip[i]) {
                    const double e = std::abs(double{b.v[slot][i]} - want[i]);
                    worst = std::max(worst, e);
                    if (e > 2e-4)
                        std::printf("  dark %d scale %g side %g slot %u[%zu]: %g, UiUi %g\n", g.dark, double{g.scale}, double{g.side}, slot, i, double{b.v[slot][i]}, double{want[i]});
                    CHECK(e <= 2e-4);
                }
        };
        same(b.refraction, g.p[0]);
        same(b.outerAndBlur, g.p[1], {false, false, false, true});
        same(b.blurDistances, g.p[2]);
        const float fill[4]{2 * g.p[4][0], g.p[4][1], g.p[4][2], g.p[4][3]}; // printed for a source at half scale, and ours is of every pixel
        same(b.blurFill, fill);
        for (u32 i = 0; i < 3; ++i)
            same(b.faceMatrix + i, g.p[5 + i]); // bleedMatrix saturation is calmed in both light and dark modes
        same(b.faceAndClamp, g.p[8], {false, false, true, true}); // ours: blur base, plate
        const float bleed[4]{g.p[12][0], g.p[12][1], 2 * g.p[12][2], g.p[12][3]};
        // Bleed reach/radius/opacity are calmed relative to UiUi; small cards (0) still have zero bleed.
        same(b.bleedParams, bleed, {true, true, g.p[12][3] != 0, g.p[12][3] != 0});
        same(b.bleedBand, g.p[13]);
        same(b.rimGeometry, g.p[15]);
        CHECK(b.v[b.dispersion] == Row{}); // UiUi keeps the prism for its lifted lens
        same(b.ringGeometry, g.p[17]);
        const float rim[4]{g.p[16][0], g.p[16][1], g.p[18][0], g.p[18][1]};
        same(b.rimStyle, rim);
        CHECK(std::abs(b.v[b.shape1][3] - g.ovalization) < 1e-6F);
        CHECK(std::abs(b.v[b.keyLight][1] - std::cos(g.spread)) < 1e-6F);
    }
    CHECK(recipes > 0);
    std::printf("  %zu UiUi recipes, worst parameter error %.1e\n", recipes, worst);
}

// The blur: as wide over the rim in the face as in the fill, 1.4 points on a large sheet, 5 points 44 points in, and less of both on
// a small card. Nowhere does it get narrower on the way.
void blurRamp() {
    for (const float scale : {1.0F, 1.5F, 2.0F})
        for (const int side : {24, 44, 64, 80, 88, 160, 400, 700})
            for (const bool dark : {false, true}) {
                const auto b = finishBlock(makeLens(card(1, 0, 0, side * 2, side, 5, 4, dark ? Style::lightInk : Style::darkInk), Profile::balancedOptical, 0, {0, 0, scale, scale}, 1),
                                           defaultPalette(), {0, 0, 1, 1}, {}, {scale});
                const float bevel = std::min(static_cast<float>(side) / 80, 1.0F), rim = b.v[b.contour][0], depth = b.v[b.contour][1];
                CHECK(std::abs(rim - 2.8F * bevel * scale) < 1e-4F && std::abs(b.v[b.blurFill][0] - 16 * scale) < 1e-4F);
                CHECK(std::abs(depth - std::min(44 * bevel, 0.5F * static_cast<float>(side))) < 1e-4F && depth >= b.v[b.refraction][1]);
                const auto& w = b.v[b.blurWidths];
                CHECK(w[0] >= w[1] && w[1] == w[2] && w[2] == w[3] && w[3] * b.v[b.outerAndBlur][3] >= rim - 1e-4F && w[0] * b.v[b.outerAndBlur][3] <= b.v[b.blurFill][0]);
            }
}

void bleedTuning() {
    for (const int side : {24, 64, 80, 160, 400, 700}) {
        const double t = std::clamp((side - 64.0) / 96.0, 0.0, 1.0);
        for (const bool dark : {false, true}) {
            const auto g = resolveGlass(side * 1.5, side, dark, 1.5);
            const double reach = 0.15 * side;
            CHECK(std::abs(g.bleed - reach) < 1e-9);
            CHECK(std::abs(g.bleedBlurRadius - (t > 0 ? std::min(reach, 64.0) : 0.0)) < 1e-9);
            CHECK(std::abs(g.bleedOpacity - (dark ? 0.30 : 0.20) * t) < 1e-9);
            CHECK(std::abs(g.bleedWhite - (dark ? 0.34 : 1.0)) < 1e-9);
            CHECK(std::abs(g.bleedBlack - (dark ? 0.10 : 0.9)) < 1e-9);
            CHECK(std::abs(g.bleedSaturation - (dark ? 0.26 : 0.7)) < 1e-9);
            CHECK(g.gradientOvalization == (t > 0 ? 0.5 : 0.0));
        }
    }
}

void light() {
    const auto near = [](Direction a, double x, double y) { return std::hypot(a[0] - x, a[1] - y) < 1e-3; };
    const double q = std::sqrt(0.5);
    CHECK(near(pointerLight(520, 390, 500, 400, 300, 200, {}), 20, -10)); // over the card: where it is
    CHECK(near(pointerLight(500, 240, 500, 400, 300, 200, {}), 0, -160)); // near it too
    CHECK(near(pointerLight(620, -5000, 500, 400, 300, 200, {}), 120, -100 - lightReach)); // far off: before the edge
    CHECK(near(pointerLight(std::nan(""), 0, 0, 0, 50, 50, {3, 4}), 3, 4));
    for (const auto& [x, y] : {std::pair{0, 0}, {1000, 0}, {1000, 1000}, {0, 1000}}) {
        const auto d = pointerLight(x, y, 500, 500, 300, 300, {});
        const double off = std::hypot(std::abs(d[0]) - 150, std::abs(d[1]) - 150);
        CHECK(near(d, (x ? 1 : -1) * (150 + off * q), (y ? 1 : -1) * (150 + off * q)) && off > 0.9 * lightReach && off < lightReach);
    }
    double before = 0;
    for (int d = 1; d < 1500; ++d) { // farther is farther, without a jump
        const double off = -100.0 - pointerLight(0, -100 - d, 0, 0, 300, 200, {})[1];
        CHECK(off > before - 1e-4 && off < before + 1.01 && off <= lightReach);
        before = off;
    }
    CHECK(!turned({10, 10}, {10.4F, 10}) && turned({10, 10}, {10.4F, 10.4F}));

    const auto l = makeLens(card(1, 0, 0, 300, 200, 20), Profile::balancedOptical, 0, {}, 1);
    const auto rest = finishBlock(l, defaultPalette(), {0, 0, 1, 1}, {}, {});
    const auto lit = finishBlock(l, defaultPalette(), {0, 0, 1, 1}, {}, {1, {0, 150}});
    CHECK(rest != lit && sameButLight(rest, lit));
    auto faded = lit;
    faded.v[lit.shape1][2] = 0.5F;
    CHECK(!sameButLight(rest, faded));
}

void geometry() {
    const auto c = card(1, 10, 20, 100, 40, 20, 2);
    const auto l = makeLens(c, Profile::clearLiquid, 0, {30, 60, 1.5, 1.5}, 1);
    CHECK(l.x == 45 && l.y == 90 && l.w == 150 && l.h == 60 && l.radius == 30);
    CHECK(cardBox(l, {0, 0, 1920, 1200}) == Rect{44, 89, 196, 151});
    CHECK(cardBox(l, {0, 0, 100, 100}) == Rect{44, 89, 100, 100});
    CHECK(variantFor(l) == 0);
    CHECK(variantFor(makeLens(card(1, 0, 0, 200, 200, 22), Profile::balancedOptical, 0, {}, 1)) == 1);
    CHECK(variantFor(makeLens(card(1, 0, 0, 200, 42, 14, 3), Profile::balancedOptical, 0, {}, 1)) == 2);
    CHECK(variantFor(makeLens(card(1, 0, 0, 340, 40, 20, 0), Profile::balancedOptical, 0, {}, 1)) == 3);
    // The recipe is a function of points alone.
    for (const auto profile : {Profile::clearLiquid, Profile::balancedOptical, Profile::focusedSheet})
        for (const float scale : {1.5F, 2.0F}) {
            const auto a = finishBlock(makeLens(card(1, 0, 0, 160, 44, 22), profile, 0, {}, 1), defaultPalette(), {}, {}, {});
            const auto b = finishBlock(makeLens(card(1, 0, 0, 160, 44, 22), profile, 0, {0, 0, scale, scale}, 1), defaultPalette(), {}, {}, {scale});
            for (const u32 slot : {a.refraction, a.blurDistances, a.blurWidths, a.faceMatrix, a.bleedBand, a.ringGeometry})
                for (std::size_t i = 0; i < 4; ++i)
                    CHECK(std::abs(a.v[slot][i] - b.v[slot][i]) < 1e-4F);
            CHECK(std::abs(a.v[a.blurFill][0] * scale - b.v[b.blurFill][0]) < 1e-4F);
        }
    const auto flat = makeLens(card(1, 0, 0, 50, 50, 0), Profile::focusedSheet, 0, {}, 2);
    CHECK(flat.opacity == 1 && flat.radius == 0);
    // Per-card invAlpha packed in word 7 bits 8..15 multiplies layer opacity and preserves style.
    for (const u32 inv : {0u, 64u, 128u, 191u, 254u}) {
        const auto fading = card(1, 10, 20, 100, 40, 12, 4, packStyle(Style::lightInk, inv));
        CHECK(cardStyle(fading) == Style::lightInk && cardInvAlpha(fading) == inv);
        const float expected = inv == 0 ? 1.0F : 1.0F - static_cast<float>(inv) / 255.0F;
        CHECK(std::abs(cardOpacity(fading) - expected) < 1e-6F);
        const auto fl = makeLens(fading, Profile::balancedOptical, 0, {}, 0.8F);
        CHECK(fl.style == Style::lightInk && std::abs(fl.opacity - 0.8F * expected) < 1e-6F);
        const auto fb = finishBlock(fl, defaultPalette(), {0, 0, 1, 1}, {}, {});
        CHECK(std::abs(fb.v[fb.shape1][2] - fl.opacity) < 1e-6F);
    }
}

struct FakeGpu final : Pipeline, Pool::Backend {
    Pool pool{*this};
    u32 names = 0;
    int live = 0, captures = 0, reductions = 0;
    bool failCreate = false, failCoarse = false, refill = false;
    bool refillable(const SampleKey&, const Pyramid& p) const noexcept override { return refill && pool.valid(p.lease); }
    bool create(u32 w, u32 h, Pyramid& p) noexcept override {
        if (failCreate)
            return false;
        p.fine = {++names, ++names, w, h};
        p.coarse = {++names, ++names, w / 2, h / 2};
        ++live;
        return true;
    }
    void destroy(Pyramid& p) noexcept override { live -= p.fine.fbo != 0; p = {}; }
    Result reserve(const SampleKey& k, Pyramid& p) noexcept override {
        return pool.reserve(u32(k.tile.x1 - k.tile.x0), u32(k.tile.y1 - k.tile.y0), p);
    }
    Result capture(const Target&, const SampleKey&, const Level&) noexcept override { ++captures; return Result::ok; }
    Result reduce(const Level&, const Level&) noexcept override { ++reductions; return failCoarse ? Result::unavailable : Result::ok; }
    void release(Pyramid& p) noexcept override { pool.release(p); }
    Result finish(const Target&, const Island&, const Pyramid&) noexcept override { return Result::ok; }
    void loseContext() noexcept override { pool.forget(); }
};

void planning() {
    FakeGpu gpu;
    CacheEntry entry;
    const auto f = footprint({100, 100, 300, 200}, 1920, 1200, 8);
    const SampleKey key{{1}, 1, 1, 1, 1, 1, f.tile, f.read};
    const std::vector<Rect> all{f.read}, none, far{{900, 900, 1000, 1000}}, inside{{150, 150, 160, 160}};
    const std::vector<Rect> ring{{f.read.x0, f.read.y0, f.read.x0 + 1, f.read.y0 + 1}}, partial{{f.read.x0, f.read.y0, f.read.x1, f.read.y1 - 1}};
    const std::vector<Rect> split{{f.read.x0, f.read.y0, 200, f.read.y1}, {200, f.read.y0, f.read.x1, f.read.y1}};
    const auto step = [&](Region below, Region repair, bool visible = true, bool changed = false) {
        return plan(entry, key, f.paint, {below, repair}, visible, changed);
    };
    CHECK(step(none, none).work == Work::rebuildAndFinish); // cold
    CHECK(fill(gpu, entry, key, {0, 0, 0, 0, partial, {}}) == Result::unavailable && gpu.captures == 0 && entry.dirty);
    CHECK(fill(gpu, entry, key, {0, 0, 0, 0, split, {}}) == Result::ok && !entry.dirty);
    CHECK(step(none, none).work == Work::skip);
    CHECK(step(far, far).work == Work::skip);
    CHECK(step(none, inside).work == Work::finish);        // own text, buffer age
    CHECK(step(none, none, true, true).work == Work::finish);
    CHECK(step(none, none, true, true).invalidate == f.paint);
    const auto p = step(ring, ring);                       // one pixel of the read border
    CHECK(p.work == Work::rebuildAndFinish && p.requireBelow == f.read && p.invalidate == f.paint);
    CHECK(step(none, none).work == Work::rebuildAndFinish); // stays dirty until filled
    CHECK(fill(gpu, entry, key, {0, 0, 0, 0, all, {}}) == Result::ok);
    CHECK(step(none, none, false).work == Work::skip && entry.dirty); // hidden: missed damage
    CHECK(fill(gpu, entry, key, {0, 0, 0, 0, all, {}}) == Result::ok);
    const auto before = entry.levels.lease;
    gpu.failCoarse = true;
    CHECK(fill(gpu, entry, key, {0, 0, 0, 0, all, {}}) != Result::ok && entry.dirty && entry.levels.lease == before);
    gpu.failCoarse = false;
    CHECK(fill(gpu, entry, key, {0, 0, 0, 0, all, {}}) == Result::ok);
    for (auto change : {+[](SampleKey& k) { ++k.outputEpoch; }, +[](SampleKey& k) { ++k.planeEpoch; }, +[](SampleKey& k) { ++k.formatEpoch; }}) {
        auto copy = entry;
        auto other = key;
        change(other);
        CHECK(plan(copy, other, f.paint, {}, true, false).work == Work::rebuildAndFinish);
    }
    // Levels that fit are drawn over, others are swapped. A failed refill stays dirty.
    {
        gpu.refill = true;
        const auto lease = entry.levels.lease;
        CHECK(fill(gpu, entry, key, {0, 0, 0, 0, all, {}}) == Result::ok && entry.levels.lease == lease && !entry.dirty);
        gpu.failCoarse = true;
        CHECK(fill(gpu, entry, key, {0, 0, 0, 0, all, {}}) != Result::ok && entry.levels.lease == lease && entry.dirty);
        CHECK(fill(gpu, entry, key, {0, 0, 0, 0, partial, {}}) == Result::unavailable);
        gpu.failCoarse = gpu.refill = false;
        CHECK(fill(gpu, entry, key, {0, 0, 0, 0, all, {}}) == Result::ok && entry.levels.lease != lease);
    }
    // Steady rebuilds of one size swap two slots and allocate nothing.
    const auto allocations = gpu.pool.allocations();
    for (int i = 0; i < 100; ++i) {
        gpu.pool.beginFrame();
        CHECK(fill(gpu, entry, key, {0, 0, 0, 0, all, {}}) == Result::ok);
    }
    CHECK(gpu.pool.allocations() == allocations && gpu.pool.leases() == 1);
    gpu.release(entry.levels);
    gpu.pool.trim();
    CHECK(gpu.live == 0 && gpu.pool.bytes() == 0);
}

void pool() {
    FakeGpu gpu;
    auto& p = gpu.pool;
    CHECK(p.limit() == 128ULL << 20);
    p.setLimit(1ULL << 40);
    CHECK(p.limit() == 128ULL << 20); // hard ceiling
    std::vector<Pyramid> held(40);
    for (auto& h : held) { // 1024x1024 tiles: 16/3 MiB each
        p.beginFrame();
        CHECK(p.reserve(1024, 1024, h) == Result::ok);
        CHECK(p.bytes() <= p.limit());
    }
    CHECK(p.evictions() == 40 - 24 && p.peak() <= p.limit());
    CHECK(!p.valid(held[0].lease) && !p.valid(held[15].lease) && p.valid(held[16].lease) && p.valid(held[39].lease)); // LRU
    p.beginFrame();
    for (std::size_t i = 16; i < 40; ++i)
        p.pin(held[i].lease);
    Pyramid extra;
    CHECK(p.reserve(1024, 1024, extra) == Result::overBudget && !extra.lease); // this frame's leases are safe
    p.beginFrame();
    p.pin(held[16].lease);
    CHECK(p.reserve(1024, 1024, extra) == Result::ok && p.valid(held[16].lease) && !p.valid(held[17].lease));
    CHECK(p.reserve(8192, 8192, extra) == Result::overBudget);
    CHECK(p.reserve(10, 12, extra) == Result::invalid && p.reserve(0, 4, extra) == Result::invalid);
    p.setLimit(8ULL << 20);
    p.beginFrame();
    p.setLimit(8ULL << 20);
    CHECK(p.bytes() <= 8ULL << 20);
    gpu.failCreate = true;
    CHECK(p.reserve(64, 64, extra) == Result::unavailable && !extra.lease);
    gpu.failCreate = false;
    p.clear();
    CHECK(gpu.live == 0 && p.bytes() == 0);

    // Random traffic never exceeds the limit or leaks a slot.
    std::mt19937 rng(2);
    p.setLimit(poolHardLimit);
    std::vector<Pyramid> any(24);
    for (int i = 0; i < 20000; ++i) {
        if (i % 7 == 0)
            p.beginFrame();
        auto& h = any[rng() % any.size()];
        if (rng() % 3 == 0)
            p.release(h);
        else {
            Pyramid next;
            if (p.reserve(4 * (1 + rng() % 500), 4 * (1 + rng() % 400), next) == Result::ok) {
                p.release(h);
                h = next;
            }
        }
        if (p.bytes() > p.limit() || p.leases() > any.size()) {
            CHECK(false);
            break;
        }
    }
    p.clear();
    CHECK(gpu.live == 0);
}

void registry() {
    Registry r;
    const std::vector<Card> cards{card(1, 0, 0, 100, 50, 10)};
    const auto msg = [&](u64 serial, Phase phase, i32 w = 200) {
        return Replacement{{1}, serial, phase, w, 100, phase == Phase::clear ? std::span<const Card>{} : std::span<const Card>(cards), {}, 3};
    };
    CHECK(r.stage(msg(1, Phase::activate), 1) == Result::unavailable); // unbound
    r.add({1});
    CHECK(r.check(msg(1, Phase::prepare)) == Result::ok);
    r.accept({1}, 1);
    CHECK(r.stage(msg(1, Phase::activate), 1) == Result::stale);
    CHECK(r.stage(msg(2, Phase::activate), 10) == Result::ok);
    CHECK(r.active({1}).cards.empty());
    CHECK(r.apply({1}, 10, 200, 100) == Result::ok);
    CHECK(r.active({1}).serial == 2 && r.active({1}).cards.size() == 1 && r.active({1}).paletteRevision == 3);
    CHECK(r.stage(msg(3, Phase::activate, 300), 11) == Result::ok);
    CHECK(r.apply({1}, 11, 200, 100) == Result::invalid && r.active({1}).serial == 2); // size mismatch
    CHECK(r.stage(msg(4, Phase::activate), 12) == Result::ok && r.stage(msg(5, Phase::activate), 13) == Result::ok);
    CHECK(r.apply({1}, 13, 200, 100) == Result::ok && r.active({1}).serial == 5 && r.staged({1}) == 0); // merged
    CHECK(r.apply({1}, 12, 200, 100) == Result::stale);
    CHECK(r.stage(msg(6, Phase::clear), 14) == Result::ok && r.apply({1}, 14, 0, 0) == Result::ok && r.active({1}).cards.empty());
    u64 serial = 7;
    for (std::size_t i = 0; i < Registry::maxStaged; ++i, ++serial)
        CHECK(r.stage(msg(serial, Phase::activate), 100 + i) == Result::ok);
    CHECK(r.stage(msg(serial, Phase::activate), 999) == Result::overBudget);
    r.drop({1}, 100);
    CHECK(r.staged({1}) == Registry::maxStaged - 1);
    r.unmap({1});
    CHECK(r.staged({1}) == 0);
    r.destroy({1});
    CHECK(r.check(msg(99, Phase::prepare)) == Result::unavailable);
}

void palettes() {
    Rgb c;
    CHECK(parseHex("#ffFF00", c) && c == Rgb{1, 1, 0});
    for (const char* bad : {"", "ffffff", "#fffff", "#fffffff", "#ggffff", "#fff"})
        CHECK(!parseHex(bad, c));
    CHECK(!invalidReason(defaultPalette()));
    auto p = defaultPalette();
    p.light.guard = 0.95F;
    CHECK(invalidReason(p));
    p = defaultPalette();
    p.dark.sigma[1] = std::numeric_limits<float>::quiet_NaN();
    CHECK(invalidReason(p));
    PaletteBook book;
    const auto first = book.activeToken();
    CHECK(book.publish(defaultPalette()) == first);
    p = defaultPalette();
    for (int i = 0; i < 20; ++i) {
        p.revision = std::to_string(i);
        (void)book.publish(p);
    }
    CHECK(book.find("19") == book.activeToken() && book.find("12") && !book.find("11") && !book.find("default"));
    CHECK(&book.get(first) == &book.active()); // forgotten tokens fall back
}

// UiUi's drop shadow: GlassMaterialProvider.cpp's values, painted around the card and nowhere else counted.
void shadows() {
    const Rect all{0, 0, 8000, 8000};
    for (const float scale : {1.0F, 1.5F, 2.0F, 3.0F}) {
        const auto lens = [&](int side, Profile p, Style s) { return makeLens(card(1, 200, 200, 400, side, 20, 4, s), p, 0, {0, 0, scale, scale}, 1); };
        struct Want { int side; float light, dark, radius; };
        for (const auto& w : {Want{44, 0.04F, 0.04F, 4}, {64, 0.04F, 0.04F, 4}, {112, 0.22F, 0.32F, 14}, {160, 0.4F, 0.6F, 24}, {390, 0.4F, 0.6F, 24}})
            for (const auto profile : {Profile::clearLiquid, Profile::balancedOptical, Profile::focusedSheet})
                for (const auto style : {Style::darkInk, Style::lightInk}) {
                    const auto l = lens(w.side, profile, style);
                    const auto paint = paintBox(l, all), inner = cardBox(l, all);
                    const auto b = finishBlock(l, defaultPalette(), paint, {}, {scale});
                    const auto& s = b.v[b.dropShadow];
                    CHECK(s[0] == 8 && std::abs(s[1] - w.radius) < 1e-4F && std::abs(s[2] - 0.3F * (style == Style::lightInk ? w.dark : w.light)) < 1e-6F);
                    // Two radii out the falloff is zero, and the box ends there, 8 points further down.
                    const auto px = [&](float pt) { return static_cast<i32>(std::ceil(pt * scale)); };
                    CHECK(std::abs(paint.x0 - (inner.x0 + 1 - px(2 * w.radius))) <= 1 && std::abs(paint.x1 - (inner.x1 - 1 + px(2 * w.radius))) <= 1);
                    CHECK(std::abs(paint.y0 - std::min(inner.y0, inner.y0 + 1 - px(2 * w.radius - 8))) <= 1 && std::abs(paint.y1 - (inner.y1 - 1 + px(2 * w.radius + 8))) <= 1);
                    CHECK(paint.clip(inner) == inner);
                    // What is sampled is the card's: the pyramid is as large as without a shadow.
                    auto plain = l;
                    plain.shadowPx = plain.shadowDropPx = 0;
                    const auto f = lensFootprint(paint, 8000, 8000, l), g = lensFootprint(paintBox(plain, all), 8000, 8000, plain);
                    CHECK(f.paint == inner && f.tile == g.tile && f.read == g.read && paintBox(plain, all) == inner);
                    CHECK(finishBlock(plain, defaultPalette(), inner, {}, {scale}).v[b.dropShadow] == Row{});
                }
    }
    const auto gone = makeLens(card(1, 0, 2000, 400, 300, 20), Profile::balancedOptical, 0, {}, 1);
    CHECK(paintBox(gone, {0, 0, 1920, 1200}).empty()); // no card, no shadow
}

// Four disjoint strips inside the paint box, and nothing the light can reach between them.
void rims() {
    std::mt19937 rng(5);
    const auto pick = [&](int a, int b) { return std::uniform_int_distribution<int>(a, b)(rng); };
    for (int n = 0; n < 3000; ++n) {
        const int w = pick(10, 1200), h = pick(10, 760);
        const float scale = std::array{1.0F, 1.25F, 1.5F, 2.0F, 3.0F}[static_cast<std::size_t>(n % 5)];
        const auto l = makeLens(card(1, pick(-100, 900), pick(-100, 600), w, h, pick(0, std::min(w, h) / 2), pick(2, 8)), Profile::balancedOptical, 0, {0.3, 0.6, scale, scale}, 1);
        const auto paint = paintBox(l, {0, 0, 1920, 1200});
        if (paint.empty())
            continue;
        const auto lit = cardBox(l, paint); // the light stays on the card, the shadow does not change with it
        const auto strips = rimRegion(finishBlock(l, defaultPalette(), paint, {}, {scale}), paint);
        u64 area = 0;
        for (std::size_t i = 0; i < 4; ++i) {
            area += strips[i].area();
            CHECK(strips[i].empty() || strips[i].clip(paint) == strips[i]);
            for (std::size_t j = 0; j < i; ++j)
                CHECK(strips[i].clip(strips[j]).empty());
        }
        CHECK(area <= paint.area());
        for (int k = 0; k < 40; ++k) { // depth below the outline, as element() in shaders.hpp measures it, but shallower or equal
            const int x = pick(lit.x0, lit.x1 - 1), y = pick(lit.y0, lit.y1 - 1);
            const double qx = std::abs(x + 0.5 - l.x - l.w / 2) - l.w / 2 + l.radius, qy = std::abs(y + 0.5 - l.y - l.h / 2) - l.h / 2 + l.radius;
            const double norm = std::min(qx, qy) > 0 ? std::pow(std::pow(qx, l.power) + std::pow(qy, l.power), 1.0 / l.power) : std::max(qx, qy);
            const bool inside = std::ranges::any_of(strips, [&](const Rect& r) { return x >= r.x0 && x < r.x1 && y >= r.y0 && y < r.y1; });
            CHECK(inside || l.radius - norm > std::max(16 * std::max(1.0, scale / 1.5), 8.0 * scale));
        }
    }
    const auto l = makeLens(card(1, 140, 50, 1000, 700, 22), Profile::focusedSheet, 0, {0, 0, 1.5, 1.5}, 1);
    const auto paint = paintBox(l, {0, 0, 1920, 1200});
    u64 area = 0;
    for (const auto& r : rimRegion(finishBlock(l, defaultPalette(), paint, {}, {1.5F}), paint))
        area += r.area();
    CHECK(area * 100 < paint.area() * 8); // a settings card: under 8 %
}

// Windows out of the lock screen: they only ever grow, never beyond their size, and end exactly there.
void windowReveal() {
    using namespace reveal;
    for (const double out : {0.0, 0.5, 1.0, 1.7}) {
        const auto first = pose(0, out), last = pose(total, out);
        CHECK(first.scale == smallest && first.alpha == 0 && first.blur == 0);
        CHECK(last.scale == 1 && last.alpha == 1 && last.blur == 1);
        auto before = first;
        for (double t = 0; t <= total; t += 0.001) {
            const auto now = pose(t, out);
            CHECK(now.scale >= before.scale && now.alpha >= before.alpha && now.blur >= before.blur && now.scale <= 1 && now.alpha <= 1);
            before = now;
        }
    }
    CHECK(pose(wait + 0.02, 1).alpha > pose(wait + 0.02, 0).alpha); // what lies further out is seen first
    // The windows go first and the bar follows, on the same curve: the eye takes it for one movement.
    CHECK(lead >= 0.05 && lead <= 0.12 && wait > 0 && std::abs(wait + lead - bar) < 1e-12);
    CHECK(pose(bar, 1).alpha > 0.5 && pose(bar, 1).alpha < 1); // the bar begins while they still come: no pause between
    // A window further back is never ahead of the one in front, hardly behind it, and in its place at the end.
    for (double t = 0; t <= total; t += 0.001)
        for (std::size_t n = 0; n < 5; ++n)
            CHECK(scale(t, n + 1) <= scale(t, n) && scale(t, 0) - scale(t, n) < 0.06 && scale(t, n) >= smallest && scale(t, n) <= 1);
    CHECK(scale(total, 9) == 1 && scale(total, 0) == 1 && pose(total, 0).scale == scale(total, 0));
    double apart = 0;
    for (double t = 0; t <= bar + end; t += 0.001) {
        const double left = remaining(t - bar) - remaining(t - wait);
        CHECK(left >= 0);
        apart = std::max(apart, left);
    }
    CHECK(apart > 0.25 && apart < 0.6 && total < bar + end); // and the windows rest first
}

void windowLeave() {
    using namespace reveal;
    using leaving::gone;
    CHECK(leaving::pose(0).scale == 1 && leaving::pose(0).alpha == 1 && leaving::pose(0).blur == 1); // begins as it was
    CHECK(leaving::pose(gone).alpha == 0 && leaving::pose(gone + 9).alpha == 0 && leaving::pose(gone).blur == 0); // and leaves nothing
    CHECK(gone < 0.28 && gone < total * 0.6); // nobody waits for a lock, and out is quicker than in
    CHECK(leaving::smallest > 0.7 && leaving::smallest < 0.9); // seen to sink, and not thrown away
    auto before = leaving::pose(0);
    for (double t = 0; t <= 1; t += 0.001) {
        const auto now = leaving::pose(t);
        CHECK(now.scale <= before.scale && now.alpha <= before.alpha && now.blur <= before.blur && now.scale >= leaving::smallest && now.alpha >= 0);
        CHECK(now.alpha == 1 || now.scale < 1); // nothing fades before it moves
        CHECK(now.defocus >= before.defocus && now.defocus <= leaving::farthest && (now.scale < 1 || now.defocus < 1e-9)); // only while moving
        CHECK(t + 0.02 > gone || now.scale - leaving::pose(t + 0.02).scale > 0.002); // and stands still only once it is gone
        CHECK(leaving::scale(t, 1) >= now.scale && leaving::scale(t, 2) >= leaving::scale(t, 1) && leaving::scale(t, 9) == leaving::scale(t, 2)); // in front goes first
        CHECK(now.alpha == 1 || leaving::scale(t, 9) < 1); // and the last of them has set out as well
        before = now;
    }
    CHECK(leaving::pose(gone / 2).scale < 1 - (1 - leaving::smallest) / 2); // most of the way while it is well seen
}

void blocks() {
    const auto palette = defaultPalette();
    auto l = makeLens(card(1, 100, 100, 300, 200, 22), Profile::balancedOptical, 0, {}, 1);
    const auto f = lensFootprint(paintBox(l, {0, 0, 1920, 1200}), 1920, 1200, l);
    const auto day = finishBlock(l, palette, f.paint, f.tile, {});
    l.style = Style::lightInk;
    const auto night = finishBlock(l, palette, f.paint, f.tile, {});
    CHECK(day.v[day.faceAndClamp][1] == 0.94F && night.v[day.faceAndClamp][1] == 0.35F); // by ink, not by palette mode
    CHECK(day.v[day.frame][2] == 1 && plateBlock(day).v[day.frame][2] == -1);
    { // glass over a capture that was made for another place is the glass that would have been planned with it
        const Rect paint{100, 80, 400, 260}, mine{60, 40, 440, 300}, other{20, 60, 420, 340};
        CHECK(sampledFrom(finishBlock(l, paint, mine, {}, 1.0F), paint, other) == finishBlock(l, paint, other, {}, 1.0F));
        CHECK(sampledFrom(finishBlock(l, paint, mine, {}, 1.0F), paint, mine) == finishBlock(l, paint, mine, {}, 1.0F));
        CHECK(finishBlock(l, paint, mine, {}, 1.0F) != finishBlock(l, paint, other, {}, 1.0F));
    }
    // Colorless: every matrix row keeps gray gray, and no palette color arrives.
    for (const auto& b : {day, night})
        for (const u32 m : {b.faceMatrix, b.bleedMatrix})
            for (u32 i = 1; i < 3; ++i)
                CHECK(std::abs((b.v[m][0] + b.v[m][1] + b.v[m][2]) - (b.v[m + i][0] + b.v[m + i][1] + b.v[m + i][2])) < 1e-3F && std::abs(b.v[m][3] - b.v[m + i][3]) < 1e-5F);
    auto legacy = palette;
    legacy.dark.container = legacy.dark.rim = legacy.dark.sigma = legacy.dark.caustic = {1, 0, 1};
    CHECK(finishBlock(l, legacy, f.paint, f.tile, {}) == night);
    OptionsV1 o;
    CHECK(!invalidReason(o));
    o.budgetMiB = 129;
    CHECK(invalidReason(o));
}

void adaptiveTone() {
    using C = AdaptiveTone::Change;
    const auto open = [](bool systemLight, float first, double at = 0) {
        AdaptiveTone t;
        t.activate(systemLight);
        const auto change = t.sample(first, at);
        return std::pair{t, change};
    };
    { // nothing before the surface is active, the system theme before the first sample
        AdaptiveTone t;
        CHECK(!t.active() && t.sample(1, 0) == C::none && !t.resolved());
        t.activate(false);
        CHECK(t.active() && !t.resolved() && !t.light() && t.darkMix(0) == 1 && !t.deadline());
        t.activate(true); // not fresh: no second start
        CHECK(!t.light());
        CHECK(t.sample(std::nanf(""), 0) == C::none && !t.resolved());
    }
    // The first sample decides at once, and between the thresholds for the system theme.
    for (const auto& [system, luma, light] : {std::tuple{false, 0.76F, true}, {false, 0.75F, false}, {false, 0.71F, false}, {false, 0.0F, false}, {false, 1.0F, true},
                                              {true, 0.67F, false}, {true, 0.68F, true}, {true, 0.71F, true}, {true, 1.0F, true}, {true, 0.0F, false}}) {
        const auto [t, change] = open(system, luma);
        CHECK(t.light() == light && t.resolved() && change == (light == system ? C::resolved : C::flipped) && !t.deadline());
        CHECK(t.lumaFixed() == static_cast<u32>(std::lround(luma * 1000)));
    }
    { // between the thresholds nothing moves, whatever the theme
        for (const bool light : {true, false})
            for (const bool system : {true, false}) {
                auto t = open(system, light ? 0.9F : 0.1F).first;
                std::mt19937 rng(3);
                for (int i = 0; i < 5000; ++i)
                    CHECK(t.sample(std::uniform_real_distribution<float>(toneBand(system).dark, toneBand(system).light)(rng), i * 7.0) == C::none && t.light() == light && !t.deadline());
            }
        auto t = open(true, 0.9F).first;
        CHECK(t.sample(0.67F, 10) == C::none && t.light() && t.sample(0.67F, 20) == C::flipped && !t.light());
        CHECK(t.sample(0.75F, 500) == C::none && !t.deadline() && t.sample(0.76F, 520) == C::none && t.sample(0.76F, 530) == C::flipped && t.light());
        CHECK(t.sample(0.68F, 800) == C::none && !t.deadline() && t.light());
    }
    // A bar that is there before its wallpaper has the ink that it has after it, whatever it saw first
    for (const bool system : {true, false})
        for (const float wallpaper : {0.2F, 0.67F, 0.76F, 0.8F, 0.9F})
            for (const float before : {0.0F, 0.3F, 0.7F, 1.0F}) {
                auto t = open(system, before).first;
                t.sample(wallpaper, 50);
                t.settle(150);
                CHECK(t.light() == AdaptiveTone::first(wallpaper, system).light);
            }
    { // one of a set has the ink of its set as long as that can be read
        const auto member = [](bool light) { return ToneHome{light, true}; };
        for (const auto& [set, luma, light] : {std::tuple{true, 0.59F, true}, {true, 0.57F, false}, {true, 1.0F, true}, {false, 0.84F, false}, {false, 0.85F, true}, {false, 0.0F, false}})
            CHECK(AdaptiveTone::first(luma, member(set)).light == light);
        AdaptiveTone white; // the other one has white ink
        white.activate(member(false));
        CHECK(!white.light() && white.darkMix(0) == 1 && white.sample(0.80F, 0) == C::resolved && !white.light());
        CHECK(white.sample(0.85F, 10) == C::none && white.sample(0.85F, 20) == C::flipped && white.light());
        CHECK(white.sample(0.79F, 400) == C::none && !white.deadline() && white.sample(0.77F, 410) == C::none && white.settle(510) == C::flipped && !white.light());
        AdaptiveTone t;
        t.activate(member(true));
        CHECK(t.sample(0.62F, 0) == C::resolved && t.light());
        CHECK(t.sample(0.5F, 10) == C::none && t.sample(0.5F, 20) == C::flipped && !t.light());
        CHECK(t.sample(0.67F, 400) == C::none && !t.deadline() && t.sample(0.69F, 410) == C::none && t.settle(510) == C::flipped && t.light());
        CHECK(t.follow(member(false), 800) == C::flipped && !t.light()); // the set turns, and takes it along
        CHECK(t.follow(member(true), 1200) == C::flipped && t.light());
        CHECK(t.sample(0.95F, 1500) == C::none && t.follow(member(false), 1600) == C::none && t.light()); // but not over paper
        CHECK(t.follow(false, 1700) == C::none && t.light()); // on its own again
    }
    { // what the thresholds leave the ink, without its shadow
        const auto linear = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
        const auto face = [&](double v, bool dark) { // of an even backdrop, with the bleed left out
            const auto b = finishBlock(makeLens(card(1, 0, 0, 300, 60, 20, 4, dark ? Style::lightInk : Style::darkInk), Profile::balancedOptical, 0, {}, 1), defaultPalette(), {}, {}, {});
            const double ceiling = b.v[b.faceAndClamp][1], rolled = ceiling < 0.9999 ? v * ceiling / (ceiling + (1 - ceiling) * v) : v;
            return rolled * (double{b.v[b.faceMatrix][0]} + b.v[b.faceMatrix][1] + b.v[b.faceMatrix][2]) + b.v[b.faceMatrix][3];
        };
        const auto white = [&](double v) { return 1.05 / (linear(face(v, true)) + 0.05); };
        const auto black = [&](double v) { return (linear(face(v, false)) + 0.05) / (linear(0.3 * face(v, false)) + 0.05); }; // 70 %
        const auto own = toneBand(false);
        const ToneBand set{toneBand({true, true}).dark, toneBand({false, true}).light};
        std::printf("  white ink %.1f and black ink %.1f at the ends of the band, %.1f and %.1f in a set\n", white(own.light), black(own.dark), white(set.light), black(set.dark));
        CHECK(white(own.light) >= 2.5 && black(own.dark) >= 6 && white(set.light) >= 2.3 && black(set.dark) >= 5.5);
    }
    { // visible: one odd sample is not enough, two in a row are, and so is one that stays
        auto t = open(false, 0.2F).first;
        CHECK(t.sample(0.9F, 1000) == C::none && !t.light() && t.deadline() == 1100.0);
        CHECK(t.sample(0.2F, 1010) == C::none && !t.deadline()); // it scrolled past
        for (int i = 0; i < 100; ++i) // alternating every frame: no strobe
            CHECK(t.sample(i % 2 ? 0.2F : 0.9F, 1020 + i * 8) == C::none && !t.light());
        CHECK(t.sample(0.9F, 3000) == C::none && t.settle(3099) == C::none && !t.light());
        CHECK(t.settle(3100) == C::flipped && t.light() && !t.deadline() && t.settle(3300) == C::none);
        CHECK(t.sample(0.1F, 4000) == C::none && t.sample(0.1F, 4004) == C::flipped && !t.light());
    }
    { // the fade: 220 ms, monotonic, fast at first, exact at both ends, and turning back starts where it is
        auto t = open(false, 1, 100).first;
        CHECK(t.darkMix(100) == 1 && t.darkMix(320) == 0 && t.darkMix(1e9) == 0 && t.target() == 0);
        float before = 1;
        for (double now = 101; now < 319; ++now) {
            const float m = t.darkMix(now);
            CHECK(m < before && m > 0 && m < 1);
            before = m;
        }
        CHECK(std::abs(t.darkMix(210) - 0.125F) < 1e-6F); // cubic ease-out
        CHECK(t.sample(0, 150) == C::none);
        const float middle = t.darkMix(160);
        CHECK(t.sample(0, 160) == C::flipped && t.darkMix(160) == middle && t.darkMix(170) > middle && t.darkMix(380) == 1);
    }
    { // a new theme decides in the dead band only, and is no news before the first sample
        auto t = open(true, 0.71F).first;
        CHECK(t.follow(true, 10) == C::none && t.follow(false, 10) == C::flipped && !t.light() && t.follow(true, 400) == C::flipped && t.light());
        auto bright = open(true, 0.9F).first;
        CHECK(bright.follow(false, 10) == C::none && bright.light());
        AdaptiveTone early;
        CHECK(early.follow(false, 0) == C::none);
        early.activate(true);
        CHECK(early.follow(false, 0) == C::none && !early.light() && early.sample(0.71F, 5) == C::resolved && !early.light());
    }
    { // told before it was there: the first frame has it, without a fade, and the first sample is no news
        for (const auto& [system, luma, light] : {std::tuple{false, 0.76F, true}, {false, 0.75F, false}, {false, 0.71F, false}, {true, 0.71F, true}, {true, 0.68F, true}, {true, 0.67F, false}}) {
            const auto known = AdaptiveTone::first(luma, system);
            CHECK(known == (AdaptiveTone::Known{light, luma}) && open(system, luma).first.known() == known);
            AdaptiveTone t;
            CHECK(!t.known());
            t.activate(system, known);
            CHECK(t.active() && t.resolved() && t.light() == light && t.known() == known && t.darkMix(-1e9) == t.target() && t.darkMix(0) == t.target());
            CHECK(t.sample(luma, 5) == C::none && t.light() == light && t.darkMix(5) == t.target() && !t.deadline());
        }
        // The first sample is of another picture: it decides as if nothing had been told, and is seen to.
        for (const auto& [system, told, luma, light] : {std::tuple{true, 0.0F, 0.71F, true}, {false, 1.0F, 0.71F, false}, {true, 0.0F, 0.9F, true}, {false, 1.0F, 0.1F, false}}) {
            AdaptiveTone t;
            t.activate(system, AdaptiveTone::first(told, system));
            CHECK(t.light() != light && t.sample(luma, 10) == C::flipped && t.light() == light && t.darkMix(10) == (light ? 1 : 0) && t.darkMix(230) == t.target());
        }
        for (const float luma : {0.68F, 0.71F, 0.75F}) { // of the same, measured a little differently: no flip at the edge
            AdaptiveTone t;
            t.activate(true, AdaptiveTone::first(0.67F, true));
            CHECK(!t.light() && t.sample(luma, 10) == C::none && t.sample(0.74F, 20) == C::none && !t.light());
        }
        AdaptiveTone t; // later changes are seen: as any other they need two samples, and fade
        t.activate(false, AdaptiveTone::first(0.9F, false));
        CHECK(t.sample(0.9F, 5) == C::none);
        CHECK(t.sample(0.1F, 10) == C::none && t.light() && t.sample(0.1F, 20) == C::flipped && !t.light() && t.darkMix(20) == 0 && t.darkMix(240) == 1);
        CHECK(AdaptiveTone::first(7, true).luma == 1 && AdaptiveTone::fixed(0.1234F) == 123);
        t.reset();
        CHECK(!t.known());
    }
    { // unmapped: all of it is forgotten
        auto t = open(false, 0.9F).first;
        t.reset();
        CHECK(!t.active() && !t.resolved() && !t.deadline() && t.sample(0, 1) == C::none && t.follow(false, 1) == C::none);
        t.activate(false);
        CHECK(!t.light() && t.darkMix(2) == 1 && t.sample(0.5F, 3) == C::resolved && !t.light());
    }
    const std::vector<LumaPart> parts{{1, 300}, {0, 100}}, nothing{{1, 0}};
    CHECK(std::abs(surfaceLuma(parts).value_or(-1) - 0.75F) < 1e-6F && !surfaceLuma({}) && !surfaceLuma(nothing));
}

// Both ends of the fade are the static glass to the bit, and nothing on the way jumps.
void toneFades() {
    const auto palette = defaultPalette();
    for (const auto profile : {Profile::clearLiquid, Profile::balancedOptical, Profile::focusedSheet})
        for (const float scale : {1.0F, 1.5F, 2.0F, 3.0F})
            for (const int side : {24, 44, 64, 80, 100, 160, 700}) {
                const auto light = resolveGlass(side * 1.5, side, false, scale), dark = resolveGlass(side * 1.5, side, true, scale);
                const auto bits = [](const ResolvedGlass& a, const ResolvedGlass& b) { return std::memcmp(&a, &b, sizeof a) == 0; };
                CHECK(bits(interpolateGlass(light, dark, 0), light) && bits(interpolateGlass(light, dark, 1), dark));
                CHECK(bits(interpolateGlass(light, dark, -1), light) && bits(interpolateGlass(light, dark, 2), dark) && bits(interpolateGlass(light, dark, std::nan("")), light));
                const auto half = interpolateGlass(light, dark, 0.5);
                CHECK(std::abs(half.faceMaxLuminance - 0.5 * (light.faceMaxLuminance + dark.faceMaxLuminance)) < 1e-12 &&
                      std::abs(half.lightingSpread - 0.5 * (light.lightingSpread + dark.lightingSpread)) < 1e-12);

                const View view{scale, {30, -20}, 1};
                const auto lens = [&](Style style) { return makeLens(card(1, 100, 100, side * 3 / 2, side, side / 4, 4, style), profile, 0, {0, 0, scale, scale}, 1); };
                const auto l = lens(Style::neutral);
                const auto paint = paintBox(l, {0, 0, 8000, 8000});
                const auto at = [&](float m) { return finishBlock(l, paint, {}, view, m); };
                const auto same = [](const FinishBlock& a, const FinishBlock& b) { return a.variant == b.variant && std::memcmp(a.v.data(), b.v.data(), sizeof a.v) == 0; };
                CHECK(same(at(0), finishBlock(lens(Style::darkInk), palette, paint, {}, view)) && same(at(1), finishBlock(lens(Style::lightInk), palette, paint, {}, view)));
                CHECK(at(0) != at(1));
                auto last = at(0);
                const auto day = last, night = at(1);
                for (int k = 1; k <= 200; ++k) {
                    const auto next = at(static_cast<float>(k) / 200);
                    for (u32 slot = 0; slot < FinishBlock::slots; ++slot)
                        for (std::size_t c = 0; c < 4; ++c) {
                            const float whole = std::abs(night.v[slot][c] - day.v[slot][c]);
                            CHECK(std::abs(next.v[slot][c] - last.v[slot][c]) <= 0.03F * (whole + 0.05F));
                        }
                    last = next;
                }
            }
}

// One number from clear over Apple's to tinted, without a step on the way and without moving the glass.
void tints() {
    const auto bits = [](const ResolvedGlass& a, const ResolvedGlass& b) { return std::memcmp(&a, &b, sizeof a) == 0; };
    const auto is = [](double a, double b) { return std::abs(a - b) < 1e-9; };
    for (const bool dark : {false, true})
        for (const int side : {24, 44, 64, 84, 104, 160, 700}) {
            const auto at = [&](double tint) { return resolveGlass(side * 1.5, side, dark, 1.5, tint); };
            const auto clear = at(0), standard = at(0.5), tinted = at(1);
            CHECK(bits(standard, resolveGlass(side * 1.5, side, dark, 1.5)));
            for (const double wrong : {-0.01, 1.01, std::nan(""), std::numeric_limits<double>::infinity()})
                CHECK(bits(at(wrong), standard));
            const double bevel = std::min(side / 4.0, 20.0) / 20;
            CHECK(is(clear.blurFillRimRadius, bevel) && is(standard.blurFillRimRadius, 1.4 * bevel) && is(tinted.blurFillRimRadius, 1.4 * bevel));
            CHECK(is(clear.blurFillRadius, 3.5) && is(clear.blurRadius, 2.8) && is(tinted.blurFillRadius, 8) && is(tinted.blurRadius, 5));
            CHECK(is(clear.faceFillOpacity, 0) && is(clear.faceBlack, 0.125) && is(tinted.faceFillOpacity, 0.5) && is(tinted.faceBlack, dark ? 0.125 : 0.4));
            CHECK(is(tinted.faceFillWhite, dark ? 0.125 : 1) && is(clear.faceMaxLuminance, dark ? 0.72 : 0.94) && is(tinted.faceMaxLuminance, standard.faceMaxLuminance));
            CHECK(is(dark ? clear.blurFillDarkenOpacity : clear.blurFillLightenOpacity, dark ? 0.15 : 0.2) && is(dark ? clear.blurFillLightenOpacity : clear.blurFillDarkenOpacity, 0));
            CHECK(is(at(0.25).blurFillRadius, 5.75) && is(at(0.75).faceFillOpacity, dark ? 0.25 : 0.35));
            CHECK(is(clearLayerTint(0), 0) && is(clearLayerTint(0.5), 0.05) && is(clearLayerTint(1), 0.5) && is(clearLayerTint(-1), 0.05));
            auto last = clear;
            for (int k = 1; k <= 100; ++k) {
                const auto next = at(k / 100.0);
                // The blur still begins at the rim and ends as deep in, and the lens, its light and its shadow are those of every tint.
                CHECK(next.blurOpacity0 * next.blurRadius >= next.blurFillRimRadius - 1e-9 && next.blurFillRadius > next.blurFillRimRadius);
                CHECK(next.blurFillDepth == standard.blurFillDepth && next.innerRefractionAmount == standard.innerRefractionAmount && next.innerRefractionHeight == standard.innerRefractionHeight);
                CHECK(next.outerRefractionAmount == standard.outerRefractionAmount && next.bleed == standard.bleed && next.shadowRadius == standard.shadowRadius && next.shadowOpacity == standard.shadowOpacity);
                CHECK(std::abs(next.blurFillRadius - last.blurFillRadius) < 0.1 && std::abs(next.faceBlack - last.faceBlack) < 0.01 && std::abs(next.faceFillOpacity - last.faceFillOpacity) < 0.011 &&
                      std::abs(next.faceMaxLuminance - last.faceMaxLuminance) < 0.01 && std::abs(next.blurFillLightenOpacity - last.blurFillLightenOpacity) < 0.02);
                last = next;
            }
        }
    const auto l = makeLens(card(1, 100, 100, 400, 300, 20, 4, Style::neutral), Profile::balancedOptical, 0, {0, 0, 1.5, 1.5}, 1);
    const auto paint = paintBox(l, {0, 0, 8000, 8000});
    const auto block = [&](double tint) { return finishBlock(l, paint, {}, View{.scale = 1.5F, .tint = tint}, 0); };
    CHECK(block(0.5) == finishBlock(l, paint, {}, View{.scale = 1.5F}, 0) && block(0) != block(0.5) && block(0.51) != block(0.5) && block(0).variant == block(1).variant);
}

void windowAccents() {
    const Rect window{30, 60, 1530, 960}; // 1000 x 600 points at 1.5
    const auto region = [](Edge edge, float size, float inset = 0, float radius = 12) {
        WindowRegion r;
        r.edge = edge;
        r.size = size;
        r.inset = inset;
        r.radius = radius;
        return r;
    };
    // The four edges, flush: exactly the strip, and not a pixel of the rest.
    CHECK(windowAccentRect(window, region(Edge::top, 84), 1.5F).box == Rect{30, 60, 1530, 186});
    CHECK(windowAccentRect(window, region(Edge::bottom, 84), 1.5F).box == Rect{30, 834, 1530, 960});
    CHECK(windowAccentRect(window, region(Edge::left, 220), 1.5F).box == Rect{30, 60, 360, 960});
    CHECK(windowAccentRect(window, region(Edge::right, 220), 1.5F).box == Rect{1200, 60, 1530, 960});
    // An inset moves it in from every edge it touches and keeps its depth.
    CHECK(windowAccentRect(window, region(Edge::top, 84, 8), 1.5F).box == Rect{42, 72, 1518, 198});
    CHECK(windowAccentRect(window, region(Edge::bottom, 84, 8), 1.5F).box == Rect{42, 822, 1518, 948});
    CHECK(windowAccentRect(window, region(Edge::left, 220, 8), 1.5F).box == Rect{42, 72, 372, 948});
    CHECK(windowAccentRect(window, region(Edge::right, 220, 8), 1.5F).box == Rect{1188, 72, 1518, 948});
    const auto a = windowAccentRect(window, region(Edge::top, 84, 8), 1.5F);
    CHECK(a.width == 984 && a.height == 84 && a.radius == 12);
    CHECK(windowAccentRect(window, region(Edge::top, 20, 0, 40), 1.5F).radius == 10); // half of the shorter side
    // The same window in points at every scale, and on a monitor to the left of or above the first one.
    for (const float scale : {1.0F, 1.25F, 1.5F, 2.0F, 3.0F})
        for (const auto edge : {Edge::top, Edge::left, Edge::bottom, Edge::right})
            for (const i32 at : {-2560, 0, 777}) {
                const auto px = [&](float v) { return static_cast<i32>(std::lround(v * scale)); };
                const Rect w{at, at, at + px(1000), at + px(600)};
                const auto r = windowAccentRect(w, region(edge, 100, 10), scale);
                CHECK(r.box.clip(w) == r.box && !r.empty());
                const bool bar = edge == Edge::top || edge == Edge::bottom;
                CHECK((bar ? r.box.y1 - r.box.y0 : r.box.x1 - r.box.x0) == px(100));
                CHECK(std::abs((bar ? r.width : r.height) - (bar ? 980.0F : 580.0F)) <= 1.01F / scale);
            }
    // Not on a window that is hardly more than its bar. The limits belong to it.
    const auto points = [&](float w, float h, const WindowRegion& r) { return !windowAccentRect({0, 0, static_cast<i32>(w * 1.5F), static_cast<i32>(h * 1.5F)}, r, 1.5F).empty(); };
    CHECK(points(400, 84 + 64, region(Edge::top, 84)) && !points(400, 84 + 62, region(Edge::top, 84)));
    CHECK(points(400, 84 + 16 + 64, region(Edge::top, 84, 8)) && !points(400, 84 + 16 + 62, region(Edge::top, 84, 8)));
    CHECK(points(80, 400, region(Edge::bottom, 84)) && !points(78, 400, region(Edge::bottom, 84)));
    CHECK(points(220 + 64, 400, region(Edge::left, 220)) && !points(220 + 62, 400, region(Edge::left, 220)));
    CHECK(points(400, 96, region(Edge::right, 220, 8)) && !points(400, 94, region(Edge::right, 220, 8)));
    CHECK(windowAccentRect({}, region(Edge::top, 84), 1.5F).empty() && windowAccentRect(window, region(Edge::top, 84), 0).empty());
    CHECK(windowAccentRect(window, region(Edge::top, 84), std::nanf("")).empty() && windowAccentRect(window, region(Edge::top, std::nanf("")), 1).empty());

    CHECK(!invalidReason(region(Edge::top, 84)));
    for (const float bad : {0.0F, 15.0F, 1025.0F, -84.0F, std::nanf("")})
        CHECK(invalidReason(region(Edge::top, bad)));
    CHECK(invalidReason(region(static_cast<Edge>(4), 84)) && invalidReason(region(Edge::top, 84, -1)) && invalidReason(region(Edge::top, 84, 0, 257)));

    WindowRule rule;
    CHECK(!rule.compile() && !rule.matches("firefox")); // no expression at all
    rule.match = "^(google-chrome|chromium|brave-browser|vivaldi-stable)$";
    CHECK(!rule.matches("chromium") && rule.compile());
    CHECK(rule.matches("chromium") && rule.matches("google-chrome") && !rule.matches("chromium-dev") && !rule.matches("Chromium") && !rule.matches(""));
    rule.match = "firefox"; // of all of the class
    CHECK(rule.compile() && rule.matches("firefox") && !rule.matches("firefox-nightly"));
    CHECK(!rule.matches(std::string(100'000, 'a')));
    for (const char* bad : {"(", "[a", "*", "a{2,1}"}) {
        rule.match = bad;
        CHECK(!rule.compile() && !rule.matches("a"));
    }

    { // window glass counts against the same limit, and pushes out only what is idle
        struct Backend : Pool::Backend {
            bool create(u32 w, u32 h, Pyramid& out) noexcept override { out.fine = {1, 1, w, h, {}}; return true; }
            void destroy(Pyramid&) noexcept override { ++destroyed; }
            int destroyed = 0;
        } backend;
        Pool pool(backend);
        const u64 one = Pool::cost(512, 512);
        pool.setLimit(3 * one);
        Pyramid used, idle;
        CHECK(pool.reserve(512, 512, used) == Result::ok && pool.reserve(512, 512, idle) == Result::ok);
        pool.release(idle);
        CHECK(pool.bytes() == 2 * one && pool.charge(one) && pool.bytes() == 3 * one && !backend.destroyed);
        CHECK(pool.charge(one) && backend.destroyed == 1 && pool.valid(used.lease) && pool.bytes() == 3 * one);
        pool.refund(one);
        pool.refund(one);
        CHECK(pool.bytes() == one && pool.peak() <= pool.limit());
        CHECK(!pool.charge(4 * one));
    }
}

void guests() {
    constexpr u64 mib = u64{1} << 20;
    const auto is = [](Admission a, bool fits, bool accents, bool windows) { return a.fits == fits && a.dropAccents == accents && a.dropWindows == windows; };
    // The shell: whatever windows hold gives way, only the shell itself is in its way.
    CHECK(is(admit(8 * mib, true, {32 * mib, 0, 0, 0}), true, false, false));
    CHECK(is(admit(8 * mib, true, {32 * mib, 8 * mib, 8 * mib, 8 * mib}), true, false, false)); // to the last byte
    CHECK(is(admit(9 * mib, true, {32 * mib, 8 * mib, 8 * mib, 8 * mib}), true, true, false));  // rules first
    CHECK(is(admit(20 * mib, true, {32 * mib, 8 * mib, 8 * mib, 8 * mib}), true, true, true));
    CHECK(is(admit(24 * mib, true, {32 * mib, 8 * mib, 24 * mib, 0}), true, false, true));
    CHECK(is(admit(25 * mib, true, {32 * mib, 8 * mib, 0, 0}), false, false, false));
    // A window: never at the cost of the shell or of another window, but before any rule.
    CHECK(is(admit(8 * mib, false, {32 * mib, 16 * mib, 8 * mib, 0}), true, false, false));
    CHECK(is(admit(8 * mib, false, {32 * mib, 16 * mib, 8 * mib, 1}), true, true, false));
    CHECK(is(admit(8 * mib + 1, false, {32 * mib, 16 * mib, 8 * mib, 4 * mib}), false, false, false));
    CHECK(is(admit(1, false, {32 * mib, 32 * mib, 0, 0}), false, false, false));

    const FinishBlock plain{};
    CHECK(plain.v[FinishBlock::windowCut][3] == 0);
    const auto cut = cutTo(plain, {30, 60, 300, 200}, {{30, 60, 1530, 960}, 20, 2.8F, 0.75F});
    CHECK((cut.v[FinishBlock::windowBox] == Row{750, 450, 750, 450}) && (cut.v[FinishBlock::windowCut] == Row{20, 2.8F, 0.75F, 1}));
    CHECK(cut != plain);
    { // A bar without corners of its own has those of its window, where the two meet and nowhere else
        const WindowShape window{{30, 60, 1530, 960}, 20, 2.8F};
        const auto corners = [&](Rect r, float radius, const WindowShape& w) {
            Lens l;
            l.x = static_cast<float>(r.x0), l.y = static_cast<float>(r.y0), l.w = static_cast<float>(r.x1 - r.x0), l.h = static_cast<float>(r.y1 - r.y0);
            l.radius = radius, l.power = 4;
            followWindow(l, w);
            CHECK(l.windowCorners ? l.radius == w.radius && l.power == w.power && variantFor(l) == 2 : l.radius == radius && l.power == 4 && variantFor(l) == 1);
            return l.windowCorners;
        };
        CHECK(corners({30, 60, 1530, 186}, 0, window) == 3 && corners({30, 834, 1530, 960}, 0, window) == 12);
        CHECK(corners({30, 60, 330, 960}, 0, window) == 5 && corners({1230, 60, 1530, 960}, 0, window) == 10 && corners(window.box, 0, window) == 15);
        CHECK(corners({330, 60, 1530, 186}, 0, window) == 2 && corners({330, 60, 1230, 186}, 0, window) == 0 && corners({39, 69, 1521, 186}, 0, window) == 0);
        CHECK(corners({30, 60, 1530, 186}, 18, window) == 0);                 // it has its own
        CHECK(corners({30, 60, 1530, 186}, 0, {window.box, 0, 2.8F}) == 0);   // maximized: a square window
    }
    CHECK((cutTo(plain, {100, 100, 300, 200}, {{30, 60, 1530, 960}, 20}).v[FinishBlock::windowBox] == Row{680, 410, 750, 450})); // relative to what is painted
    CHECK(cutTo(plain, {}, {{0, 0, 40, 20}, 99, 0, 3}).v[FinishBlock::windowCut] == (Row{10, 1, 1, 1}));                          // never more than there is
}

// The lighter a wallpaper the deeper its shade, and never much. A dark one has none.
void wallpaperShades() {
    const auto of = [](float v) { return wallpaperShade(wallpaperBrightness(std::array<float, 16>{v, v, v, v, v, v, v, v, v, v, v, v, v, v, v, v})); };
    CHECK(wallpaperBrightness({}) == 0 && wallpaperShade(0) == 0 && of(0.3F) == 0 && of(shadeBright) == 0);
    float last = 0;
    for (float v = shadeBright; v <= 1; v += 0.01F) {
        const float next = of(v);
        CHECK(next >= last && next - last < 0.02F && next <= shadeMost);
        CHECK(next == shadeMost || std::abs(v * (1 - next) - shadeBright) < 1e-5F); // its bright parts come down to one value
        last = next;
    }
    CHECK(last > 0.3F && wallpaperShade(std::numeric_limits<float>::quiet_NaN()) == 0 && of(7) <= shadeMost);
    const std::array lamp{0.2F, 1.0F, 0.2F, 0.2F}, sky{0.2F, 0.9F, 0.8F, 0.1F}, falling{0.9F, 0.8F, 0.7F, 0.1F};
    const std::array one{0.9F};
    CHECK(wallpaperBrightness(lamp) == 0.2F && wallpaperBrightness(sky) == 0.8F && wallpaperBrightness(falling) == 0.8F);
    CHECK(wallpaperBrightness(std::span(one)) == 0.9F);
}

} // namespace

int main() {
    validation();
    decoding();
    footprints();
    uiuiParity();
    blurRamp();
    bleedTuning();
    light();
    geometry();
    planning();
    pool();
    registry();
    palettes();
    shadows();
    rims();
    windowReveal();
    windowLeave();
    blocks();
    adaptiveTone();
    toneFades();
    tints();
    windowAccents();
    guests();
    wallpaperShades();
    return report("core");
}
