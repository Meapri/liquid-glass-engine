#include "../core.hpp"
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
        CHECK(bytes >= f.texels() * 4 && bytes <= f.texels() * 4 + f.tile.area() / 11); // the mips add a third of the quarter level
    }
    CHECK(footprint({0, 0, 9, 9}, 100, 100, 65).tile.empty());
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
                    CHECK(f.read.x0 <= paint.x0 - d - 24 && f.read.y1 >= paint.y1 + d + 24);
                    CHECK(f.tile.x0 <= f.read.x0 && f.tile.y0 <= f.read.y0 && f.tile.x1 >= f.read.x1 && f.tile.y1 >= f.read.y1);
                    for (const i32 v : {f.tile.x0, f.tile.y0, f.tile.x1, f.tile.y1})
                        CHECK(v % tileGrid == 0);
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

// The recipe and its uniforms are the originals', number by number. Only balancedOptical departs:
// both of its blur radii are 0.7 of UiUi's, and light glass carries 6 % white in place of 20 %.
void uiuiParity() {
    double worst = 0;
    for (const auto& g : golden) {
        const auto side = static_cast<int>(g.side);
        const auto l = makeLens(card(1, 0, 0, side * 3 / 2, side, 5, 4, g.dark ? Style::lightInk : Style::darkInk),
                                static_cast<Profile>(g.profile), 0, {0, 0, g.scale, g.scale}, 1);
        // Outward reads are cut to the reserved margin, everything else is untouched.
        const float outward = l.refractionPx / g.scale;
        const auto b = finishBlock(l, defaultPalette(), {0, 0, 1, 1}, {}, {g.scale});
        const auto same = [&](u32 slot, const float (&want)[4], std::array<bool, 4> skip = {}) {
            for (std::size_t i = 0; i < 4; ++i)
                if (!skip[i]) {
                    const double e = std::abs(double{b.v[slot][i]} - want[i]);
                    worst = std::max(worst, e);
                    if (e > 2e-4)
                        std::printf("  profile %d dark %d scale %g side %g slot %u[%zu]: %g, UiUi %g\n", g.profile, g.dark, double{g.scale}, double{g.side}, slot, i,
                                    double{b.v[slot][i]}, double{want[i]});
                    CHECK(e <= 2e-4);
                }
        };
        const auto cut = [&](float v) { return std::min(v, outward); };
        const float refraction[4]{g.p[0][0], g.p[0][1], cut(g.p[0][2]), g.p[0][3]};
        const float bleed[4]{cut(g.p[12][0]), g.p[12][1], g.p[12][2], g.p[12][3]};
        same(b.refraction, refraction);
        const bool regular = static_cast<Profile>(g.profile) == Profile::balancedOptical;
        const float soft = regular ? 0.7F : 1.0F;
        const float outer[4]{g.p[1][0], g.p[1][1], g.p[1][2], soft * g.p[1][3]};
        const float fill[4]{soft * g.p[4][0], g.p[4][1], g.p[4][2], g.p[4][3]};
        same(b.outerAndBlur, outer);
        same(b.blurDistances, g.p[2]);
        same(b.blurWidths, g.p[3]);
        same(b.blurFill, fill);
        for (u32 i = 0; i < 3; ++i) {
            float face[4];
            for (std::size_t k = 0; k < 4; ++k)
                face[k] = regular && !g.dark ? (g.p[5 + i][k] - (k == 3) * 0.2F) / 0.8F * 0.94F + (k == 3) * 0.06F : g.p[5 + i][k];
            same(b.faceMatrix + i, face);
            same(b.bleedMatrix + i, g.p[9 + i]);
        }
        same(b.faceAndClamp, g.p[8], {false, false, true, true}); // ours: blur base, plate
        same(b.bleedParams, bleed);
        same(b.bleedBand, g.p[13]);
        same(b.rimGeometry, g.p[15]);
        same(b.ringGeometry, g.p[17]);
        const float rim[4]{g.p[16][0], g.p[16][1], g.p[18][0], g.p[18][1]};
        same(b.rimStyle, rim);
        CHECK(std::abs(b.v[b.shape1][3] - g.ovalization) < 1e-6F);
        // The softer blur no longer hides a quarter scale capture: IPR's rule gives one half at every size.
        const float capture = regular ? 0.5F : g.capture;
        CHECK(std::abs(b.v[b.faceAndClamp][2] - 0.25F / (capture * capture)) < 1e-6F);
        CHECK(std::abs(b.v[b.keyLight][1] - std::cos(g.spread)) < 1e-6F);
    }
    std::printf("  %zu UiUi recipes, worst parameter error %.1e\n", std::size(golden), worst);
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
    CHECK(paintBox(l, {0, 0, 1920, 1200}) == Rect{44, 89, 196, 151});
    CHECK(paintBox(l, {0, 0, 100, 100}) == Rect{44, 89, 100, 100});
    CHECK(variantFor(l) == 0);
    CHECK(variantFor(makeLens(card(1, 0, 0, 200, 200, 22), Profile::balancedOptical, 0, {}, 1)) == 1);
    CHECK(variantFor(makeLens(card(1, 0, 0, 200, 42, 14, 3), Profile::balancedOptical, 0, {}, 1)) == 2);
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
    int live = 0, halves = 0, quarters = 0;
    bool failCreate = false, failQuarter = false, refill = false;
    bool refillable(const SampleKey&, const Pyramid& p) const noexcept override { return refill && pool.valid(p.lease); }
    bool create(u32 w, u32 h, Pyramid& p) noexcept override {
        if (failCreate)
            return false;
        p.half = {++names, ++names, w / 2, h / 2};
        p.quarter = {++names, ++names, w / 4, h / 4};
        ++live;
        return true;
    }
    void destroy(Pyramid& p) noexcept override { live -= p.half.fbo != 0; p = {}; }
    Result reserve(const SampleKey& k, Pyramid& p) noexcept override {
        return pool.reserve(u32(k.tile.x1 - k.tile.x0), u32(k.tile.y1 - k.tile.y0), p);
    }
    Result downHalf(const Target&, const SampleKey&, const Level&) noexcept override { ++halves; return Result::ok; }
    Result downQuarter(const Level&, const Level&) noexcept override { ++quarters; return failQuarter ? Result::unavailable : Result::ok; }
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
    CHECK(fill(gpu, entry, key, {0, 0, 0, 0, partial, {}}) == Result::unavailable && gpu.halves == 0 && entry.dirty);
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
    gpu.failQuarter = true;
    CHECK(fill(gpu, entry, key, {0, 0, 0, 0, all, {}}) != Result::ok && entry.dirty && entry.levels.lease == before);
    gpu.failQuarter = false;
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
        gpu.failQuarter = true;
        CHECK(fill(gpu, entry, key, {0, 0, 0, 0, all, {}}) != Result::ok && entry.levels.lease == lease && entry.dirty);
        CHECK(fill(gpu, entry, key, {0, 0, 0, 0, partial, {}}) == Result::unavailable);
        gpu.failQuarter = gpu.refill = false;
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
    CHECK(p.limit() == 32ULL << 20);
    p.setLimit(1ULL << 40);
    CHECK(p.limit() == 32ULL << 20); // hard ceiling
    std::vector<Pyramid> held(40);
    for (auto& h : held) { // 1024x1024 tiles: 4/3 MiB each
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
    p.setLimit(2ULL << 20);
    p.beginFrame();
    p.setLimit(2ULL << 20);
    CHECK(p.bytes() <= 2ULL << 20);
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
            const int x = pick(paint.x0, paint.x1 - 1), y = pick(paint.y0, paint.y1 - 1);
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

void blocks() {
    const auto palette = defaultPalette();
    auto l = makeLens(card(1, 100, 100, 300, 200, 22), Profile::balancedOptical, 0, {}, 1);
    const auto f = lensFootprint(paintBox(l, {0, 0, 1920, 1200}), 1920, 1200, l);
    const auto day = finishBlock(l, palette, f.paint, f.tile, {});
    l.style = Style::lightInk;
    const auto night = finishBlock(l, palette, f.paint, f.tile, {});
    CHECK(day.v[day.faceAndClamp][1] == 0.94F && night.v[day.faceAndClamp][1] == 0.35F); // by ink, not by palette mode
    // The boost of light glass: nothing of it reaches dark glass, nor UiUi's own look.
    CHECK(day.v[day.vibrance] == Row{1.22F} && night.v[night.vibrance] == Row{});
    l.style = Style::darkInk;
    CHECK(finishBlock(l, palette, f.paint, f.tile, {1, restingLight, 0}).v[day.vibrance] == Row{});
    l.style = Style::lightInk;
    CHECK(day.v[day.frame][2] == 1 && plateBlock(day).v[day.frame][2] == -1);
    CHECK(tintAmount(Profile::clearLiquid) == 0.5 && tintAmount(Profile::balancedOptical) == 0.5 && tintAmount(Profile::focusedSheet) == 0.72);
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
    o.budgetMiB = 33;
    CHECK(invalidReason(o));
}

} // namespace

int main() {
    validation();
    decoding();
    footprints();
    uiuiParity();
    light();
    geometry();
    planning();
    pool();
    registry();
    palettes();
    rims();
    blocks();
    return report("core");
}
