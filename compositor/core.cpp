#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized" // libstdc++ about itself, and only with a sanitizer
#include <regex>
#pragma GCC diagnostic pop

#include "core.hpp"

#include <bit>
#include <cmath>
#include <cstring>
#include <numbers>
#include <utility>

namespace lumen::glass {

bool decodeCards(const void* data, std::size_t bytes, std::vector<Card>& out) noexcept {
    out.clear();
    if (bytes % sizeof(Card) || bytes / sizeof(Card) > maxCards || (bytes && !data))
        return false;
    try {
        out.reserve(bytes / sizeof(Card));
    } catch (...) {
        return false;
    }
    const auto* source = static_cast<const unsigned char*>(data);
    for (std::size_t offset = 0; offset < bytes; offset += sizeof(Card)) {
        std::array<u32, 8> w{};
        for (std::size_t i = 0; i < w.size(); ++i) {
            std::array<unsigned char, 4> b{};
            std::memcpy(b.data(), source + offset + i * 4, 4);
            w[i] = u32{b[0]} | u32{b[1]} << 8 | u32{b[2]} << 16 | u32{b[3]} << 24;
        }
        const auto s = [&](std::size_t i) { return std::bit_cast<i32>(w[i]); };
        out.push_back({w[0], s(1), s(2), s(3), s(4), s(5), s(6), static_cast<Style>(w[7])});
    }
    return true;
}

// ---- palette -------------------------------------------------------------

float decodeSrgb(float x) noexcept {
    return x <= 0.04045F ? x / 12.92F : std::pow((x + 0.055F) / 1.055F, 2.4F);
}

bool parseHex(std::string_view text, Rgb& linear) noexcept {
    if (text.size() != 7 || text[0] != '#')
        return false;
    Rgb out{};
    for (std::size_t c = 0; c < 3; ++c) {
        int value = 0;
        for (std::size_t i = 1 + 2 * c; i < 3 + 2 * c; ++i) {
            const char ch = text[i];
            const int digit = ch >= '0' && ch <= '9' ? ch - '0'
                : ch >= 'a' && ch <= 'f'             ? ch - 'a' + 10
                : ch >= 'A' && ch <= 'F'             ? ch - 'A' + 10
                                                     : -1;
            if (digit < 0)
                return false;
            value = value * 16 + digit;
        }
        out[c] = decodeSrgb(static_cast<float>(value) / 255.0F);
    }
    linear = out;
    return true;
}

Palette defaultPalette() {
    Palette p;
    p.revision = "default";
    p.light.guard = 0.39F;
    p.dark.guard = 0.086F;
    p.light.container = {1, 1, 1};
    (void)parseHex("#141416", p.dark.container);
    p.light.rim = p.dark.rim = p.light.caustic = p.dark.caustic = {1, 1, 1};
    return p;
}

const char* invalidReason(const Palette& p) noexcept {
    if (p.revision.empty() || p.revision.size() > 64)
        return "revision must have 1 to 64 characters";
    for (const Tone* t : {&p.light, &p.dark})
        for (const Rgb* c : {&t->container, &t->rim, &t->caustic, &t->sigma})
            for (const float v : *c)
                if (!(v >= 0.0F && v <= 1.0F)) // also rejects NaN
                    return "a color or sigma lies outside [0,1]";
    // Keep the v1 palette validation ranges for existing clients.
    if (!(p.light.guard > 0.0F && p.light.guard < 0.90F))
        return "light.guard must lie in (0,0.90)";
    if (!(p.dark.guard > 0.03F && p.dark.guard < 1.0F))
        return "dark.guard must lie in (0.03,1)";
    return nullptr;
}

PaletteBook::PaletteBook() { publish(defaultPalette()); }

u64 PaletteBook::publish(Palette p) {
    if (!entries_.empty() && entries_.back().palette == p)
        return entries_.back().token;
    std::erase_if(entries_, [&](const Entry& e) { return e.palette.revision == p.revision; });
    if (entries_.size() >= 8)
        entries_.erase(entries_.begin());
    entries_.push_back({next_++, std::move(p)});
    return entries_.back().token;
}

u64 PaletteBook::find(std::string_view revision) const noexcept {
    for (const auto& e : entries_)
        if (e.palette.revision == revision)
            return e.token;
    return 0;
}

const Palette& PaletteBook::get(u64 token) const noexcept {
    for (const auto& e : entries_)
        if (e.token == token)
            return e.palette;
    return active();
}

// ---- optics --------------------------------------------------------------

namespace {
constexpr double pi = std::numbers::pi;
constexpr double mixed(double a, double b, double t) noexcept { return a + (b - a) * t; }

constexpr double shadowBlack = 0.3; // ResolvedGlass::shadowColor: black at this alpha
double highlightSpread(double m) noexcept {
    return mixed(80 * pi / 180, pi / 2, std::clamp((m - 96) / 96, 0.0, 1.0));
}

// UiUi's way along the tint amount, in two straight lines: `clear` at 0, `standard` at 0.5, `tinted` at 1.
double tinting(double clear, double standard, double tinted, double tint) noexcept {
    return mixed(standard, tint < standardTint ? clear : tinted, std::abs(2 * tint - 1));
}

} // namespace

ResolvedGlass resolveGlass(double width, double height, bool dark, double displayScale, double tint) noexcept {
    tint = validTint(tint) ? tint : standardTint;
    const double m = std::max(0.0, std::min(width, height));
    const double t = std::clamp((m - 64) / 96, 0.0, 1.0);
    ResolvedGlass g;
    g.innerRefractionAmount = -std::min(m / 2, 60.0);
    g.innerRefractionHeight = std::min(m / 4, 20.0);
    g.outerRefractionAmount = std::max(16.0, m / 4);
    g.outerRefractionHeight = std::max(16.0, m / 5);
    g.outerRefractionDistance = -1;
    g.outerRefractionOpacity = 0.6;

    // UiUi's radii, and ours is only how the wide blur gets there: crisp over the bevel and ever softer behind it. UiUi's has
    // an edge where the lens ends, and large glass looks like a frame around a picture. That holds for every tint.
    const double bevel = g.innerRefractionHeight / 20; // of a large sheet's
    g.blurFillRadius = tinting(3.5, 8, 8, tint);
    g.blurFillRimRadius = tinting(1, 1.4, 1.4, tint) * bevel;
    g.blurFillDepth = std::min(44 * bevel, m / 2);
    g.blurRadius = tinting(2.8, 5, 5, tint);
    g.blurDistance = -m / 2;
    g.blurDistance1 = -1;
    const auto atLeastRim = [&](double opacity) { return std::max(opacity, g.blurFillRimRadius / g.blurRadius); };
    g.blurOpacity0 = atLeastRim(0.8 * t);
    g.blurOpacity1 = g.blurOpacity2 = g.blurOpacity3 = atLeastRim(0.4 * t);

    // From the middle up this is UiUi's recipe. Below it ours is clearer than UiUi's, and keeps half of the wide blur: without
    // it nothing would take the text behind large glass away.
    g.blurFillDarkenOpacity = dark ? tinting(0.15, 0.9, 0.9, tint) : 0;
    g.blurFillLightenOpacity = dark ? 0 : tinting(0.2, 0.9, 0.9, tint);
    g.blurFillNormalOpacity = tinting(0.5, 0.5, 1, tint);
    g.faceWhite = dark ? 1.125 : 1.03;
    g.faceBlack = dark ? 0.125 : tinting(0.125, 0.4, 0.4, tint);
    g.faceSaturation = dark ? 1.3 : 1.2;
    g.faceFillOpacity = tinting(0, dark ? 0 : 0.2, 0.5, tint);
    g.faceFillWhite = dark ? tinting(0.125, 0, 0.125, tint) : 1;
    g.faceOpacity = 1;
    g.faceMaxLuminance = dark ? mixed(tinting(0.72, 0.6, 0.6, tint), tinting(0.72, 0.35, 0.35, tint), std::clamp((m - 64) / 40, 0.0, 1.0)) : 0.94;

    // Calm edge bleed for both light and dark glass relative to UiUi's 0.35*m / 160 pt /
    // (0.5 light, 0.8 dark) opacity so vivid wallpaper beside a window doesn't wash a tinted
    // band across the glass. Dark bleed white/saturation (0.34 / 0.26) match its compressed
    // luma range so warm backdrops stay neutral smoked glass instead of muddy yellow/brown.
    g.bleed = 0.15 * m;
    g.bleedBlurRadius = t > 0 ? std::min(g.bleed, 64.0) : 0;
    g.bleedOpacity = (dark ? 0.30 : 0.20) * t;
    g.gradientOvalization = g.bleedOpacity > 0 ? 0.5 : 0;
    g.bleedDistance = 1;
    g.bleedWhite = dark ? 0.34 : 1;
    g.bleedBlack = dark ? 0.10 : 0.9;
    g.bleedSaturation = dark ? 0.26 : 0.7;
    g.bleedDarkenBlend = dark ? 0 : 1;
    g.ringShadowWidth = 4;
    g.ringShadowBlurRadius = 5;
    g.ringShadowOffset = 8;
    g.ringShadowOpacity = 0.06;
    g.ringShadowMask = 1;
    g.shadowOpacity = mixed(0.04, dark ? 0.6 : 0.4, t);
    g.shadowRadius = mixed(4, 24, t);
    g.shadowOffset = 8;
    g.lightingAmount = 0.4;
    g.lightingSpread = dark ? 5.0 * pi / 12.0 : 106.0 * pi / 180.0;
    g.highlightSpread = highlightSpread(m);
    // withPixelLengthLighting(): a one pixel contour just outside the outline.
    const double pixel = 1 / (displayScale > 0 ? displayScale : 1);
    g.lightingHeight = pixel < 0.5 ? 1.6 * pixel : pixel;
    g.lightingOffset = -g.lightingHeight;
    g.lightingColorBias = pixel < 0.5 ? -0.3 : -0.25;
    return g;
}

ResolvedGlass interpolateGlass(const ResolvedGlass& light, const ResolvedGlass& dark, double darkMix) noexcept {
    if (!(darkMix > 0))
        return light;
    if (darkMix >= 1)
        return dark;
    using G = ResolvedGlass;
    static constexpr std::array fields{
        &G::gradientOvalization, &G::innerRefractionAmount, &G::innerRefractionHeight, &G::outerRefractionAmount,
        &G::outerRefractionHeight, &G::outerRefractionDistance, &G::outerRefractionOpacity, &G::blurRadius, &G::blurDistance,
        &G::blurDistance1, &G::blurOpacity0, &G::blurOpacity1, &G::blurOpacity2, &G::blurOpacity3, &G::blurFillRadius, &G::blurFillRimRadius, &G::blurFillDepth,
        &G::blurFillDarkenOpacity, &G::blurFillLightenOpacity, &G::blurFillNormalOpacity, &G::faceWhite, &G::faceBlack,
        &G::faceSaturation, &G::faceFillOpacity, &G::faceFillWhite, &G::faceOpacity, &G::faceMaxLuminance, &G::bleed,
        &G::bleedBlurRadius, &G::bleedOpacity, &G::bleedDistance, &G::bleedWhite, &G::bleedBlack, &G::bleedSaturation,
        &G::bleedDarkenBlend, &G::ringShadowWidth, &G::ringShadowBlurRadius, &G::ringShadowOffset, &G::ringShadowOpacity,
        &G::ringShadowMask, &G::shadowOpacity, &G::shadowRadius, &G::shadowOffset, &G::lightingAmount, &G::lightingHeight, &G::lightingSpread, &G::lightingOffset,
        &G::lightingColorBias, &G::highlightSpread, &G::aberrationAmount, &G::aberrationHeight, &G::aberrationAngle};
    static_assert(sizeof(G) == fields.size() * sizeof(double)); // a new field must fade too
    G g;
    for (const auto field : fields)
        g.*field = mixed(light.*field, dark.*field, darkMix);
    return g;
}

// GlassBackgroundRender.cpp: levels and saturation in Rec. 709 YCbCr, then a gray fill.
std::array<Row, 3> yccComposite(float white, float black, float saturation, float fillWhite, float fillAlpha) noexcept {
    using Matrix = std::array<Row, 3>;
    const auto times = [](const Matrix& a, const Matrix& b) {
        Matrix out{};
        for (std::size_t r = 0; r < 3; ++r) {
            for (std::size_t c = 0; c < 4; ++c)
                for (std::size_t k = 0; k < 3; ++k)
                    out[r][c] += a[r][k] * b[k][c];
            out[r][3] += a[r][3];
        }
        return out;
    };
    constexpr Matrix toYcc{{{0.2126F, 0.7152F, 0.0722F, 0.0F}, {-0.1146F, -0.3854F, 0.5F, 0.5F}, {0.5F, -0.4542F, -0.0458F, 0.5F}}};
    constexpr Matrix toRgb{{{1.0F, 0.0F, 1.5748F, -0.7874F}, {1.0F, -0.187324F, -0.468124F, 0.327724F}, {1.0F, 1.8556F, 0.0F, -0.9278F}}};
    const float centre = 0.5F - 0.5F * saturation;
    const Matrix transfer{{{white - black, 0, 0, black}, {0, saturation, 0, centre}, {0, 0, saturation, centre}}};
    auto m = times(toRgb, times(transfer, toYcc));
    for (auto& row : m) {
        for (auto& v : row)
            v *= 1 - fillAlpha;
        row[3] += fillWhite * fillAlpha;
    }
    return m;
}

namespace {
Direction withinReach(Direction light, double w, double h) noexcept {
    const auto nearest = [](double v, double half) { return std::clamp(v, -half, half); };
    const double x = nearest(light[0], 0.5 * w), y = nearest(light[1], 0.5 * h);
    const double dx = light[0] - x, dy = light[1] - y, distance = std::hypot(dx, dy);
    const double kept = distance > lightReach ? lightReach / distance : 1;
    return {static_cast<float>(x + dx * kept), static_cast<float>(y + dy * kept)};
}

// The one direction UiUi lights a whole card from, made for a tilting phone. Only its own
// rim (View::catchlight 0) uses it: ours is lit from where the pointer is.
Direction towards(Direction light, double w, double h) noexcept {
    const double reach = std::max(0.5 * std::max(w, h), 80.0);
    const double x = light[0] / reach - 0.22, y = light[1] / reach - 0.22, length = std::hypot(x, y);
    if (!(length > 1e-3))
        return {-std::numbers::sqrt2_v<float> / 2, -std::numbers::sqrt2_v<float> / 2};
    return {static_cast<float>(x / length), static_cast<float>(y / length)};
}
} // namespace

namespace {
// From a point to the outline of a rounded box, both relative to its center. The corner is the
// curve |x|^power + |y|^power = r^power, which leaves the circle by up to a fifth of the radius.
double outlineDistance(double x, double y, double w, double h, double r, double power) noexcept {
    x = std::abs(x) - 0.5 * w + r;
    y = std::abs(y) - 0.5 * h + r;
    if (std::min(x, y) <= 0 || r <= 0)
        return std::abs(std::max(x, y) - r);
    if (power == 2)
        return std::abs(std::hypot(x, y) - r);
    const double exp2p = 2.0 / power;
    const auto away = [&](double t) {
        const double cs = std::cos(t), sn = std::sin(t);
        const double px = power == 4 ? std::sqrt(cs) : std::pow(cs, exp2p);
        const double py = power == 4 ? std::sqrt(sn) : std::pow(sn, exp2p);
        return std::hypot(x - r * px, y - r * py);
    };
    constexpr int parts = 12;
    constexpr double step = std::numbers::pi / 2 / parts;
    int best = 0;
    for (int i = 1; i <= parts; ++i)
        best = away(i * step) < away(best * step) ? i : best;
    double from = std::max(best - 1, 0) * step, to = std::min(best + 1, parts) * step;
    for (int i = 0; i < 16; ++i) {
        const double a = from + (to - from) / 3, b = to - (to - from) / 3;
        (away(a) < away(b) ? to : from) = away(a) < away(b) ? b : a;
    }
    return away(0.5 * (from + to));
}
} // namespace

Direction pointerLight(double px, double py, double cx, double cy, double w, double h, Direction last) noexcept {
    if (!std::isfinite(px - cx) || !std::isfinite(py - cy))
        return last;
    const double x = px - cx, y = py - cy;
    const double dx = x - std::clamp(x, -0.5 * w, 0.5 * w), dy = y - std::clamp(y, -0.5 * h, 0.5 * h);
    constexpr double exact = 0.5 * lightReach, ease = 200;
    const double distance = std::hypot(dx, dy);
    const double kept = distance > exact ? (exact + (lightReach - exact) * (1 - std::exp((exact - distance) / ease))) / distance : 1;
    return {static_cast<float>(x - dx * (1 - kept)), static_cast<float>(y - dy * (1 - kept))};
}

bool turned(Direction a, Direction b) noexcept { return std::hypot(a[0] - b[0], a[1] - b[1]) > lightStep; }

Lens makeLens(const Card& c, Profile profile, u64 palette, const Mapping& m, float opacity) noexcept {
    constexpr double fixed = 1.0 / unit;
    const double scale = m.scale();
    const double w = c.w * fixed, h = c.h * fixed, r = c.r * fixed;
    Lens l;
    l.x = static_cast<float>(m.x + c.x * fixed * m.sx);
    l.y = static_cast<float>(m.y + c.y * fixed * m.sy);
    l.w = static_cast<float>(w * m.sx);
    l.h = static_cast<float>(h * m.sy);
    l.radius = std::min(static_cast<float>(r * scale), 0.5F * std::min(l.w, l.h));
    l.power = static_cast<float>(c.power * fixed);
    l.opacity = std::clamp(opacity * cardOpacity(c), 0.0F, 1.0F);
    l.style = cardStyle(c);
    l.profile = profile;
    l.paletteRevision = palette;

    // The inner bend points into the card. Outer refraction and bleed leave it,
    // and finishBlock() shortens both to what this reserves.
    const auto g = resolveGlass(l.w / scale, l.h / scale, false, scale); // no tint changes how far it goes
    const double outward = std::max(g.outerRefractionOpacity > 0 ? g.outerRefractionAmount : 0.0,
                                    g.bleedOpacity > 0 ? g.bleed : 0.0);
    if (g.shadowOpacity > 0) { // its falloff ends two radii out; light and dark differ in opacity alone
        l.shadowPx = static_cast<float>(2 * g.shadowRadius * scale);
        l.shadowDropPx = static_cast<float>(g.shadowOffset * scale);
    }
    l.bevelPx = static_cast<float>(g.innerRefractionHeight * scale);
    l.refractionPx = static_cast<float>(std::min(outward * scale, double{maxDisplacement}));
    l.dispersionPx = static_cast<float>(std::min(g.aberrationAmount * scale, double{maxDisplacement} - l.refractionPx));
    return l;
}

namespace {
i32 bounded(double v) noexcept {
    constexpr double limit = maxExtent * 2.0;
    return static_cast<i32>(std::clamp(v, -limit, limit));
}
} // namespace

// The outer contour is one pixel up to 2x and at most 1.6 px above. Its own
// fringe ends within two pixels of the outline, like the card's within one.
Rect cardBox(const Lens& l, Rect clip) noexcept {
    return Rect{bounded(std::floor(double{l.x}) - 1), bounded(std::floor(double{l.y}) - 1),
                bounded(std::ceil(double{l.x} + l.w) + 1), bounded(std::ceil(double{l.y} + l.h) + 1)}
        .clip(clip);
}

Rect paintBox(const Lens& l, Rect clip) noexcept {
    const auto card = cardBox(l, clip);
    if (card.empty() || !(l.shadowPx > 0))
        return card;
    const double side = l.shadowPx, up = side - l.shadowDropPx, down = side + l.shadowDropPx;
    const auto shadow = Rect{bounded(std::floor(l.x - side)), bounded(std::floor(l.y - up)),
                             bounded(std::ceil(double{l.x} + l.w + side)), bounded(std::ceil(double{l.y} + l.h + down))}
                            .clip(clip);
    return {std::min(card.x0, shadow.x0), std::min(card.y0, shadow.y0), std::max(card.x1, shadow.x1), std::max(card.y1, shadow.y1)};
}

i32 displacement(const Lens& l) noexcept {
    return std::clamp(static_cast<i32>(std::ceil(l.refractionPx + l.dispersionPx)), 0, maxDisplacement);
}

Footprint lensFootprint(Rect paint, i32 width, i32 height, const Lens& l) noexcept {
    const i32 d = displacement(l);
    auto f = footprint(cardBox(l, paint), width, height, d);
    if (f.paint.empty())
        return f;
    // Room for the wide blur around the farthest read. Past it the pyramid mirrors,
    // as IPR does at the edge of its capture.
    constexpr i32 support = 24;
    static_assert(support <= filterSupport);
    const auto b = f.paint;
    const i32 pad = d + support;
    f.read = f.read.clip({b.x0 - pad, b.y0 - pad, b.x1 + pad, b.y1 + pad});
    constexpr auto down = [](i32 v) { return v & ~(tileGrid - 1); };
    // A large card reads far, and past the screen there is only its mirror image: no texture for more than a strip of it.
    // Once a side already leaves the screen, snap it to the offscreen limit so scale animations reuse one tile.
    if (f.tile.x0 < 0)
        f.tile.x0 = -offscreen;
    if (f.tile.y0 < 0)
        f.tile.y0 = -offscreen;
    if (f.tile.x1 > width)
        f.tile.x1 = width + offscreen;
    if (f.tile.y1 > height)
        f.tile.y1 = height + offscreen;
    f.tile = f.tile.clip({-offscreen, -offscreen, width + offscreen, height + offscreen});
    f.tile = {down(f.tile.x0), down(f.tile.y0), down(f.tile.x1 + tileGrid - 1), down(f.tile.y1 + tileGrid - 1)};
    return f;
}

u32 variantFor(const Lens& l) noexcept { return l.windowCorners ? 2 : l.power == 0.0F ? 3 : l.power == 2.0F ? 0 : l.power == 4.0F ? 1 : 2; }

bool sameButLight(const FinishBlock& a, const FinishBlock& b) noexcept {
    auto c = b;
    for (const auto slot : {FinishBlock::directions, FinishBlock::spot})
        c.v[slot] = a.v[slot];
    return a == c;
}

// Reads the same uniforms as the shader. The light ends `catchlight.w * 16` px below the outline
// (applyBevelCatchlight) or with the key and fill lobes (evaluateKeyFillHighlight).
std::array<Rect, 4> rimRegion(const FinishBlock& b, Rect paint) noexcept {
    const auto& shape = b.v[b.shape0];
    { // The shadow around the card is not lit. This is cardBox(), a hair wider for the rounding of the block.
        const double x = double{b.v[b.frame][0]} + shape[0], y = double{b.v[b.frame][1]} + shape[1];
        paint = paint.clip({bounded(std::floor(x - shape[2] - 0.01)) - 1, bounded(std::floor(y - shape[3] - 0.01)) - 1,
                            bounded(std::ceil(x + shape[2] + 0.01)) + 1, bounded(std::ceil(y + shape[3] + 0.01)) + 1});
        if (paint.empty())
            return {};
    }
    const float scale = b.v[b.frame][3], radius = std::min(b.v[b.shape1][0], std::min(shape[2], shape[3]));
    const float reach = 1 + std::max({16 * b.v[b.catchlight][3], scale * b.v[b.keyLight][0], scale * b.v[b.diffuseLight][0]});
    // A corner is a ball of the norm `power`. The one left inside it after `reach` holds a square
    // whose corners lie radius - (radius - reach) / 2^(1 / power) from both sides.
    const float corner = radius - (radius - reach) / std::exp2(1 / std::max(b.v[b.shape1][1], 2.0F));
    const float inset = std::max(reach, radius > reach ? corner : 0.0F);
    const float cx = b.v[b.frame][0] + shape[0], cy = b.v[b.frame][1] + shape[1];
    const Rect still = Rect{bounded(std::ceil(cx - shape[2] + inset)), bounded(std::ceil(cy - shape[3] + inset)),
                            bounded(std::floor(cx + shape[2] - inset)), bounded(std::floor(cy + shape[3] - inset))}
                           .clip(paint);
    if (still.empty())
        return {paint};
    return {Rect{paint.x0, paint.y0, paint.x1, still.y0}, Rect{paint.x0, still.y1, paint.x1, paint.y1},
            Rect{paint.x0, still.y0, still.x0, still.y1}, Rect{still.x1, still.y0, paint.x1, still.y1}};
}

FinishBlock finishBlock(const Lens& l, const Palette& palette, Rect paint, Rect tile, const View& view) noexcept {
    // The committed ink decides during a theme change. Palette colours never tint the glass.
    const bool dark = l.style == Style::neutral ? !palette.isLight : l.style == Style::lightInk;
    return finishBlock(l, paint, tile, view, dark ? 1.0F : 0.0F);
}

FinishBlock finishBlock(const Lens& l, Rect paint, Rect tile, const View& view, float darkMix) noexcept {
    const float m = darkMix > 0 ? std::min(darkMix, 1.0F) : 0.0F;
    // The endpoints are returned, never computed: static glass must not move by one bit.
    const auto fade = [m](float light, float dark) { return m == 0 ? light : m == 1 ? dark : light + (dark - light) * m; };
    const auto fadeRow = [&](const Row& light, const Row& dark) {
        return Row{fade(light[0], dark[0]), fade(light[1], dark[1]), fade(light[2], dark[2]), fade(light[3], dark[3])};
    };
    const double scale = view.scale > 0 ? view.scale : 1;
    const auto recipe = [&](bool dark) { return resolveGlass(l.w / scale, l.h / scale, dark, scale, view.tint); };
    const auto g = m == 0 ? recipe(false) : m == 1 ? recipe(true) : interpolateGlass(recipe(false), recipe(true), m);
    const auto f = [](double v) { return static_cast<float>(v); };
    const auto ox = static_cast<float>(paint.x0), oy = static_cast<float>(paint.y0);
    // Gaussian sigma of a radius in points: twice the radius, here in pixels, the texels of the fine level.
    const double sigma = 2 * scale;
    const double outward = l.refractionPx / scale;

    const double w = l.w / scale, h = l.h / scale;
    const auto light = withinReach(view.light, w, h);
    const auto axis = towards(light, w, h);

    FinishBlock b;
    b.variant = variantFor(l);
    b.v[b.frame] = {ox, oy, 1.0F, f(scale)}; // 1 samples the backdrop, -1 is a plate
    b.v[b.shape0] = {l.x + 0.5F * l.w - ox, l.y + 0.5F * l.h - oy, 0.5F * l.w, 0.5F * l.h};
    b.v[b.shape1] = {l.radius, l.power, l.opacity, f(g.gradientOvalization)};
    b.v[b.sourceMap] = {static_cast<float>(paint.x0 - tile.x0), static_cast<float>(paint.y0 - tile.y0), 1.0F, 1.0F};
    b.v[b.refraction] = {f(g.innerRefractionAmount), f(g.innerRefractionHeight),
                         f(std::min(g.outerRefractionAmount, outward)), f(g.outerRefractionHeight)};
    b.v[b.outerAndBlur] = {f(g.outerRefractionDistance), 0.0F, f(g.outerRefractionOpacity), f(g.blurRadius * sigma)};
    std::array<std::pair<double, double>, 4> knots{{{g.blurDistance, g.blurOpacity0}, {g.blurDistance1, g.blurOpacity1},
                                                    {0.0, g.blurOpacity2}, {0.0, g.blurOpacity3}}};
    std::ranges::stable_sort(knots, {}, &std::pair<double, double>::first);
    for (std::size_t i = 0; i < knots.size(); ++i) {
        b.v[b.blurDistances][i] = f(knots[i].first);
        b.v[b.blurWidths][i] = f(knots[i].second);
    }
    b.v[b.blurFill] = {f(g.blurFillRadius * sigma), f(g.blurFillDarkenOpacity), f(g.blurFillLightenOpacity), f(g.blurFillNormalOpacity)};
    const auto face = yccComposite(f(g.faceWhite), f(g.faceBlack), f(g.faceSaturation), f(g.faceFillWhite), f(g.faceFillOpacity));
    const auto bleed = yccComposite(f(g.bleedWhite), f(g.bleedBlack), f(g.bleedSaturation), 0, 0);
    for (u32 i = 0; i < 3; ++i) {
        b.v[b.faceMatrix + i] = face[i];
        b.v[b.bleedMatrix + i] = bleed[i];
    }
    b.v[b.faceAndClamp] = {f(g.faceOpacity), f(g.faceMaxLuminance), 1.0F, fade(1.0F, 18.0F / 255.0F)};
    b.v[b.bleedParams] = {f(std::min(g.bleed, outward)), f(g.bleed), f(0.5 * g.bleedBlurRadius * sigma), f(g.bleedOpacity)};
    b.v[b.bleedBand] = {f(g.bleedDistance), 0.0F, f(g.bleedDarkenBlend), static_cast<float>(l.windowCorners)};
    b.v[b.dispersion] = {f(g.aberrationAmount), f(g.aberrationHeight), 0.0F, 0.0F};
    b.v[b.directions] = {f(std::cos(g.aberrationAngle)), f(std::sin(g.aberrationAngle)), axis[0], axis[1]};
    b.v[b.rimGeometry] = {f(g.lightingHeight), f(g.lightingOffset), f(std::cos(g.lightingSpread)), f(g.lightingAmount)};
    b.v[b.rimStyle] = {f(g.lightingColorBias), g.lightingOffset < 0 ? 1.0F : 0.0F, f(g.ringShadowOpacity), f(g.ringShadowMask)};
    b.v[b.ringGeometry] = {0.0F, f(-g.ringShadowOffset), f(g.ringShadowWidth), f(g.ringShadowBlurRadius)};
    // GlassLayers.cpp, applyHighlight() and makeHighlight(): two opposed white lights,
    // 1 pt high, each with a wide faint lobe 8 pt high. The bias is 1 / amount - 2.
    b.v[b.keyLight] = {1.0F, f(std::cos(g.highlightSpread)), 0.0F, 0.75F};
    b.v[b.diffuseLight] = {8.0F, f(std::cos(0.65 * g.highlightSpread)), f(1 / (0.15 * 0.5) - 2), 0.0F};
    // Ours, above UiUi's lights: the bevel catches the pointer. Opacity of white next to
    // the pointer and far from it. Bright paper hides white, so dark ink glass also gets a
    // tint around the light and a faint wide shade behind the gleam.
    const float on = view.catchlight;
    const auto white = fadeRow({1.0F, 0.10F}, {0.92F, 0.08F});
    const auto black = fadeRow({0.41F, 0.05F}, {});
    // Pixels of the display up to 1.5x, constant in points above.
    b.v[b.catchlight] = {on * white[0], on * white[1], 0.0F, f(std::max(1.0, scale / 1.5))};
    // The light stands this high over the glass. Its distance to the outline is what the
    // nearest point has, and every other point is dimmer for having more.
    const bool square = l.windowCorners && !(l.windowCorners >> ((light[0] > 0 ? 1 : 0) + (light[1] > 0 ? 2 : 0)) & 1);
    b.v[b.spot] = {light[0], light[1], f(std::clamp(1.25 * std::min(w, h), 36.0, 104.0)),
                   f(outlineDistance(light[0], light[1], w, h, square ? 0 : l.radius / scale, l.power))};
    b.v[b.contour] = {f(g.blurFillRimRadius * sigma), f(g.blurFillDepth), on * black[0], on * black[1]};
    if (l.shadowPx > 0)
        b.v[b.dropShadow] = {f(g.shadowOffset), f(g.shadowRadius), f(shadowBlack * g.shadowOpacity)};
    return b;
}

void followWindow(Lens& l, const WindowShape& w) noexcept {
    if (l.radius > 0 || !(w.radius > 0))
        return;
    const auto meet = [](double a, double b) { return std::abs(a - b) < 1; }; // pixel
    const bool left = meet(l.x, w.box.x0), right = meet(double{l.x} + l.w, w.box.x1), top = meet(l.y, w.box.y0), bottom = meet(double{l.y} + l.h, w.box.y1);
    l.windowCorners = u32{left && top} | u32{right && top} << 1 | u32{left && bottom} << 2 | u32{right && bottom} << 3;
    if (l.windowCorners) {
        l.radius = w.radius;
        l.power = std::max(w.power, 1.0F);
    }
}

FinishBlock cutTo(FinishBlock b, Rect paint, const WindowShape& w) noexcept {
    const auto f = [](double v) { return static_cast<float>(v); };
    const double hw = 0.5 * (double(w.box.x1) - w.box.x0), hh = 0.5 * (double(w.box.y1) - w.box.y0);
    b.v[b.windowBox] = {f(w.box.x0 + hw - paint.x0), f(w.box.y0 + hh - paint.y0), f(hw), f(hh)};
    b.v[b.windowCut] = {f(std::clamp(double{w.radius}, 0.0, std::max(0.0, std::min(hw, hh)))), std::max(w.power, 1.0F), std::clamp(w.light, 0.0F, 1.0F), 1.0F};
    return b;
}

FinishBlock sampledFrom(FinishBlock b, Rect paint, Rect tile) noexcept {
    b.v[b.sourceMap][0] = static_cast<float>(paint.x0 - tile.x0);
    b.v[b.sourceMap][1] = static_cast<float>(paint.y0 - tile.y0);
    return b;
}

FinishBlock plateBlock(FinishBlock b) noexcept {
    b.v[b.frame][2] = -1.0F;
    return b;
}

// ---- adaptive tone -------------------------------------------------------

float wallpaperBrightness(std::span<const float> parts) noexcept {
    float first = 0, second = 0;
    for (const float part : parts) {
        if (!(part > second))
            continue;
        second = std::min(part, std::max(first, second));
        first = std::max(first, part);
    }
    return std::min(parts.size() > 1 ? second : first, 1.0F);
}

float wallpaperShade(float brightness) noexcept {
    return brightness > shadeBright ? std::min(1 - shadeBright / brightness, shadeMost) : 0.0F;
}

AdaptiveTone::Known AdaptiveTone::first(float luma, ToneHome home) noexcept {
    luma = std::clamp(luma, 0.0F, 1.0F);
    const auto band = toneBand(home);
    return {home.light ? luma >= band.dark : luma > band.light, luma};
}

void AdaptiveTone::activate(ToneHome home, std::optional<Known> known) noexcept {
    if (active_)
        return;
    reset();
    active_ = true;
    home_ = home;
    light_ = home.light;
    if (known) { // no fade: its first frame has it
        light_ = known->light;
        luma_ = known->luma;
        resolved_ = foretold_ = true;
    }
}

void AdaptiveTone::turn(bool light, double now) noexcept {
    since_.reset();
    if (light == light_)
        return;
    from_ = darkMix(now); // from wherever an unfinished fade is
    start_ = now;
    light_ = light;
}

bool AdaptiveTone::disagrees() const noexcept {
    const auto band = toneBand(home_);
    return light_ ? luma_ < band.dark : luma_ > band.light;
}

AdaptiveTone::Change AdaptiveTone::sample(float luma, double now) noexcept {
    if (!active_ || !std::isfinite(luma))
        return Change::none;
    const float before = std::exchange(luma_, std::clamp(luma, 0.0F, 1.0F));
    // Foretold from another picture, like the empty screen a session starts with: between the thresholds that
    // would stay for good.
    if (std::exchange(foretold_, false) && std::abs(luma_ - before) > kSameBackdrop && first(luma_, home_).light != light_) {
        turn(!light_, now);
        return Change::flipped;
    }
    const bool disagrees = this->disagrees();
    if (!std::exchange(resolved_, true)) {
        if (!disagrees)
            return Change::resolved;
        turn(!light_, now);
        return Change::flipped;
    }
    if (!disagrees) {
        since_.reset();
        return Change::none;
    }
    if (!since_) {
        since_ = now;
        return Change::none;
    }
    turn(!light_, now);
    return Change::flipped;
}

AdaptiveTone::Change AdaptiveTone::settle(double now) noexcept {
    if (!since_ || now < *since_ + toneHold)
        return Change::none;
    turn(!light_, now);
    return Change::flipped;
}

AdaptiveTone::Change AdaptiveTone::follow(ToneHome home, double now) noexcept {
    if (!active_ || std::exchange(home_, home) == home)
        return Change::none;
    const bool light = resolved_ ? first(luma_, home).light : home.light;
    if (light == light_)
        return Change::none;
    turn(light, now);
    return resolved_ ? Change::flipped : Change::none; // else the first sample tells
}

u32 AdaptiveTone::fixed(float luma) noexcept { return static_cast<u32>(std::lround(luma * 1000.0F)); }

float AdaptiveTone::darkMix(double now) const noexcept {
    const double left = 1 - std::max(now - start_, 0.0) / toneFade;
    if (!(left > 0))
        return target();
    return static_cast<float>(mixed(from_, target(), 1 - left * left * left));
}

std::optional<double> AdaptiveTone::deadline() const noexcept {
    return since_ ? std::optional{*since_ + toneHold} : std::nullopt;
}

std::optional<float> surfaceLuma(std::span<const LumaPart> parts) noexcept {
    double sum = 0, area = 0;
    for (const auto& p : parts) {
        sum += double{p.luma} * static_cast<double>(p.area);
        area += static_cast<double>(p.area);
    }
    return area > 0 ? std::optional{static_cast<float>(sum / area)} : std::nullopt;
}

// ---- window accents ------------------------------------------------------

// The class comes from the application, and std::regex recurses with the length of what it reads.
constexpr std::size_t longestClass = 256, longestPattern = 512;

struct WindowRule::Expression {
    std::regex regex;
};

bool WindowRule::compile() noexcept try {
    expression_.reset();
    if (match.empty() || match.size() > longestPattern)
        return false;
    expression_ = std::make_shared<const Expression>(std::regex{match, std::regex::ECMAScript | std::regex::optimize});
    return true;
} catch (...) {
    return false;
}

bool WindowRule::matches(std::string_view windowClass) const noexcept try {
    return expression_ && !windowClass.empty() && windowClass.size() <= longestClass && std::regex_match(windowClass.begin(), windowClass.end(), expression_->regex);
} catch (...) {
    return false; // too complex for this class
}

const char* invalidReason(const WindowRegion& r) noexcept {
    const auto within = [](float v, float low, float high) { return v >= low && v <= high; }; // no NaN is
    if (r.edge > Edge::right)
        return "edge must be \"top\", \"left\", \"bottom\" or \"right\"";
    if (!within(r.size, 16, 1024))
        return "size must lie in 16..1024";
    if (!within(r.inset, 0, 128))
        return "inset must lie in 0..128";
    if (!within(r.radius, 0, 256))
        return "radius must lie in 0..256";
    if (r.profile > Profile::focusedSheet)
        return "profile must be \"clear_liquid\", \"balanced_optical\" or \"focused_sheet\"";
    if (r.mode > AccentMode::alpha)
        return "mode must be \"chroma_key\" or \"alpha\"";
    if (!within(r.tolerance, 0.005F, 0.5F))
        return "tolerance must lie in 0.005..0.5";
    if (!within(r.strength, 0, 1))
        return "strength must lie in 0..1";
    return nullptr;
}

AccentRect windowAccentRect(Rect window, const WindowRegion& reg, float scale) noexcept {
    if (!(scale > 0) || window.empty() || invalidReason(reg))
        return {};
    const bool across = reg.edge == Edge::top || reg.edge == Edge::bottom; // a bar, not a sidebar
    const double width = (double(window.x1) - window.x0) / scale, height = (double(window.y1) - window.y0) / scale;
    if ((across ? height : width) < double{reg.size} + 2 * double{reg.inset} + accentRest || (across ? width : height) < 2 * double{reg.inset} + accentAcross)
        return {};
    const auto px = [scale](float points) { return static_cast<i32>(std::lround(double{points} * scale)); };
    const i32 inset = px(reg.inset), depth = px(reg.size);
    Rect b{window.x0 + inset, window.y0 + inset, window.x1 - inset, window.y1 - inset};
    switch (reg.edge) {
        case Edge::top: b.y1 = b.y0 + depth; break;
        case Edge::bottom: b.y0 = b.y1 - depth; break;
        case Edge::left: b.x1 = b.x0 + depth; break;
        case Edge::right: b.x0 = b.x1 - depth; break;
    }
    AccentRect out{b, static_cast<float>(b.x1 - b.x0) / scale, static_cast<float>(b.y1 - b.y0) / scale, 0};
    out.radius = std::min(reg.radius, 0.5F * std::min(out.width, out.height));
    return out;
}

// ---- ownership -----------------------------------------------------------

void Registry::add(Surface s) { records_.try_emplace(s.generation); }

Result Registry::check(const Replacement& msg) const noexcept {
    const auto it = records_.find(msg.owner.generation);
    if (it == records_.end())
        return Result::unavailable;
    return validate(msg, it->second.lastSerial);
}

void Registry::accept(Surface s, u64 serial) noexcept {
    if (const auto it = records_.find(s.generation); it != records_.end())
        it->second.lastSerial = std::max(it->second.lastSerial, serial);
}

Result Registry::stage(const Replacement& msg, u64 marker) noexcept {
    if (const auto result = check(msg); result != Result::ok)
        return result;
    auto& record = records_.find(msg.owner.generation)->second;
    if (record.staged.size() >= maxStaged)
        return Result::overBudget;
    try {
        record.staged.push_back({marker, msg.serial, msg.paletteRevision, msg.phase, msg.surfaceWidth, msg.surfaceHeight,
                                 {msg.cards.begin(), msg.cards.end()}, {msg.profiles.begin(), msg.profiles.end()}});
    } catch (...) {
        return Result::unavailable;
    }
    record.lastSerial = msg.serial;
    return Result::ok;
}

Result Registry::apply(Surface s, u64 marker, i32 width, i32 height) noexcept {
    const auto it = records_.find(s.generation);
    if (it == records_.end())
        return Result::unavailable;
    auto& record = it->second;
    const auto found = std::ranges::find(record.staged, marker, &Snapshot::marker);
    if (found == record.staged.end())
        return Result::stale;
    Snapshot next = std::move(*found);
    record.staged.erase(record.staged.begin(), found + 1); // older ones were superseded
    if (next.phase == Phase::clear) {
        record.active = {};
        record.isActive = false;
        return Result::ok;
    }
    if (next.width != width || next.height != height)
        return Result::invalid; // the last good snapshot stays with the caller to judge
    if (next.phase == Phase::activate) {
        record.active = std::move(next);
        record.isActive = true;
    }
    return Result::ok;
}

void Registry::drop(Surface s, u64 marker) noexcept {
    if (const auto it = records_.find(s.generation); it != records_.end())
        std::erase_if(it->second.staged, [&](const Snapshot& x) { return x.marker == marker; });
}

void Registry::unmap(Surface s) noexcept {
    if (const auto it = records_.find(s.generation); it != records_.end()) {
        it->second.staged.clear();
        it->second.active = {};
        it->second.isActive = false;
    }
}

void Registry::destroy(Surface s) noexcept { records_.erase(s.generation); }

Replacement Registry::active(Surface s) const noexcept {
    const auto it = records_.find(s.generation);
    if (it == records_.end() || !it->second.isActive)
        return {};
    const auto& a = it->second.active;
    return {s, a.serial, a.phase, a.width, a.height, a.cards, a.profiles, a.palette};
}

std::size_t Registry::staged(Surface s) const noexcept {
    const auto it = records_.find(s.generation);
    return it == records_.end() ? 0 : it->second.staged.size();
}

// ---- FBO ledger ----------------------------------------------------------

bool Pool::evictOne(bool idleOnly) noexcept {
    std::size_t best = slots_.size();
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        const auto& s = slots_[i];
        if (s.lease && (idleOnly || s.frame == frame_))
            continue;
        // idle before leased, then the least recently used
        if (best == slots_.size() || (!s.lease && slots_[best].lease) ||
            (!s.lease == !slots_[best].lease && s.used < slots_[best].used))
            best = i;
    }
    if (best == slots_.size())
        return false;
    evictions_ += slots_[best].lease != 0;
    drop(best);
    return true;
}

Result Pool::reserve(u32 width, u32 height, Pyramid& out, bool layer) noexcept {
    out = {};
    if (!width || !height || width % 4 || height % 4 || width > 2U * maxExtent || height > 2U * maxExtent)
        return Result::invalid;
    const u64 need = cost(width, height) << layer;
    if (need > limit_)
        return Result::overBudget;
    auto slot = std::ranges::find_if(slots_, [&](const Slot& s) { return !s.lease && s.width == width && s.height == height && s.levels.layer == layer; });
    if (slot == slots_.end()) {
        while (bytes_ + need > limit_)
            if (!evictOne(false))
                return Result::overBudget;
        Slot fresh;
        fresh.width = width;
        fresh.height = height;
        fresh.levels.layer = layer;
        try {
            slots_.reserve(slots_.size() + 1);
        } catch (...) {
            return Result::unavailable;
        }
        if (!backend_.create(width, height, fresh.levels)) {
            backend_.destroy(fresh.levels);
            return Result::unavailable;
        }
        ++allocations_;
        bytes_ += need;
        peak_ = std::max(peak_, bytes_);
        slots_.push_back(fresh);
        slot = slots_.end() - 1;
    }
    slot->lease = slot->levels.lease = nextLease_++;
    slot->used = ++clock_;
    slot->frame = frame_;
    out = slot->levels;
    return Result::ok;
}

void Pool::release(Pyramid& levels) noexcept {
    if (levels.lease)
        for (auto& s : slots_)
            if (s.lease == levels.lease) {
                s.lease = s.levels.lease = 0;
                s.used = ++clock_;
                s.frame = frame_;
            }
    levels = {};
    // Idle slots are the swap targets of the next rebuild. They stay within the
    // steady budget here and age out in beginFrame().
    while (bytes_ > std::min(limit_, poolSteady))
        if (!evictOne(true))
            break;
}

void Pool::beginFrame() noexcept {
    ++frame_;
    for (std::size_t i = slots_.size(); i-- > 0;) {
        const u64 maxIdle = slots_[i].levels.layer ? idleLayerFrames : idleFrames;
        if (!slots_[i].lease && frame_ - slots_[i].frame > maxIdle)
            drop(i);
    }
}

void Pool::drop(std::size_t i) noexcept {
    bytes_ -= cost(slots_[i].width, slots_[i].height) << slots_[i].levels.layer;
    backend_.destroy(slots_[i].levels);
    slots_.erase(slots_.begin() + static_cast<std::ptrdiff_t>(i));
}

bool Pool::valid(u64 lease) const noexcept {
    return lease && std::ranges::any_of(slots_, [&](const Slot& s) { return s.lease == lease; });
}

void Pool::pin(u64 lease) noexcept {
    for (auto& s : slots_)
        if (lease && s.lease == lease) {
            s.frame = frame_;
            s.used = ++clock_;
        }
}

void Pool::setLimit(u64 bytes) noexcept {
    limit_ = std::min(bytes, poolHardLimit);
    while (bytes_ > limit_)
        if (!evictOne(false))
            break;
}

bool Pool::charge(u64 bytes) noexcept {
    while (bytes_ + bytes > limit_)
        if (!evictOne(true))
            return false;
    bytes_ += bytes;
    charged_ += bytes;
    peak_ = std::max(peak_, bytes_);
    return true;
}

void Pool::refund(u64 bytes) noexcept { // what forget() dropped is not there to come back
    bytes = std::min(bytes, charged_);
    bytes_ -= bytes;
    charged_ -= bytes;
}

void Pool::trim() noexcept {
    while (evictOne(true)) {}
}

void Pool::clear() noexcept {
    for (auto& s : slots_)
        backend_.destroy(s.levels);
    slots_.clear();
    bytes_ = charged_;
}

void Pool::forget() noexcept {
    slots_.clear();
    bytes_ = charged_ = 0;
}

std::size_t Pool::leases() const noexcept {
    return static_cast<std::size_t>(std::ranges::count_if(slots_, [](const Slot& s) { return s.lease != 0; }));
}

const char* invalidReason(const OptionsV1& o) noexcept {
    if (o.bytes != sizeof(OptionsV1) || o.reserved)
        return "unsupported options version";
    if (o.enabled > 1)
        return "enabled must be a boolean";
    if (o.budgetMiB < 1 || o.budgetMiB > poolHardLimit >> 20)
        return "budgetMiB must lie in 1..128";
    return nullptr;
}

} // namespace lumen::glass
