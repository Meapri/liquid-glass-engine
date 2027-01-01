// Runs the real pipeline on a surfaceless GLES 3.2 context.
#include "../gl.hpp"
#include "../shaders.hpp"
#include "check.hpp"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>

#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <numbers>
#include <sstream>
#include <thread>
#include <tuple>

using namespace lumen::glass;
using Pixel = std::array<unsigned char, 4>;

namespace {

constexpr i32 W = 640, H = 400;

struct Canvas { // stands in for the compositor's work buffer
    u32 texture{}, fbo{};
    explicit Canvas(const std::function<Pixel(int, int)>& f, GLenum format = GL_RGBA8) {
        std::vector<Pixel> pixels(W * H);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                pixels[static_cast<std::size_t>(y * W + x)] = f(x, y);
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        if (format == GL_RGB8) {
            std::vector<std::array<unsigned char, 3>> opaque;
            for (const auto& p : pixels)
                opaque.push_back({p[0], p[1], p[2]});
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, W, H, 0, GL_RGB, GL_UNSIGNED_BYTE, opaque.data());
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        } else {
            glTexStorage2D(GL_TEXTURE_2D, 1, format, W, H);
            if (format == GL_RGBA8)
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        }
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    }
    ~Canvas() { glDeleteFramebuffers(1, &fbo); glDeleteTextures(1, &texture); }
    GLint alphaBits() const {
        GLint bits = -1;
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_ALPHA_SIZE, &bits);
        return bits;
    }
    std::vector<Pixel> read() const {
        std::vector<Pixel> out(W * H);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, out.data());
        return out;
    }
};
const Pixel& at(const std::vector<Pixel>& p, int x, int y) { return p[static_cast<std::size_t>(y * W + x)]; }
double luma(const Pixel& p) {
    return 0.2126 * decodeSrgb(p[0] / 255.0F) + 0.7152 * decodeSrgb(p[1] / 255.0F) + 0.0722 * decodeSrgb(p[2] / 255.0F);
}

const Rect cardPx{120, 100, 520, 300};
const std::vector<Rect> everything{{0, 0, W, H}};

// `scale` pixels per point, in place: the recipe sees a card of cardPx / scale points.
Island island(Style style, Profile profile, float power = 4, float radius = 33, float scale = 1, Rect at = cardPx) {
    Island i;
    const auto fixed = [&](double px) { return static_cast<i32>(std::lround(px / scale * unit)); };
    const Card c{1, fixed(at.x0), fixed(at.y0), fixed(at.x1 - at.x0), fixed(at.y1 - at.y0), fixed(radius), static_cast<i32>(power * unit), style};
    i.lens = makeLens(c, profile, 0, {0, 0, scale, scale}, 1);
    i.paint = paintBox(i.lens, {0, 0, W, H});
    const auto f = lensFootprint(i.paint, W, H, i.lens);
    i.key = {{1}, 1, 1, 1, 1, 1, f.tile, f.read};
    return i;
}

Island withoutShadow(Island i) {
    i.lens.shadowPx = i.lens.shadowDropPx = 0;
    i.paint = cardBox(i.lens, i.paint);
    return i;
}

std::vector<Pixel> render(GlesPipeline& gl, const Island& i, const std::function<Pixel(int, int)>& backdrop, bool plate = false) {
    Canvas canvas(backdrop);
    const Target target{canvas.fbo, canvas.texture, W, H, everything, everything};
    CacheEntry entry;
    CHECK(gl.prepare(variantFor(i.lens)));
    if (!gl.error().empty())
        std::printf("  %s\n", gl.error().c_str());
    {
        StateGuard guard;
        if (!plate)
            CHECK(fill(gl, entry, i.key, target) == Result::ok);
        CHECK(gl.finish(target, i, entry.levels) == Result::ok);
        gl.release(entry.levels);
    }
    return canvas.read();
}

Pixel noisy(int x, int y) { // high contrast text-like pattern over saturated stripes
    const int s = (x / 24) % 5;
    const std::array<Pixel, 5> c{{{255, 0, 60, 255}, {0, 220, 90, 255}, {20, 60, 255, 255}, {255, 255, 255, 255}, {0, 0, 0, 255}}};
    return (x * 7 + y * 13) % 11 < 3 ? Pixel{255, 255, 255, 255} : c[static_cast<std::size_t>(s)];
}

// What ink can rely on: black is 70 % over light glass, and adaptive glass turns before the backdrop gets too dark for it, or too bright
// for the white on dark glass.
void contrast(GlesPipeline& gl, double tint) {
    gl.view.tint = tint;
    const auto ratio = [](double a, double b) { return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05); };
    for (const bool isLight : {true, false}) {
        const auto isl = island(isLight ? Style::darkInk : Style::lightInk, Profile::balancedOptical);
        const auto band = toneBand(false);
        const auto least = [&](const std::function<Pixel(int, int)>& backdrop) {
            const auto out = render(gl, isl, backdrop);
            double low = 99;
            for (int y = cardPx.y0 + 30; y < cardPx.y1 - 30; ++y)
                for (int x = cardPx.x0 + 30; x < cardPx.x1 - 30; ++x) {
                    const auto face = at(out, x, y);
                    const auto inked = [&](std::size_t c) { return static_cast<unsigned char>(std::lround(0.3 * face[c])); };
                    low = std::min(low, ratio(luma(face), isLight ? luma({inked(0), inked(1), inked(2), 255}) : 1));
                }
            return low;
        };
        const auto gray = [&](float v) { return least([v](int, int) { const auto g = static_cast<unsigned char>(std::lround(255 * v)); return Pixel{g, g, g, 255}; }); };
        const double home = gray(isLight ? 1 : 0), end = gray(isLight ? band.dark : band.light), wrong = gray(isLight ? 0 : 1), busy = least(noisy);
        std::printf("  tint %.1f, ink contrast, %s: %.1f at home, %.1f where the tone turns, %.1f on the wrong end, %.1f on stripes\n", tint, isLight ? "light" : "dark", home, end, wrong, busy);
        // Clear glass shows what is behind it, and that costs contrast at the white-ink-preferring 0.75 flip point.
        CHECK(home >= 7 && end >= (tint < standardTint ? (isLight ? 4.4 : 2.0) : 5) && wrong >= (tint < standardTint ? 1.2 : 4) && busy >= (tint < standardTint ? 1.4 : 5));
    }
    gl.view = {};
}

void edges(GlesPipeline& gl) {
    // Poison outside the declared source window. None of it may arrive.
    for (const auto profile : {Profile::clearLiquid, Profile::balancedOptical, Profile::focusedSheet}) {
        const auto i = island(Style::neutral, profile);
        const auto r = i.key.read;
        const auto clean = render(gl, i, [](int, int) { return Pixel{128, 128, 128, 255}; });
        const auto poisoned = render(gl, i, [&](int x, int y) {
            return x < r.x0 || y < r.y0 || x >= r.x1 || y >= r.y1 ? Pixel{255, 0, 255, 0} : Pixel{128, 128, 128, 255};
        });
        bool same = true, outside = true, opaque = true, gray = true;
        int step = 0;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const bool in = x >= i.paint.x0 && y >= i.paint.y0 && x < i.paint.x1 && y < i.paint.y1;
                const auto& p = at(clean, x, y);
                same = same && (!in || p == at(poisoned, x, y));
                outside = outside && (in || p == Pixel{128, 128, 128, 255});
                opaque = opaque && p[3] == 255;
                gray = gray && std::abs(p[0] - p[1]) <= 1 && std::abs(p[1] - p[2]) <= 1;
                if (x > cardPx.x0 + 12 && y > cardPx.y0 + 12 && x < cardPx.x1 - 12 && y < cardPx.y1 - 12)
                    step = std::max(step, std::abs(p[1] - at(clean, x - 1, y)[1]));
            }
        CHECK(same);
        CHECK(outside);
        CHECK(opaque);
        CHECK(gray);      // colorless: gray in, gray out, rim and prism included
        CHECK(step <= 1); // one continuous sheet, no inner seam
    }
    // The plate samples nothing and stays readable.
    const auto plate = render(gl, island(Style::darkInk, Profile::balancedOptical), noisy, true);
    CHECK(at(plate, 320, 200) == at(plate, 260, 200) && luma(at(plate, 320, 200)) > 0.8);
    // Zero radius, full radius and a card cut by the screen edge.
    for (const auto& [power, radius] : {std::pair{4.0F, 0.0F}, {2.0F, 100.0F}, {4.0F, 100.0F}, {5.5F, 60.0F}, {2.0F, 0.4F}, {0.0F, 20.0F}, {0.0F, 26.0F}}) {
        const auto out = render(gl, withoutShadow(island(Style::neutral, Profile::balancedOptical, power, radius)), [](int, int) { return Pixel{200, 90, 40, 255}; });
        CHECK(at(out, 320, 200)[3] == 255 && at(out, 320, 200)[0] > 100);
        CHECK((at(out, 121, 101) == Pixel{200, 90, 40, 255}) == (radius > 1));
    }
    const auto cut = render(gl, island(Style::neutral, Profile::balancedOptical, 4, 20, 1, {-60, 250, 300, 460}), [](int, int) { return Pixel{128, 128, 128, 255}; });
    CHECK(std::abs(at(cut, 0, 399)[1] - at(cut, 120, 350)[1]) <= 2); // mirrored, never black
}

// Text drowns in the glass, and a gray scene stays gray in it: UiUi has no prism on cards.
void frost(GlesPipeline& gl) {
    for (const auto profile : {Profile::balancedOptical, Profile::focusedSheet}) {
        const auto i = island(Style::darkInk, profile);
        const auto strokes = render(gl, i, [](int x, int) { return x / 3 % 2 ? Pixel{255, 255, 255, 255} : Pixel{0, 0, 0, 255}; });
        double low = 1, high = 0;
        for (int x = 300; x < 340; ++x) {
            low = std::min(low, luma(at(strokes, x, 200)));
            high = std::max(high, luma(at(strokes, x, 200)));
        }
        CHECK(high - low < 0.02);
    }
    // A bar is small: hardly any blur at its edge, where a split would be plain to see.
    const auto bar = island(Style::darkInk, Profile::balancedOptical, 4, 16, 1.5F, {40, 150, 600, 213});
    const auto out = render(gl, bar, [](int x, int) { return x < 320 ? Pixel{0, 0, 0, 255} : Pixel{255, 255, 255, 255}; });
    const auto split = [&](int y) {
        int most = 0;
        for (int x = 300; x < 340; ++x)
            most = std::max(most, std::abs(at(out, x, y)[0] - at(out, x, y)[2]));
        return most;
    };
    std::printf("  black and white through a bar: red and blue %d/255 apart in the rim, %d inside\n", split(152), split(181));
    CHECK(split(152) <= 1 && split(181) <= 1);
}

// The pointer walks round a card: the light follows on the near side alone, no pyramid is built, and rest is reproducible.
void pointerOrbit(GlesPipeline& gl) {
    const auto i = island(Style::lightInk, Profile::balancedOptical, 2, 60);
    CHECK(gl.prepare(variantFor(i.lens)));
    const auto black = [](int, int) { return Pixel{0, 0, 0, 255}; };
    CacheEntry entry;
    {
        Canvas canvas(black);
        StateGuard guard;
        CHECK(fill(gl, entry, i.key, {canvas.fbo, canvas.texture, W, H, everything, everything}) == Result::ok);
    }
    const u64 d1 = gl.counters.d1, d2 = gl.counters.d2;
    const auto lit = [&](Direction light) {
        Canvas canvas(black);
        {
            StateGuard guard;
            gl.view.light = light;
            CHECK(gl.finish({canvas.fbo, canvas.texture, W, H, everything, everything}, i, entry.levels) == Result::ok);
        }
        return canvas.read();
    };
    const auto rest = lit(restingLight);
    constexpr double q = 0.70710678;
    // brightest pixel near the middle of each corner arc, over the flat face
    const auto corner = [&](const std::vector<Pixel>& out, int k) {
        const double sx = k == 0 || k == 3 ? -1 : 1, sy = k < 2 ? -1 : 1;
        double best = 0;
        const int cx = static_cast<int>(320 + sx * (140 + 59 * q)), cy = static_cast<int>(200 + sy * (40 + 59 * q));
        for (int k = 0; k < 25; ++k) // the rim is thinner than two pixels: no single one holds it
            best = std::max(best, luma(at(out, cx + k % 5 - 2, cy + k / 5 - 2)));
        return best - luma(at(out, 320, 200));
    };
    const char* names[]{"TL", "TR", "BR", "BL"};
    for (int k = 0; k < 4; ++k) {
        const double px = k == 0 || k == 3 ? 112 : W - 112, py = k < 2 ? 92 : H - 92; // 8 px off the card's box
        const auto light = pointerLight(px, py, 320, 200, 400, 200, restingLight);
        const auto out = lit(light);
        const double at0 = corner(out, k), across = corner(out, (k + 2) % 4), beside = std::max(corner(out, (k + 1) % 4), corner(out, (k + 3) % 4));
        std::printf("  pointer %s: lit corner %.4f, opposite %.4f, beside %.4f\n", names[k], at0, across, beside);
        CHECK(at0 > 0.15 && across < 0.03 && beside < 0.07); // linear light (isotropic 1px AA preserves full corner rim)
    }
    CHECK(gl.counters.d1 == d1 && gl.counters.d2 == d2);
    CHECK(lit(restingLight) == rest);
    gl.view = {};
    StateGuard guard;
    gl.release(entry.levels);
}

// The catchlight alone: what it adds over the same glass without it.
void bevelCatchlight(GlesPipeline& gl) {
    constexpr float q = 0.70710678F;
    const auto pair = [&](Style style, unsigned char backdrop, Direction light, float scale) {
        const auto i = island(style, Profile::balancedOptical, 2, 60, scale);
        const auto flat = [&](int, int) { return Pixel{backdrop, backdrop, backdrop, 255}; };
        const auto beside = [&](float d, int side) { return d == 0 ? 0 : std::copysign(0.5F * float(side) / scale + 8, d); };
        gl.view = {scale, {beside(light[0], 400), beside(light[1], 200)}, 1}; // 8 points off the outline
        const auto on = render(gl, i, flat);
        gl.view.catchlight = 0;
        auto off = render(gl, i, flat);
        gl.view = {};
        return std::pair{on, off};
    };
    // opacity of the white over the glass, and its peak around the middle of a corner arc
    const auto white = [](const auto& p, int x, int y) { return (at(p.first, x, y)[1] - at(p.second, x, y)[1]) / (255.0 - at(p.second, x, y)[1]); };
    const auto arc = [&](const auto& p, int sx, int sy) {
        double best = 0;
        const int cx = int(320 + sx * (140 + 59 * double{q})), cy = int(200 + sy * (40 + 59 * double{q}));
        for (int k = 0; k < 25; ++k)
            best = std::max(best, white(p, cx + k % 5 - 2, cy + k / 5 - 2));
        return best;
    };
    const auto night = pair(Style::lightInk, 0, {-q, -q}, 1.5F);
    const double toward = arc(night, -1, -1), across = arc(night, 1, 1), beside = std::max(arc(night, 1, -1), arc(night, -1, 1));
    std::printf("  catchlight, dark: %.2f toward the pointer, %.2f across, %.2f beside\n", toward, across, beside);
    CHECK(toward > 0.68 && toward < 0.92 && across < 0.12 && beside > 0.05 && beside < 0.40);
    std::vector<double> tops;
    // A long bar lights up before the pointer only, over it and above it, and follows.
    for (const auto& [name, px, py] : {std::tuple{"over", 200, 175}, {"over", 440, 175}, {"above", 200, 130}, {"far above", 200, 60}, {"far away", 200, -900}}) {
        const auto bar = island(Style::lightInk, Profile::balancedOptical, 4, 20, 1, {20, 160, 620, 202});
        const auto flat = [](int, int) { return Pixel{0, 0, 0, 255}; };
        gl.view = {1, pointerLight(px, py, 320, 181, 600, 42, {}), 1};
        auto on = render(gl, bar, flat);
        gl.view.catchlight = 0;
        const auto p = std::pair{std::move(on), render(gl, bar, flat)};
        gl.view = {};
        int lit = 0, brightest = 0;
        double top = 0, step = 0;
        for (int x = 45; x < 595; ++x) {
            const double a = white(p, x, 160);
            step = std::max(step, std::abs(a - white(p, x - 1, 160)));
            if (a > top)
                top = a, brightest = x;
        }
        const auto middle = [&](int from, int y) { // of the flat top: eight bits hold many equal pixels
            int to = from;
            for (int x = from; x < 595; ++x)
                to = white(p, x, y) >= white(p, from, y) - 1e-9 ? x : to;
            return (from + to) / 2;
        };
        brightest = middle(brightest, 160);
        for (int x = 45; x < 595; ++x)
            lit += white(p, x, 160) > 0.5 * top;
        tops.push_back(top);
        std::printf("  bar, pointer %s x=%d: brightest %.2f at x=%d, %d of 600 px at half, ends %.2f and %.2f\n", name, px, top, brightest, lit, white(p, 45, 160), white(p, 594, 160));
        if (py < 0) { // nothing is left of a light that far away
            CHECK(top < 0.005);
            continue;
        }
        CHECK(std::abs(brightest - px) < 8 && lit > 40 && lit < 260 && step < 0.03);
        CHECK(white(p, px < 320 ? 594 : 45, 160) < 0.15);
        // It leaves the bar right across, dimmer, and nowhere else.
        double under = 0;
        int leaves = 0;
        for (int x = 45; x < 595; ++x)
            if (white(p, x, 201) > under)
                under = white(p, x, 201), leaves = x;
        leaves = middle(leaves, 201);
        std::printf("    leaves below at x=%d with %.2f, mirrored place %.2f\n", leaves, under, white(p, 640 - px, 201));
        CHECK(std::abs(leaves - px) < 8 && under > 0.3 * top && under < 0.90 * top && white(p, 640 - px, 201) < 0.15);
    }
    // The nearer the pointer, the brighter.
    CHECK(tops[0] > 0.85 && tops[2] <= tops[0] && tops[2] > 0.75 && tops[3] < tops[2] - 0.2 && tops[3] > 0.35);
    // Across the left edge, lit from the left: the width at half height, and the end of the sheen.
    for (const float scale : {1.0F, 1.5F}) {
        const auto side = pair(Style::lightInk, 0, {-1, 0}, scale);
        const double peak = white(side, cardPx.x0, 200);
        double width = 0;
        for (int k = 0; k < 8 && width == 0; ++k) {
            const double a = white(side, cardPx.x0 + k, 200), b = white(side, cardPx.x0 + k + 1, 200);
            CHECK(b <= a + 0.005);
            if (b < 0.5 * peak)
                width = k + 0.5 + (a - 0.5 * peak) / (a - b);
        }
        std::printf("  catchlight, scale %g: %.2f px wide at half its peak of %.2f\n", double{scale}, width, peak);
        CHECK(width > 1.35 && width < 1.65);
        for (int k = 4; k < 60; ++k)
            CHECK(std::abs(at(side.first, cardPx.x0 + k, 200)[1] - at(side.second, cardPx.x0 + k, 200)[1]) <= 2);
    }
    // On white paper: pure white before a faint shade that never steps like a line.
    const auto day = pair(Style::darkInk, 255, {-1, 0}, 1.5F).first;
    const auto level = [&](int x) { const auto c = at(day, x, 200); return int{std::max({c[0], c[1], c[2]})}; }; // a tint keeps its top channel, gray does not
    std::printf("  catchlight on white paper: lip %d, gleam %d, shade %d, face %d, lip across %d\n", level(cardPx.x0 - 1), level(cardPx.x0),
                level(cardPx.x0 + 3), level(cardPx.x0 + 20), level(cardPx.x1));
    CHECK(level(cardPx.x0) >= 254 && level(cardPx.x0 - 1) < 170 && level(cardPx.x0 + 3) < level(cardPx.x0 + 20) - 4);
    for (int k = 1; k < 24; ++k)
        CHECK(std::abs(level(cardPx.x0 + k) - level(cardPx.x0 + k - 1)) <= 12 && level(cardPx.x0 + k) > level(cardPx.x0 + 24) - 24);
    CHECK(std::abs(level(cardPx.x1) - level(cardPx.x0 - 1)) < 40); // UiUi's contour holds all round
    // There the light is tinted, pale, clockwise from blue to pink, and only near the pointer.
    // On light ink glass it stays white.
    for (const auto& [name, style, py] : {std::tuple{"over", Style::darkInk, 175}, {"above", Style::darkInk, 140}, {"far above", Style::darkInk, -900}, {"over, dark", Style::lightInk, 175}}) {
        const auto bar = island(style, Profile::balancedOptical, 4, 20, 1, {20, 160, 620, 202});
        const unsigned char paper = style == Style::darkInk ? 255 : 0;
        gl.view = {1, pointerLight(320, py, 320, 181, 600, 42, {}), 1};
        const auto image = render(gl, bar, [&](int, int) { return Pixel{paper, paper, paper, 255}; });
        gl.view = {};
        const auto warm = [&](int x, int y) { return int{at(image, x, y)[0]} - int{at(image, x, y)[2]}; };
        int most = 0, step = 0;
        for (int x = 45; x < 595; ++x) {
            const auto c = at(image, x, 162);
            most = std::max(most, std::max({c[0], c[1], c[2]}) - std::min({c[0], c[1], c[2]}));
            step = std::max(step, std::abs(warm(x, 162) - warm(x - 1, 162)));
        }
        std::printf("  tint, pointer %s: red over blue %d left, %d right, chroma %d, inside %d\n", name, warm(280, 162), warm(360, 162), most, warm(280, 175));
        CHECK(step <= 4 && std::abs(warm(280, 175)) <= 2);
        if (style == Style::darkInk && py > 0)
            CHECK(warm(280, 162) < -8 && warm(360, 162) > 5 && most < 80);
        else
            CHECK(most <= 2);
    }
}

u32 program(const std::string& fs) {
    std::string vs = shaders::vertex; // stages link within one ESSL version only
    vs.replace(0, vs.find('\n'), fs.substr(0, fs.find('\n')));
    const auto compile = [](GLenum type, const std::string& s) {
        const u32 id = glCreateShader(type);
        const char* p = s.c_str();
        glShaderSource(id, 1, &p, nullptr);
        glCompileShader(id);
        char log[1024] = "";
        glGetShaderInfoLog(id, sizeof log, nullptr, log);
        GLint ok = 0;
        glGetShaderiv(id, GL_COMPILE_STATUS, &ok);
        CHECK(ok);
        if (!ok)
            std::printf("%s\n", log);
        return id;
    };
    const u32 id = glCreateProgram();
    glAttachShader(id, compile(GL_VERTEX_SHADER, vs));
    glAttachShader(id, compile(GL_FRAGMENT_SHADER, fs));
    glLinkProgram(id);
    glUseProgram(id);
    glUniform4f(glGetUniformLocation(id, "rect"), 0, 0, W, H);
    glUniform2f(glGetUniformLocation(id, "extent"), W, H);
    return id;
}

std::string text(const char* name) {
    std::ifstream in(std::string(FIXTURES) + name);
    std::stringstream out;
    out << in.rdbuf();
    CHECK(!out.str().empty());
    return out.str();
}
void swap(std::string& s, const std::string& from, const std::string& to) {
    const auto at = s.find(from);
    CHECK(at != std::string::npos);
    if (at != std::string::npos)
        s.replace(at, from.size(), to);
}

// IPR's shaders draw the same card from the same pyramid. Replaced are the base LOD, which stays at a capture of
// every pixel, and what is ours on purpose: the blur goes by the depth of the pixel instead
// of the place it looks at, and the wide one is bent, too, and grows from the rim to the middle.
// Circular corners (power 2, IPR's blend 1) are the outline both can draw.
void iprParity(GlesPipeline& gl) {
    std::string glass = text("Glass.glsl");
    swap(glass, "float baseOffset = skipsBaseLevel ? 0.25 : 1.0;", "float baseOffset = params.faceAndClamp.w;"); // unused without a clamp
    swap(glass, "        return 0.0;\n    }\n    float baseOffset", "        return max(0.0, 0.5 * log2(params.faceAndClamp.w));\n    }\n    float baseOffset");
    swap(glass, "evaluateLayeredBlurSigma(surface.distance + innerShift,", "evaluateLayeredBlurSigma(surface.distance,");
    swap(glass, "float fillLod = blurSigmaToLod(params.blurFill.x, skipsBaseLevel);",
         "float deep = clamp(depth / ramp.y, 0.0, 1.0);\n        deep = deep * deep * deep * (deep * (deep * 6.0 - 15.0) + 10.0);\n"
         "        float fillLod = blurSigmaToLod(mix(ramp.x, params.blurFill.x, deep), skipsBaseLevel);\n"
         "        vec2 fillUV = surface.sourceUV + bevelDisplacement(depth, 0.0, params.refraction.x, params.refraction.y) * surface.uvAxis;");
    swap(glass, "sampleBackdrop(surface.sourceUV, fillLod,", "sampleBackdrop(fillUV, fillLod,");
    swap(glass, "float rawWidth = max(fwidth(element.x), kWidthFloor);", "float rawWidth = max(length(vec2(dFdx(element.x), dFdy(element.x))), kWidthFloor);");
    std::string sdfEffect = text("SDFEffect.glsl");
    swap(sdfEffect, "float width = max(fwidth(depth), 1e-4);", "float width = max(length(vec2(dFdx(depth), dFdy(depth))), 1e-4);");
    const std::string ipr = "#version 300 es\n#define IPR_FRAGMENT\n#define IPR_GLASS_KIND 1\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;\n" +
        text("Common.glsl") + text("SDFElement.glsl") + sdfEffect + "#define main glassMain\nuniform vec2 ramp;\n" + glass + R"(
#undef main
uniform vec4 key;     // height, cos spread, bias, curvature
uniform vec4 diffuse;
void main() { // GlassLayers: the glass, then the vibrant highlight above it
    glassMain();
    NormalizedSDFField f = normalizeSDFField(glassElement(glassSDFPoint(gl_FragCoord.xy), false, false), 0.0, true);
    vec2 d = params.directions.zw;
    HighlightLightSpec k = HighlightLightSpec(key.x, key.y, key.z, d, true), l = HighlightLightSpec(key.x, key.y, key.z, -d, true);
    HighlightLightSpec m = HighlightLightSpec(diffuse.x, diffuse.y, diffuse.z, d, false), n = HighlightLightSpec(diffuse.x, diffuse.y, diffuse.z, -d, false);
    float h = saturate(applyHighlightBias(evaluateHighlightLobe(f, k, key.w), k.bias) + applyHighlightBias(evaluateHighlightLobe(f, m, key.w), m.bias)
                     + applyHighlightBias(evaluateHighlightLobe(f, l, key.w), l.bias) + applyHighlightBias(evaluateHighlightLobe(f, n, key.w), n.bias));
    vec3 c = fragColor.rgb;
    vec3 vibrant = 1.1765 * c + (0.912 - 1.1765) * dot(c, vec3(0.2126, 0.7152, 0.0722)) + 0.147 * fragColor.a;
    fragColor.rgb = mix(c, clamp(vibrant, vec3(0.0), vec3(fragColor.a)), h);
})";
    const u32 id = program(ipr);
    glUniformBlockBinding(id, glGetUniformBlockIndex(id, "GlassBackgroundParams"), 0);
    glUniformBlockBinding(id, glGetUniformBlockIndex(id, "GlassDrawUniforms"), 1);
    u32 buffers[2], vao = 0, sampler = 0;
    glGenBuffers(2, buffers);
    glGenVertexArrays(1, &vao);
    glGenSamplers(1, &sampler);
    glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glSamplerParameteri(sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(sampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    int worstInside = 0, worstEdge = 0, shadows = 0;
    for (const auto profile : {Profile::clearLiquid, Profile::balancedOptical, Profile::focusedSheet})
        for (const bool dark : {false, true})
            for (const float scale : {1.0F, 1.5F})
                for (const int height : {44, 100, 240}) {
                    auto i = island(dark ? Style::lightInk : Style::darkInk, profile, 2, height == 44 ? 22 : 30, scale, {100, 200 - height / 2, 540, 200 + height / 2});
                    // Off the pixel grid: at 1.5x a centre would lie exactly on the step of the
                    // highlight, one point deep, and rounding would choose its side.
                    i.lens.x += 0.25F;
                    i.lens.y += 0.25F;
                    i.paint = paintBox(i.lens, {0, 0, W, H});
                    const auto f = lensFootprint(i.paint, W, H, i.lens);
                    i.key.tile = f.tile;
                    i.key.read = f.read;
                    const View view{scale, pointerLight(500, 20, 320, 200, 440, height, {}), 0}; // without our catchlight
                    Canvas ours(noisy), theirs(noisy);
                    CacheEntry entry;
                    CHECK(gl.prepare(variantFor(i.lens)));
                    {
                        StateGuard guard;
                        gl.view = view;
                        CHECK(fill(gl, entry, i.key, {ours.fbo, ours.texture, W, H, everything, everything}) == Result::ok);
                        CHECK(gl.finish({ours.fbo, ours.texture, W, H, everything, everything}, i, entry.levels) == Result::ok);
                    }
                    const auto& fine = entry.levels.fine;
                    const auto w = static_cast<float>(fine.width), h = static_cast<float>(fine.height);
                    const auto tile = i.key.tile;
                    const auto b = finishBlock(i.lens, defaultPalette(), i.paint, tile, view);
                    const auto& v = b.v;
                    // one mipmapped chain out of our two textures
                    u32 chain = 0;
                    glActiveTexture(GL_TEXTURE0);
                    glGenTextures(1, &chain);
                    glBindTexture(GL_TEXTURE_2D, chain);
                    const u32 mips = Pool::coarseMips(fine.width, fine.height);
                    glTexStorage2D(GL_TEXTURE_2D, static_cast<GLsizei>(mips + 1), GL_RGB10_A2, static_cast<GLsizei>(fine.width), static_cast<GLsizei>(fine.height));
                    for (u32 k = 0; k <= mips; ++k)
                        glCopyImageSubData(k ? entry.levels.coarse.texture : fine.texture, GL_TEXTURE_2D, k ? static_cast<GLint>(k - 1) : 0, 0, 0, 0, chain, GL_TEXTURE_2D, static_cast<GLint>(k), 0, 0, 0,
                                           static_cast<GLsizei>(fine.width >> k), static_cast<GLsizei>(fine.height >> k), 1);

                    const u32 flags = 1 | (v[b.blurFill][3] > 0 ? 2 : 0) | (v[b.bleedParams][3] > 0 ? 4 : 0) | 8 | (v[b.rimStyle][2] > 0 ? 16 : 0) | (v[b.dropShadow][2] > 0 ? 32 : 0) | 64;
                    shadows += v[b.dropShadow][2] > 0;
                    const Row none{};
                    const std::array<Row, 29> params{Row{scale / w, 0, 0, scale / h}, v[b.refraction], v[b.outerAndBlur], v[b.blurDistances], v[b.blurWidths], v[b.blurFill],
                        v[b.faceMatrix], v[b.faceMatrix + 1], v[b.faceMatrix + 2], Row{v[b.faceAndClamp][0], v[b.faceAndClamp][1], 0, v[b.faceAndClamp][2]},
                        v[b.bleedMatrix], v[b.bleedMatrix + 1], v[b.bleedMatrix + 2], v[b.bleedParams], v[b.bleedBand], v[b.dispersion], v[b.directions], v[b.rimGeometry],
                        Row{v[b.rimStyle][0], v[b.rimStyle][1], 0, 0}, v[b.ringGeometry], Row{v[b.rimStyle][2], v[b.rimStyle][3], 0, 0},
                        Row{0, -v[b.dropShadow][0], v[b.dropShadow][1], v[b.dropShadow][2] / 0.3F}, none, none, none, none, Row{0, 0.3F, 0, 0}, none, Row{std::bit_cast<float>(flags), 0, 0, 0}};
                    const auto& lens = i.lens;
                    const std::array<Row, 19> draw{none, none, none, Row{1 / scale, 0, 0, 1 / scale},
                        Row{-(lens.x + lens.w / 2) / scale, -(lens.y + lens.h / 2) / scale, lens.w / 2 / scale, lens.h / 2 / scale},
                        Row{lens.radius / scale, lens.radius / scale, lens.radius / scale, lens.radius / scale}, Row{1, 0, 0, 1}, Row{1, 1, v[b.shape1][3], 0}, none,
                        Row{1 / w, 1 / h, -float(tile.x0) / w, -float(tile.y0) / h}, none, Row{0, 0, 1, 1}, none, none, none, Row{1e6F, 1e6F, 0, 0}, none, none, Row{1, 0, 0, 0}};
                    glBindBufferBase(GL_UNIFORM_BUFFER, 0, buffers[0]);
                    glBufferData(GL_UNIFORM_BUFFER, sizeof params, params.data(), GL_STREAM_DRAW);
                    glBindBufferBase(GL_UNIFORM_BUFFER, 1, buffers[1]);
                    glBufferData(GL_UNIFORM_BUFFER, sizeof draw, draw.data(), GL_STREAM_DRAW);
                    glBindFramebuffer(GL_FRAMEBUFFER, theirs.fbo);
                    glViewport(0, 0, W, H);
                    glEnable(GL_BLEND);
                    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
                    glBindVertexArray(vao);
                    glBindSampler(0, sampler);
                    glUseProgram(id);
                    glUniform2fv(glGetUniformLocation(id, "ramp"), 1, v[b.contour].data());
                    glUniform4fv(glGetUniformLocation(id, "key"), 1, v[b.keyLight].data());
                    glUniform4fv(glGetUniformLocation(id, "diffuse"), 1, v[b.diffuseLight].data());
                    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                    glDisable(GL_BLEND);
                    glBindSampler(0, 0);
                    glDeleteTextures(1, &chain);

                    const auto mine = ours.read(), original = theirs.read();
                    int inside = 0, edge = 0, inked = 0;
                    for (int y = 0; y < H; ++y)
                        for (int x = 0; x < W; ++x) {
                            const double r = lens.radius, qx = std::abs(x + 0.25 - 320) - lens.w / 2 + r, qy = std::abs(y + 0.25 - 200) - lens.h / 2 + r;
                            const double d = std::min(std::max(qx, qy), 0.0) + std::hypot(std::max(qx, 0.0), std::max(qy, 0.0)) - r;
                            for (std::size_t c = 0; c < 4; ++c) {
                                const int e = std::abs(at(mine, x, y)[c] - at(original, x, y)[c]);
                                (std::abs(d) < 3 ? edge : inside) = std::max(std::abs(d) < 3 ? edge : inside, e);
                            }
                            inked += at(original, x, y) != noisy(x, y);
                        }
                    if (inside > 1 || edge > 5)
                        std::printf("  profile %d dark %d scale %g height %d: inside %d, edge %d\n", int(profile), dark, double{scale}, height, inside, edge);
                    CHECK(inked > 440 * height / 2); // the reference really drew
                    CHECK(inside <= 1);
                    CHECK(edge <= 5); // on a curve single pixels still meet that step
                    worstInside = std::max(worstInside, inside);
                    worstEdge = std::max(worstEdge, edge);
                    StateGuard guard;
                    gl.release(entry.levels);
                }
    std::printf("  against IPR's Glass.glsl, 36 cards, %d with their drop shadow: worst pixel %d/255 inside and around, %d/255 on the outline\n", shadows, worstInside, worstEdge);
    CHECK(shadows == 36);
    gl.view = {};
    glUseProgram(0);
    glDeleteProgram(id);
    glDeleteBuffers(2, buffers);
    glDeleteVertexArrays(1, &vao);
    glDeleteSamplers(1, &sampler);
    CHECK(glGetError() == GL_NO_ERROR);
}

// Polls as the plugin does, until everything has come back.
std::vector<LumaRead> awaitLuma(GlesPipeline& gl) {
    std::vector<LumaRead> out;
    glFlush(); // the compositor's end of frame
    for (int i = 0; i < 2000 && gl.lumaPending(); ++i) {
        for (auto& r : gl.collectLuma())
            out.push_back(std::move(r));
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(!gl.lumaPending());
    return out;
}

// What the GPU says about the backdrop under a card, against the pixels themselves.
void backdropLuma(GlesPipeline& gl) {
    const auto seen = [](const std::array<double, 3>& c) { return std::sqrt(0.2126 * c[0] * c[0] + 0.7152 * c[1] * c[1] + 0.0722 * c[2] * c[2]) / 255; };
    const Rect bar{40, 150, 600, 192}, capsule{300, 180, 340, 210};
    const auto measure = [&](Rect box, const std::function<Pixel(int, int)>& f) {
        const auto i = island(Style::neutral, Profile::balancedOptical, 4, 12, 1, box);
        Canvas canvas(f);
        const Target target{canvas.fbo, canvas.texture, W, H, everything, everything};
        CacheEntry entry;
        CHECK(gl.prepare(variantFor(i.lens)));
        {
            StateGuard guard;
            CHECK(fill(gl, entry, i.key, target) == Result::ok);
            CHECK(gl.sampleLuma(i.key, cardBox(i.lens, i.paint), entry.levels.coarse) && gl.submitLuma(7, 3));
            gl.release(entry.levels);
        }
        const auto read = awaitLuma(gl);
        CHECK(read.size() == 1 && read[0].owner == 7 && read[0].output == 3 && read[0].cells.size() == 1 && read[0].cells[0].card == 1);
        // Glass shows colors blurred into each other, so they mix first, in 4 x 4 parts of the card, and each mixture is as bright as it looks.
        const auto area = cardBox(i.lens, i.paint);
        std::array<std::array<double, 3>, 16> mixed{};
        std::array<double, 16> pixels{};
        for (int y = area.y0; y < area.y1; ++y)
            for (int x = area.x0; x < area.x1; ++x) {
                const auto part = static_cast<std::size_t>((y - area.y0) * 4 / (area.y1 - area.y0) * 4 + (x - area.x0) * 4 / (area.x1 - area.x0));
                const auto p = f(x, y);
                for (std::size_t c = 0; c < 3; ++c)
                    mixed[part][c] += p[c];
                ++pixels[part];
            }
        double truth = 0;
        for (std::size_t part = 0; part < 16; ++part)
            truth += seen({mixed[part][0] / pixels[part], mixed[part][1] / pixels[part], mixed[part][2] / pixels[part]}) * pixels[part];
        return std::pair{read.empty() ? -1.0 : double{read[0].cells[0].luma}, truth / double(area.area())};
    };
    const auto flat = [](unsigned char r, unsigned char g, unsigned char b) { return [=](int, int) { return Pixel{r, g, b, 255}; }; };
    const auto white = measure(cardPx, flat(255, 255, 255)).first, black = measure(cardPx, flat(0, 0, 0)).first, gray = measure(cardPx, flat(128, 128, 128)).first;
    std::printf("  backdrop luma: white %.3f, black %.3f, middle gray %.3f\n", white, black, gray);
    CHECK(white > 0.995 && black < 0.005 && std::abs(gray - 128 / 255.0) < 0.005);
    // Vivid colors stay in white-ink range; only bright paper flips to dark ink.
    const auto red = measure(cardPx, flat(255, 0, 0)).first, orange = measure(cardPx, flat(255, 140, 0)).first, blue = measure(cardPx, flat(0, 0, 255)).first;
    std::printf("  vivid: red %.3f, orange %.3f, blue %.3f\n", red, orange, blue);
    CHECK(std::abs(red - 0.461) < 0.005 && std::abs(orange - 0.654) < 0.005 && std::abs(blue - 0.269) < 0.005);
    CHECK(red > 0.4F && red < toneBand(true).dark && orange < toneBand(true).dark && blue < toneBand(true).dark && white > toneBand(true).light);
    double worst = 0;
    const auto close = [&](const char* name, Rect box, const std::function<Pixel(int, int)>& f, double most) {
        const auto [got, truth] = measure(box, f);
        worst = std::max(worst, std::abs(got - truth));
        if (std::abs(got - truth) > most)
            std::printf("  %s: %.4f, the pixels say %.4f\n", name, got, truth);
        CHECK(std::abs(got - truth) <= most);
    };
    for (const auto& [box, most] : {std::pair{cardPx, 0.02}, {bar, 0.04}, {capsule, 0.08}, {Rect{-60, 250, 300, 460}, 0.02}}) {
        close("red", box, flat(255, 0, 0), 0.005);
        close("green", box, flat(0, 255, 0), 0.005);
        close("blue", box, flat(0, 0, 255), 0.005);
        close("stripes", box, noisy, most);
        close("ramp", box, [](int x, int y) { const auto v = static_cast<unsigned char>((x + y) * 255 / (W + H)); return Pixel{v, v, v, 255}; }, most);
        close("half", box, [](int x, int) { return x < 330 ? Pixel{0, 0, 0, 255} : Pixel{255, 255, 255, 255}; }, most);
    }
    // Only what lies under the card counts, and white around a thin bar hardly bleeds in.
    for (const auto& box : {cardPx, bar})
        close("black on white", box, [&](int x, int y) { return x >= box.x0 - 1 && y >= box.y0 - 1 && x <= box.x1 && y <= box.y1 ? Pixel{0, 0, 0, 255} : Pixel{255, 255, 255, 255}; }, 0.12);
    std::printf("  over busy backdrops: at most %.3f from the mean of the pixels\n", worst);

    { // with patience it is there without a poll, or a flush by the caller
        const auto i = island(Style::neutral, Profile::balancedOptical);
        Canvas canvas(flat(255, 255, 255));
        CacheEntry entry;
        StateGuard guard;
        CHECK(fill(gl, entry, i.key, {canvas.fbo, canvas.texture, W, H, everything, everything}) == Result::ok);
        CHECK(gl.sampleLuma(i.key, cardBox(i.lens, i.paint), entry.levels.coarse) && gl.submitLuma(9, 0));
        gl.release(entry.levels);
        const auto read = gl.collectLuma(2'000'000'000);
        CHECK(read.size() == 1 && read[0].owner == 9 && read[0].cells[0].luma > 0.99F && !gl.lumaPending());
    }

    { // a picture of its own, in 4 x 4 parts from the top left, each as bright as its colors mixed
        Canvas canvas([](int x, int y) { const auto v = static_cast<unsigned char>((y * 4 / H * 4 + x * 4 / W) * 17); return Pixel{v, v, v, 255}; });
        StateGuard guard;
        CHECK(!gl.samplePicture(0, 4) && !gl.samplePicture(canvas.texture, 9));
        CHECK(gl.samplePicture(canvas.texture, 4) && !gl.samplePicture(canvas.texture, 4) && gl.submitLuma(11, 2));
        const auto read = gl.collectLuma(2'000'000'000);
        CHECK(read.size() == 1 && read[0].owner == 11 && read[0].output == 2 && read[0].cells.size() == 16);
        for (std::size_t n = 0; !read.empty() && n < read[0].cells.size(); ++n)
            CHECK(std::abs(read[0].cells[n].luma - static_cast<float>(n) / 15) < 0.01F);
    }

    { // a measurement that failed leaves nothing in the atlas, neither for the next surface nor in the way of a picture
        const auto i = island(Style::neutral, Profile::balancedOptical);
        Canvas canvas(flat(255, 255, 255));
        CacheEntry entry;
        StateGuard guard;
        CHECK(auditErrors && fill(gl, entry, i.key, {canvas.fbo, canvas.texture, W, H, everything, everything}) == Result::ok);
        const u64 errors = gl.counters.errors;
        glEnable(0xDEAD); // somebody's error
        CHECK(!gl.sampleLuma(i.key, cardBox(i.lens, i.paint), entry.levels.coarse) && !gl.submitLuma(13, 0));
        glEnable(0xDEAD);
        CHECK(!gl.samplePicture(canvas.texture, 4) && !gl.submitLuma(13, 0) && gl.counters.errors == errors + 2);
        CHECK(gl.samplePicture(canvas.texture, 4) && gl.submitLuma(13, 0));
        const auto read = gl.collectLuma(2'000'000'000);
        CHECK(read.size() == 1 && read[0].cells.size() == 16);
        gl.counters.errors = errors; // none of them was ours
        gl.release(entry.levels);
    }

    // Many cards come back in one read, in order. A third request of one surface replaces its first. A forgotten one is nobody's.
    const auto i = island(Style::neutral, Profile::balancedOptical);
    Canvas canvas(flat(255, 255, 255));
    CacheEntry entry;
    const u64 reads = gl.counters.lumaReads;
    {
        StateGuard guard;
        CHECK(fill(gl, entry, i.key, {canvas.fbo, canvas.texture, W, H, everything, everything}) == Result::ok);
        CHECK(!gl.submitLuma(1, 0)); // nothing measured
        for (u32 n = 1; n <= maxCards; ++n) {
            auto key = i.key;
            key.card = n;
            CHECK(gl.sampleLuma(key, cardBox(i.lens, i.paint), entry.levels.coarse));
        }
        CHECK(!gl.sampleLuma(i.key, cardBox(i.lens, i.paint), entry.levels.coarse)); // full
        CHECK(gl.submitLuma(1, 0));
        for (int n = 0; n < 4; ++n)
            CHECK(gl.sampleLuma(i.key, cardBox(i.lens, i.paint), entry.levels.coarse) && gl.submitLuma(2, n));
        CHECK(gl.sampleLuma(i.key, cardBox(i.lens, i.paint), entry.levels.coarse) && gl.submitLuma(3, 0));
        gl.forgetLuma(3);
        gl.release(entry.levels);
    }
    const auto all = awaitLuma(gl);
    CHECK(all.size() == 4 && gl.counters.lumaReads == reads + 4);
    if (all.size() == 4) {
        CHECK(all[0].owner == 1 && all[0].cells.size() == maxCards);
        for (u32 n = 0; n < all[0].cells.size(); ++n)
            CHECK(all[0].cells[n].card == n + 1 && all[0].cells[n].luma > 0.995F);
        CHECK(all[1].owner == 2 && all[1].output == 2 && all[2].owner == 2 && all[2].output == 3 && all[3].owner == 0);
    }
    CHECK(gl.collectLuma().empty() && gl.counters.lumaReads == reads + 4);
}

// Light glass turns into dark glass without a jump, and is exactly either at the ends.
void lightToDark(GlesPipeline& gl) {
    for (const auto profile : {Profile::clearLiquid, Profile::balancedOptical, Profile::focusedSheet}) {
        const auto i = island(Style::neutral, profile);
        CHECK(gl.prepare(variantFor(i.lens)));
        gl.view = {1, pointerLight(150, 110, 320, 200, 400, 200, restingLight), 1};
        CacheEntry entry;
        {
            Canvas canvas(noisy);
            StateGuard guard;
            CHECK(fill(gl, entry, i.key, {canvas.fbo, canvas.texture, W, H, everything, everything}) == Result::ok);
        }
        const auto shoot = [&](const FinishBlock& block) {
            Canvas canvas(noisy);
            {
                StateGuard guard;
                CHECK(gl.finishWithBlock({canvas.fbo, canvas.texture, W, H, everything, everything}, i, entry.levels, block) == Result::ok);
            }
            return canvas.read();
        };
        const auto fixed = [&](Style style) { return shoot(finishBlock(island(style, profile).lens, defaultPalette(), i.paint, i.key.tile, gl.view)); };
        const auto at = [&](float m) { return shoot(finishBlock(i.lens, i.paint, i.key.tile, gl.view, m)); };
        const auto light = fixed(Style::darkInk), dark = fixed(Style::lightInk);
        CHECK(at(0) == light && at(1) == dark);
        auto last = light;
        int step = 0, whole = 0, outside = 0;
        for (int k = 1; k <= 50; ++k) {
            const auto next = at(static_cast<float>(k) / 50);
            for (std::size_t p = 0; p < next.size(); ++p)
                for (std::size_t c = 0; c < 3; ++c) {
                    step = std::max(step, std::abs(next[p][c] - last[p][c]));
                    whole = std::max(whole, std::abs(dark[p][c] - light[p][c]));
                    outside = std::max({outside, std::min(light[p][c], dark[p][c]) - next[p][c], next[p][c] - std::max(light[p][c], dark[p][c])});
                }
            last = next;
        }
        std::printf("  light to dark, profile %d: %d/255 apart, at most %d in a fiftieth of the way, %d past either end\n", int(profile), whole, step, outside);
        CHECK(step <= std::max(12, whole / 8));
        StateGuard guard;
        gl.release(entry.levels);
    }
    gl.view = {};
}

void stateGuard(GlesPipeline& gl) {
    Canvas canvas([](int, int) { return Pixel{9, 9, 9, 255}; });
    u32 vao = 0, sampler = 0;
    glGenVertexArrays(1, &vao);
    glGenSamplers(1, &sampler);
    glBindVertexArray(vao);
    glBindSampler(1, sampler);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, canvas.texture);
    glActiveTexture(GL_TEXTURE5);
    glViewport(3, 4, 50, 60);
    glScissor(1, 2, 30, 40);
    glEnable(GL_SCISSOR_TEST);
    glEnable(GL_STENCIL_TEST);
    glDisable(GL_BLEND);
    glBlendFuncSeparate(GL_DST_COLOR, GL_ZERO, GL_ONE, GL_SRC_ALPHA);
    glBlendEquation(GL_FUNC_SUBTRACT);
    glColorMask(1, 0, 1, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, canvas.fbo);
    u32 pack = 0;
    glGenBuffers(1, &pack);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, pack);
    glPixelStorei(GL_PACK_ALIGNMENT, 2);
    glPixelStorei(GL_PACK_ROW_LENGTH, 77);
    glPixelStorei(GL_PACK_SKIP_ROWS, 3);
    glPixelStorei(GL_PACK_SKIP_PIXELS, 5);
    const auto state = [] {
        std::vector<GLint> v;
        for (const GLenum e : {GL_CURRENT_PROGRAM, GL_VERTEX_ARRAY_BINDING, GL_DRAW_FRAMEBUFFER_BINDING, GL_READ_FRAMEBUFFER_BINDING, GL_BLEND_SRC_RGB, GL_BLEND_DST_RGB,
                               GL_BLEND_SRC_ALPHA, GL_BLEND_DST_ALPHA, GL_BLEND_EQUATION_RGB, GL_BLEND_EQUATION_ALPHA, GL_ACTIVE_TEXTURE, GL_SCISSOR_TEST, GL_BLEND,
                               GL_STENCIL_TEST, GL_DEPTH_TEST, GL_CULL_FACE, GL_PIXEL_PACK_BUFFER_BINDING, GL_PACK_ALIGNMENT, GL_PACK_ROW_LENGTH, GL_PACK_SKIP_ROWS, GL_PACK_SKIP_PIXELS, GL_VIEWPORT, GL_SCISSOR_BOX, GL_COLOR_WRITEMASK}) {
            std::array<GLint, 4> x{};
            glGetIntegerv(e, x.data());
            v.insert(v.end(), x.begin(), x.end());
        }
        GLint active = 0;
        glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
        for (const GLenum unit : {GL_TEXTURE0, GL_TEXTURE1}) {
            glActiveTexture(unit);
            for (const GLenum e : {GL_TEXTURE_BINDING_2D, GL_SAMPLER_BINDING}) {
                GLint x = 0;
                glGetIntegerv(e, &x);
                v.push_back(x);
            }
        }
        glActiveTexture(static_cast<GLenum>(active));
        return v;
    };
    const auto before = state();
    {
        StateGuard guard;
        gl.pool.trim();
        const auto i = island(Style::darkInk, Profile::balancedOptical);
        const Target target{canvas.fbo, canvas.texture, W, H, everything, everything};
        CacheEntry entry;
        CHECK(fill(gl, entry, i.key, target) == Result::ok);
        CHECK(gl.finish(target, i, entry.levels) == Result::ok);
        CHECK(gl.pool.bytes() == Pool::cost(u64(i.key.tile.x1 - i.key.tile.x0), u64(i.key.tile.y1 - i.key.tile.y0)));
        CHECK(entry.levels.coarse.width * 2 == entry.levels.fine.width);
        CHECK(gl.sampleLuma(i.key, cardBox(i.lens, i.paint), entry.levels.coarse) && gl.submitLuma(1, 0));
        gl.release(entry.levels);
        gl.pool.trim();
        CHECK(gl.pool.bytes() == 0);
    }
    CHECK(state() == before);
    const auto read = awaitLuma(gl); // outside of any guard, as the timer does
    CHECK(read.size() == 1 && std::abs(read[0].cells[0].luma - 9 / 255.0F) < 0.005F);
    CHECK(state() == before);
    for (const GLenum e : {GL_PACK_ROW_LENGTH, GL_PACK_SKIP_ROWS, GL_PACK_SKIP_PIXELS})
        glPixelStorei(e, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glDeleteBuffers(1, &pack);
}

// Per-card invAlpha smoothly blends Liquid Glass over the backdrop with 0 D1/D2 rebuilds
// on a pure fade (geometry unchanged) and monotonically approaches full glass opacity.
void perCardOpacityFade(GlesPipeline& gl) {
    Canvas canvas([](int, int) { return Pixel{20, 40, 220, 255}; });
    const Target target{canvas.fbo, canvas.texture, W, H, everything, everything};
    CacheEntry entry;
    const auto base = island(Style::darkInk, Profile::balancedOptical);
    CHECK(gl.prepare(variantFor(base.lens)));
    {
        StateGuard guard;
        CHECK(fill(gl, entry, base.key, target) == Result::ok);
    }
    const auto wantFull = at(render(gl, base, [](int, int) { return Pixel{20, 40, 220, 255}; }), 320, 200);
    const u64 d1Before = gl.counters.d1, d2Before = gl.counters.d2;
    double prevLuma = luma(Pixel{20, 40, 220, 255});
    for (const float alpha : {0.25F, 0.50F, 0.75F, 1.0F}) {
        const u32 inv = static_cast<u32>(std::clamp<long>(std::lround((1.0 - alpha) * 255.0), 0L, 254L));
        Canvas frame([](int, int) { return Pixel{20, 40, 220, 255}; });
        const Target frameTarget{frame.fbo, frame.texture, W, H, everything, everything};
        Island fading = island(packStyle(Style::darkInk, inv), Profile::balancedOptical);
        CHECK(fading.key == base.key);
        const Plan scheduled = plan(entry, fading.key, fading.paint, {}, true, true);
        CHECK(scheduled.work == Work::finish && scheduled.requireBelow.empty() && !entry.dirty);
        {
            StateGuard guard;
            CHECK(gl.finish(frameTarget, fading, entry.levels) == Result::ok);
        }
        const auto pixels = frame.read();
        const auto got = at(pixels, 320, 200);
        const float actualAlpha = cardOpacity(Card{1, 0, 0, 1, 1, 0, 2 * unit, packStyle(Style::darkInk, inv)});
        for (std::size_t c = 0; c < 3; ++c) {
            const double bg = c == 0 ? 20.0 : c == 1 ? 40.0 : 220.0;
            const double expected = actualAlpha * wantFull[c] + (1.0 - actualAlpha) * bg;
            CHECK(std::abs(got[c] - expected) <= 2.0);
        }
        const double curLuma = luma(got);
        CHECK(curLuma > prevLuma);
        prevLuma = curLuma;
    }
    CHECK(gl.counters.d1 == d1Before && gl.counters.d2 == d2Before);
    {
        StateGuard guard;
        gl.release(entry.levels);
    }
}

// A monitor-sized work buffer. restore() is the compositor composing the scene below again.
struct Monitor {
    static constexpr i32 w = 1920, h = 1200;
    Canvas scene{[](int, int) { return Pixel{}; }}, work{[](int, int) { return Pixel{}; }};
    explicit Monitor(Pixel (*pattern)(int, int)) {
        std::vector<Pixel> pixels(std::size_t{w} * h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                pixels[static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x)] = pattern(x, y);
        for (auto* c : {&scene, &work}) {
            glDeleteTextures(1, &c->texture);
            glGenTextures(1, &c->texture);
            glBindTexture(GL_TEXTURE_2D, c->texture);
            glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            glBindFramebuffer(GL_FRAMEBUFFER, c->fbo);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c->texture, 0);
        }
    }
    void restore(Region damage) const {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, scene.fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, work.fbo);
        for (const auto& r : damage)
            if (!r.empty())
                glBlitFramebuffer(r.x0, r.y0, r.x1, r.y1, r.x0, r.y0, r.x1, r.y1, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }
    std::vector<Pixel> read() const {
        std::vector<Pixel> out(std::size_t{w} * h);
        glBindFramebuffer(GL_FRAMEBUFFER, work.fbo);
        glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, out.data());
        return out;
    }
    [[nodiscard]] Target target(Region repaint) const {
        static const std::vector<Rect> all{{0, 0, w, h}};
        return {work.fbo, work.texture, w, h, all, repaint};
    }
};
struct Difference {
    int worst{};
    u64 pixels{};
};
Difference compare(const std::vector<Pixel>& a, const std::vector<Pixel>& b) {
    Difference d;
    for (std::size_t i = 0; i < a.size(); ++i) {
        int e = 0;
        for (std::size_t c = 0; a[i] != b[i] && c < 4; ++c)
            e = std::max(e, std::abs(a[i][c] - b[i][c]));
        d.worst = std::max(d.worst, e);
        d.pixels += e > 0;
    }
    return d;
}

struct Shape { // logical units, as a client sends them
    const char* name;
    double x, y, w, h, r, power;
    Profile profile;
    float scale;
};
Island place(const Shape& s, Style style, double zoom = 1) {
    const auto fixed = [&](double v) { return static_cast<i32>(std::lround(v * unit)); };
    Island i;
    i.lens = makeLens({1, fixed(s.x + s.w * (1 - zoom) / 2), fixed(s.y + s.h * (1 - zoom) / 2), fixed(s.w * zoom), fixed(s.h * zoom), fixed(s.r * zoom), fixed(s.power), style},
                      s.profile, 0, {0, 0, s.scale, s.scale}, 1);
    i.paint = paintBox(i.lens, {0, 0, Monitor::w, Monitor::h});
    const auto f = lensFootprint(i.paint, Monitor::w, Monitor::h, i.lens);
    i.key = {{1}, 1, 1, 1, 1, 1, f.tile, f.read};
    return i;
}
const Shape settings{"settings", 140, 50, 1000, 700, 22, 4, Profile::focusedSheet, 1.5F};
const Shape taskbar{"taskbar", 40, 24, 1200, 42, 14, 4, Profile::balancedOptical, 1.5F};

// The pointer moves and only rimRegion() is composed again, over whatever the last moves left
// there. The screen must equal one painted completely anew, in every pixel after every move.
void rimRepaint(GlesPipeline& gl) {
    const std::vector<Rect> all{{0, 0, Monitor::w, Monitor::h}};
    const Monitor part(noisy), whole(noisy);
    for (const auto& s : {settings, taskbar, Shape{"taskbar pill", 40.3, 700.7, 1200, 56, 28, 4, Profile::balancedOptical, 1.5F},
                          Shape{"capsule", 500, 300, 220, 64, 32, 2, Profile::clearLiquid, 1.5F}, Shape{"disc", 500.4, 200.6, 400, 400, 200, 2, Profile::balancedOptical, 1.5F},
                          Shape{"squircle", 300, 100, 500, 480, 240, 5.5, Profile::balancedOptical, 1.25F}, Shape{"sharp, 1x", 300, 200, 900, 600, 0, 2, Profile::focusedSheet, 1},
                          Shape{"2x", 100, 60, 700, 480, 22, 4, Profile::focusedSheet, 2}, Shape{"cut by the screen", -60, 500, 700, 400, 30, 4, Profile::balancedOptical, 1.5F}})
        for (const auto style : {Style::darkInk, Style::lightInk}) {
            const auto i = place(s, style);
            CHECK(gl.prepare(variantFor(i.lens)));
            CacheEntry entry;
            part.restore(all);
            const auto lit = [&](double px, double py) {
                gl.view = {s.scale, pointerLight(px, py, s.x + s.w / 2, s.y + s.h / 2, s.w, s.h, restingLight), 1};
                return finishBlock(i.lens, defaultPalette(), i.paint, i.key.tile, gl.view);
            };
            auto block = lit(-4000, -4000);
            {
                StateGuard guard;
                CHECK(fill(gl, entry, i.key, part.target(all)) == Result::ok);
                CHECK(gl.finish(part.target(all), i, entry.levels) == Result::ok);
            }
            Difference worst;
            u64 lost = 0, shaded = 0, full = 0;
            auto last = part.read();
            const auto move = [&](double px, double py, bool tooThin) {
                const auto next = lit(px, py);
                CHECK(sameButLight(next, block));
                block = next;
                auto strips = rimRegion(block, i.paint);
                if (tooThin) { // not even the bevel: shows that a pixel left out is seen
                    const auto p = i.paint;
                    strips = {Rect{p.x0, p.y0, p.x1, p.y0 + 4}, {p.x0, p.y1 - 4, p.x1, p.y1}, {p.x0, p.y0 + 4, p.x0 + 4, p.y1 - 4}, {p.x1 - 4, p.y0 + 4, p.x1, p.y1 - 4}};
                }
                part.restore(strips);
                whole.restore(all);
                StateGuard guard;
                const u64 before = gl.counters.pixels;
                CHECK(gl.finish(part.target(strips), i, entry.levels) == Result::ok);
                shaded += gl.counters.pixels - before;
                CHECK(gl.finish(whole.target(all), i, entry.levels) == Result::ok);
                full += cardBox(i.lens, i.paint).area();
            };
            for (const auto& [u, v] : {std::pair{0.02, 0.02}, {0.5, 0.01}, {0.98, 0.05}, {0.99, 0.6}, {0.6, 0.97}, {0.03, 0.96}, {0.5, 0.5}, {-0.1, 1.3}}) {
                move(s.x + u * s.w, s.y + v * s.h, false);
                auto now = part.read();
                const auto d = compare(now, whole.read());
                worst = {std::max(worst.worst, d.worst), worst.pixels + d.pixels};
                lost += compare(now, last).pixels;
                last = std::move(now);
            }
            std::printf("  rim repaint, %s %s: %llu pixels differ (worst %d/255) over 8 moves, %.1f%% of the card shaded\n", s.name, style == Style::darkInk ? "light" : "dark",
                        static_cast<unsigned long long>(worst.pixels), worst.worst, 100.0 * double(shaded) / double(full));
            CHECK(worst.pixels == 0 && worst.worst == 0);
            CHECK(lost > 0); // the light really moved
            if (style == Style::darkInk) {
                move(s.x + 0.03 * s.w, s.y + 0.03 * s.h, true);
                CHECK(compare(part.read(), whole.read()).pixels > 0);
            }
            StateGuard guard;
            gl.release(entry.levels);
        }
    gl.view = {};
}

// The light runs round every corner and flank as evenly as along an edge: nothing cuts it off, no
// dark notch parts it, and a pointer one point further on never makes it jump.
void rimContinuity(GlesPipeline& gl) {
    const std::vector<Rect> all{{0, 0, Monitor::w, Monitor::h}};
    struct Step { double x, y, nx, ny; }; // a point of the outline in pixels, and the way out
    const auto outline = [](const Shape& s) { // clockwise from the top left corner, about a third of a point apart
        std::vector<Step> out;
        const double cx = s.x + s.w / 2, cy = s.y + s.h / 2, ix = s.w / 2 - s.r, iy = s.h / 2 - s.r;
        const auto add = [&](double x, double y, double nx, double ny) {
            out.push_back({(cx + x) * s.scale, (cy + y) * s.scale, nx / std::hypot(nx, ny), ny / std::hypot(nx, ny)});
        };
        for (int k = 0; k < 4; ++k) { // a corner, then the edge after it
            const double sx = k == 0 || k == 3 ? -1 : 1, sy = k < 2 ? -1 : 1;
            const int arc = static_cast<int>(6 * s.r);
            double px = 0, py = 0, walked = 1; // evenly spaced: the curve is slow near its two ends
            for (int i = 0; i <= 40 * arc; ++i) {
                const double t = std::numbers::pi / 2 * i / (40 * arc), a = k % 2 ? std::numbers::pi / 2 - t : t;
                const double u = std::pow(std::max(std::cos(a), 0.0), 2 / s.power), v = std::pow(std::max(std::sin(a), 0.0), 2 / s.power);
                walked += i ? s.r * std::hypot(u - px, v - py) : 0;
                px = u, py = v;
                if (walked >= 1.0 / 3) {
                    walked = 0;
                    add(sx * (ix + s.r * u), sy * (iy + s.r * v), sx * std::pow(u, s.power - 1), sy * std::pow(v, s.power - 1));
                }
            }
            const double length = 2 * (k % 2 ? iy : ix);
            for (double l = 1.0 / 3; l < length; l += 1.0 / 3)
                k == 0 ? add(l - ix, -iy - s.r, 0, -1) : k == 1 ? add(ix + s.r, l - iy, 1, 0) : k == 2 ? add(ix - l, iy + s.r, 0, 1) : add(-ix - s.r, iy - l, -1, 0);
        }
        return out;
    };
    // The mean level over the five pixels of the rim, then over two points along it: free of the pixel grid.
    const auto rim = [](const std::vector<Pixel>& image, const std::vector<Step>& path) {
        const auto level = [&](int x, int y) { return static_cast<double>(image[static_cast<std::size_t>(y * Monitor::w + x)][1]); };
        std::vector<double> raw(path.size()), out(path.size());
        for (std::size_t i = 0; i < path.size(); ++i)
            for (int k = 0; k <= 20; ++k) {
                const double depth = -1 + 0.25 * k, x = path[i].x - path[i].nx * depth - 0.5, y = path[i].y - path[i].ny * depth - 0.5;
                const int x0 = static_cast<int>(std::floor(x)), y0 = static_cast<int>(std::floor(y));
                const double fx = x - x0, fy = y - y0;
                raw[i] += ((level(x0, y0) * (1 - fx) + level(x0 + 1, y0) * fx) * (1 - fy) + (level(x0, y0 + 1) * (1 - fx) + level(x0 + 1, y0 + 1) * fx) * fy) / 21;
            }
        for (std::size_t i = 0; i < path.size(); ++i)
            for (std::size_t k = 0; k < 7; ++k)
                out[i] += raw[(i + k + path.size() - 3) % path.size()] / 7;
        return out;
    };
    const Monitor night([](int, int) { return Pixel{0, 0, 0, 255}; }), day([](int, int) { return Pixel{128, 128, 128, 255}; });
    for (const auto& s : {Shape{"pill", 60, 60, 360, 46, 23, 4, Profile::balancedOptical, 1.5F}, Shape{"card", 60, 60, 344, 180, 14, 4, Profile::balancedOptical, 1.5F},
                          Shape{"tall card", 60, 60, 420, 480, 14, 4, Profile::focusedSheet, 1.5F}, Shape{"capsule", 60, 60, 220, 64, 32, 2, Profile::balancedOptical, 1.5F}})
        for (const auto style : {Style::darkInk, Style::lightInk}) {
            const bool dark = style == Style::lightInk;
            const Monitor& screen = dark ? night : day;
            const auto i = place(s, style);
            const auto path = outline(s);
            CHECK(gl.prepare(variantFor(i.lens)));
            CacheEntry entry;
            screen.restore(all);
            {
                StateGuard guard;
                CHECK(fill(gl, entry, i.key, screen.target(all)) == Result::ok);
            }
            const auto lit = [&](double px, double py) { // the pointer from the top left corner of the card
                gl.view = {s.scale, pointerLight(s.x + px, s.y + py, s.x + s.w / 2, s.y + s.h / 2, s.w, s.h, restingLight), 1};
                const std::vector<Rect> only{i.paint};
                screen.restore(only);
                {
                    StateGuard guard;
                    CHECK(gl.finish(screen.target(only), i, entry.levels) == Result::ok);
                }
                return rim(screen.read(), path);
            };
            const std::size_t n = path.size(), reach = 135; // 45 points
            double steepest = 0, deepest = 0, jump = 0, range = 1e9;
            for (const auto& [px, py] : {std::pair{40.0, -16.0}, {-12.0, -12.0}, {-16.0, std::min(40.0, s.h / 2)}, {18.0, 14.0}, {-30.0, -200.0}, {-30.0, -500.0}, {s.w + 9, s.h - 10}, {s.w / 2, s.h / 2}}) {
                const auto at = lit(px, py);
                const auto [low, high] = std::ranges::minmax(at);
                const double out = std::hypot(px - std::clamp(px, 0.0, double{s.w}), py - std::clamp(py, 0.0, double{s.h}));
                const double off = out > 0 ? out : std::min({px, py, s.w - px, s.h - py});
                if (off < 40)
                    range = std::min(range, high - low);
                else if (dark && off > 450) // too far away to light anything
                    CHECK(high - low < 5);
                for (std::size_t k = 0; k < n; ++k) {
                    steepest = std::max(steepest, std::abs(at[(k + 18) % n] - at[k])); // over 6 points
                    double before = 0, after = 0; // a notch: brighter on both sides of it
                    for (std::size_t m = 1; m <= reach; m += 3)
                        before = std::max(before, at[(k + n - m) % n]), after = std::max(after, at[(k + m) % n]);
                    deepest = std::max(deepest, std::min(before, after) - at[k]);
                }
            }
            // In steps of a point: round the corner, and over it into the card.
            std::vector<double> last;
            const auto walk = [&](double px, double py) {
                auto now = lit(px, py);
                for (std::size_t k = 0; k < last.size(); ++k)
                    jump = std::max(jump, std::abs(now[k] - last[k]));
                last = std::move(now);
            };
            for (int k = 0; k <= 24; ++k)
                walk(-9 + 0.7 * std::max(k - 12, 0) * 1.4, -9 + 0.7 * std::max(12 - k, 0) * 1.4);
            last.clear();
            for (int k = -12; k <= 22; ++k)
                walk(0.7 * k, 0.7 * k);
            std::printf("  rim light, %s %s: steepest %.1f/255 over 6 pt, deepest notch %.1f, %.1f per point of pointer\n", s.name, dark ? "dark" : "light", steepest, deepest, jump);
            CHECK(!dark || range > 25); // there is a light to follow
            CHECK(steepest < (dark ? 10 : 6.5));
            CHECK(deepest < (dark ? 9.5 : 6.5));
            CHECK(jump < 4);
            StateGuard guard;
            gl.release(entry.levels);
        }
    gl.view = {};
}

// A large sheet is one picture: the slim shader takes over where the blur has its full width and gives what the whole one does,
// to the bit, and nowhere on the way in does a straight line of the backdrop step aside or change its softness at once.
void seamless(GlesPipeline& gl, double tint) {
    const std::vector<Rect> all{{0, 0, Monitor::w, Monitor::h}};
    std::vector<Rect> tiles; // too small for the slim shader
    for (i32 y = 0; y < Monitor::h; y += 60)
        for (i32 x = 0; x < Monitor::w; x += 60)
            tiles.push_back({x, y, x + 60, y + 60});
    const auto text = [](int x, int y) { // a dark terminal: rows of dots
        const bool ink = y % 26 >= 6 && y % 26 < 18 && x % 11 < 6 && (x / 11 * 7 + y / 26 * 5) % 9 != 0 && (x + y) % 3 != 0;
        return ink ? Pixel{220, 220, 220, 255} : Pixel{24, 25, 28, 255};
    };
    const Monitor busy(noisy), terminal(text);
    for (const auto& s : {Shape{"start", 100, 60, 640, 640, 28, 4, Profile::balancedOptical, 1.5F}, Shape{"control center", 700.3, 40.6, 380, 420, 28, 4, Profile::clearLiquid, 1.5F},
                          Shape{"1x", 300, 200, 900, 600, 20, 2, Profile::focusedSheet, 1}, Shape{"2x", 60, 40, 700, 480, 22, 4, Profile::focusedSheet, 2}})
        for (const auto style : {Style::darkInk, Style::lightInk}) {
            const auto i = place(s, style);
            CHECK(gl.prepare(variantFor(i.lens)));
            gl.view = {s.scale, restingLight, 1, tint};
            u64 differ = 0;
            int worst = 0;
            for (const Monitor* screen : {&busy, &terminal}) {
                CacheEntry entry;
                screen->restore(all);
                StateGuard guard;
                CHECK(fill(gl, entry, i.key, screen->target(all)) == Result::ok);
                CHECK(gl.finish(screen->target(all), i, entry.levels) == Result::ok);
                const auto slim = screen->read();
                screen->restore(all);
                CHECK(gl.finish(screen->target(tiles), i, entry.levels) == Result::ok);
                const auto whole = screen->read();
                const auto d = compare(slim, whole);
                differ += d.pixels;
                worst = std::max(worst, d.worst);
                if (screen == &terminal) { // how much is left of the rows of text, in rings from the outline to the middle
                    const auto rows = [&](double depth) {
                        const int x = static_cast<int>((s.x + s.w / 2) * s.scale), y0 = static_cast<int>((s.y + depth) * s.scale);
                        double low = 255, high = 0;
                        for (int y = y0; y < y0 + 52; ++y) {
                            double mean = 0;
                            for (int k = -60; k < 60; ++k)
                                mean += whole[static_cast<std::size_t>(y * Monitor::w + x + k)][1] / 120.0;
                            low = std::min(low, mean);
                            high = std::max(high, mean);
                        }
                        return high - low;
                    };
                    const double middle = rows(s.h / 2);
                    double last = 1e9, jump = 0;
                    for (double depth = 24; depth < 60; depth += 4) {
                        const double now = rows(depth);
                        jump = std::max(jump, last > 1e8 ? 0 : std::abs(now - last));
                        last = now;
                    }
                    std::printf("  tint %.1f, %s %s: rows of text %.1f/255 in the middle, at most %.1f from one ring to the next\n", tint, s.name, style == Style::darkInk ? "light" : "dark", middle, jump);
                    CHECK(middle < (s.scale > 1 ? 6 : 16) * (tint < standardTint ? 2.6 : 1) && jump < 3); // the rows are 26 px apart: at 1x those are huge letters
                }
                gl.release(entry.levels);
            }
            std::printf("  tint %.1f, %s %s: slim and whole shader differ in %llu pixels, worst %d/255\n", tint, s.name, style == Style::darkInk ? "light" : "dark", static_cast<unsigned long long>(differ), worst);
            CHECK(differ == 0);
        }
    gl.view = {};
}

// A panel pops in from 0.95 to 1 in 15 frames. The tile takes a few sizes on the way. The first
// time each is allocated once, later never. Reused levels give the pixels of fresh ones.
void scaleAnimation(GlesPipeline& gl) {
    const std::vector<Rect> all{{0, 0, Monitor::w, Monitor::h}};
    const Monitor reused(noisy), fresh(noisy);
    PaletteBook book;
    GlesPipeline other(book);
    for (const auto& s : {settings, taskbar}) {
        const auto style = Style::darkInk;
        CHECK(gl.prepare(1) && other.prepare(1));
        gl.view = other.view = {s.scale, restingLight, 1};
        {
            StateGuard guard;
            gl.pool.trim();
        }
        for (int open = 0; open < 3; ++open) {
            CacheEntry entry;
            std::vector<std::pair<i32, i32>> sizes;
            const u64 before = gl.pool.allocations();
            u64 differing = 0;
            for (int frame = 0; frame < 15; ++frame) {
                const auto i = place(s, style, 0.95 + 0.05 * frame / 14);
                const std::pair size{i.key.tile.x1 - i.key.tile.x0, i.key.tile.y1 - i.key.tile.y0};
                if (std::ranges::find(sizes, size) == sizes.end())
                    sizes.push_back(size);
                reused.restore(all);
                fresh.restore(all);
                CacheEntry once;
                {
                    StateGuard guard;
                    gl.pool.beginFrame();
                    CHECK(fill(gl, entry, i.key, reused.target(all)) == Result::ok);
                    CHECK(gl.finish(reused.target(all), i, entry.levels) == Result::ok);
                    CHECK(fill(other, once, i.key, fresh.target(all)) == Result::ok);
                    CHECK(other.finish(fresh.target(all), i, once.levels) == Result::ok);
                    other.release(once.levels);
                    other.pool.trim();
                }
                differing += compare(reused.read(), fresh.read()).pixels;
            }
            const u64 made = gl.pool.allocations() - before;
            std::printf("  scale animation, %s, open %d: %llu allocations for %zu tile sizes in 15 frames, %llu pixels differ\n", s.name, open + 1,
                        static_cast<unsigned long long>(made), sizes.size(), static_cast<unsigned long long>(differing));
            CHECK(differing == 0);
            CHECK(open ? made == 0 : made == sizes.size());
            CHECK(gl.pool.peak() <= poolHardLimit);
            StateGuard guard;
            gl.release(entry.levels);
            CHECK(gl.pool.bytes() <= poolSteady);
        }
    }
    gl.view = {};
    CHECK(other.counters.errors == 0);
}

// ---- window accents

struct Picture { // of any size, unlike Canvas
    i32 width, height;
    u32 texture{}, fbo{};
    Picture(i32 w, i32 h, const std::function<Pixel(int, int)>& f) : width(w), height(h) {
        std::vector<Pixel> pixels;
        pixels.reserve(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                pixels.push_back(f(x, y));
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    }
    Picture(const Picture&) = delete;
    Picture& operator=(const Picture&) = delete;
    ~Picture() { glDeleteFramebuffers(1, &fbo); glDeleteTextures(1, &texture); }
    [[nodiscard]] std::vector<Pixel> read() const {
        std::vector<Pixel> out(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, out.data());
        return out;
    }
};

struct Skin { Pixel tabs, bar, ink, page; };
constexpr Skin daySkin{{222, 225, 230, 255}, {255, 255, 255, 255}, {32, 33, 36, 255}, {250, 250, 250, 255}};
constexpr Skin nightSkin{{32, 33, 36, 255}, {53, 54, 58, 255}, {232, 234, 237, 255}, {24, 24, 27, 255}};
constexpr int barHeight = 126, tabHeight = 60; // 84 points at 1.5
// How much of a pixel is ink: rows of strokes two pixels wide with soft flanks, as antialiased text has them, and solid icons.
double inked(int x, int y) {
    const bool text = (y >= 24 && y < 38) || (y >= 86 && y < 100);
    if (text && x % 640 >= 120 && x % 640 < 420) {
        const int k = x % 9;
        return k == 3 || k == 4 ? 1 : k == 2 ? 0.45 : k == 5 ? 0.3 : 0;
    }
    return x % 640 >= 60 && x % 640 < 78 && ((y >= 22 && y < 40) || (y >= 84 && y < 102)) ? 1 : 0;
}
Pixel browser(const Skin& s, int x, int y) {
    if (y >= barHeight)
        return (x * 7 + y * 13) % 11 < 3 ? s.ink : s.page;
    const auto& under = y < tabHeight ? s.tabs : s.bar;
    Pixel out = under;
    for (std::size_t c = 0; c < 3; ++c)
        out[c] = static_cast<unsigned char>(std::lround(under[c] + (s.ink[c] - under[c]) * inked(x, y)));
    return out;
}

// One accent as the plugin does it: glass from what lies behind the window, then over the picture of the window.
struct AccentScene {
    GlesPipeline& gl;
    WindowRegion region;
    float scale;
    i32 width, height;
    AccentRect at;
    Island island;
    FinishBlock look;
    AccentBlock block;
    CacheEntry entry;
    AccentGlass glass;

    AccentScene(GlesPipeline& pipeline, const Picture& desktop, WindowRegion r, bool dark, float s = 1.5F)
        : gl(pipeline), region(r), scale(s), width(desktop.width), height(desktop.height), at(windowAccentRect({0, 0, desktop.width, desktop.height}, r, s)) {
        const auto fixed = [](float v) { return static_cast<i32>(std::lround(v * unit)); };
        island.lens = makeLens({1, 0, 0, fixed(at.width), fixed(at.height), fixed(at.radius), 4 * unit, Style::neutral}, r.profile, 0, {double(at.box.x0), double(at.box.y0), s, s}, 1);
        island.lens.shadowPx = island.lens.shadowDropPx = 0;
        island.paint = at.box;
        const auto f = lensFootprint(island.paint, width, height, island.lens);
        island.key = {{1}, 1, 1, 1, 1, 1, f.tile, f.read};
        gl.view = {s, restingLight, 1};
        look = finishBlock(island.lens, island.paint, f.tile, gl.view, dark ? 1.0F : 0.0F);
        const auto& l = island.lens;
        const auto w = static_cast<float>(width), h = static_cast<float>(height);
        block.v = {Row{l.x + l.w / 2, l.y + l.h / 2, l.w / 2, l.h / 2}, Row{l.radius, l.power, r.tolerance, r.strength}, Row{0, 0, w, h}, Row{0, 0, 1, 1}, Row{0, 0, w, h},
                   Row{0, 2, 1, 1}, Row{r.edge == Edge::left ? 1.0F : r.edge == Edge::right ? 2.0F : 0.0F, 0, 0, s},
                   Row{static_cast<float>(at.box.x0), static_cast<float>(at.box.y0), 1.5F, 0.12F}, Row{dark ? 1.0F : 0.0F, 1, 1, 0}};
        const Rect all{0, 0, width, height};
        StateGuard guard;
        CHECK(fill(gl, entry, island.key, {desktop.fbo, desktop.texture, width, height, std::span{&all, 1}, std::span{&all, 1}}) == Result::ok);
        finish();
    }
    ~AccentScene() {
        gl.release(entry.levels);
        gl.release(glass);
        gl.view = {};
    }
    void finish() {
        const Rect whole{0, 0, at.box.x1 - at.box.x0, at.box.y1 - at.box.y0};
        CHECK(gl.renderAccent(glass, island, entry.levels, look, std::span{&whole, 1}) == Result::ok);
    }
    void over(const Picture& screen, const Picture& window) {
        const Rect all{0, 0, width, height};
        StateGuard guard;
        CHECK(gl.drawAccent({screen.fbo, screen.texture, width, height, {}, std::span{&all, 1}}, std::span{&at.box, 1}, window.texture, glass, block) == Result::ok);
    }
};

// Glass below a window, for one that asks for it and for a rule whose bar is transparent: it ends at the window's
// corners, takes part in its dimming and is the same glass everywhere else.
void belowWindow(GlesPipeline& gl) {
    CHECK(gl.prepareCut(1) && gl.preparedCut(1) && gl.preparedCut(2) && !gl.preparedCut(0));
    constexpr i32 w = 900, h = 600;
    const auto desktop = [](int x, int y) { return noisy(x / 3, y / 3); };
    const Picture behind(w, h, desktop);
    const Rect all{0, 0, w, h};
    const WindowShape shape{{60, 40, 840, 560}, 30, 2.8F, 1};
    std::vector<Rect> tiles; // too small for the slim shader
    for (i32 y = 0; y < h; y += 50)
        for (i32 x = 0; x < w; x += 50)
            tiles.push_back({x, y, x + 50, y + 50});
    for (const auto& strip : {Rect{60, 40, 330, 560}, Rect{60, 40, 840, 109}, Rect{100, 80, 800, 520}})
        for (const bool dark : {false, true}) {
            const auto fixed = [](i32 v) { return static_cast<Fixed>(v / 1.5F * unit); };
            Island island;
            island.lens = makeLens({1, fixed(strip.x0), fixed(strip.y0), fixed(strip.x1 - strip.x0), fixed(strip.y1 - strip.y0), 0, 4 * unit, dark ? Style::lightInk : Style::darkInk},
                                   Profile::balancedOptical, 0, {0, 0, 1.5, 1.5}, 1.0F);
            island.lens.shadowPx = island.lens.shadowDropPx = 0;
            island.paint = strip;
            const auto f = lensFootprint(strip, w, h, island.lens);
            island.key = {{1}, 1, 1, 1, 1, 1, f.tile, f.read};
            gl.view = {1.5F, restingLight, 1};
            const auto look = finishBlock(island.lens, strip, f.tile, gl.view, dark ? 1.0F : 0.0F);
            CacheEntry entry;
            StateGuard guard;
            CHECK(fill(gl, entry, island.key, {behind.fbo, behind.texture, w, h, std::span{&all, 1}, std::span{&all, 1}}) == Result::ok);
            const auto drawn = [&](const FinishBlock& block, Region parts, bool plate = false) {
                const Picture screen(w, h, desktop);
                CHECK(gl.finishWithBlock({screen.fbo, screen.texture, w, h, {}, parts}, island, plate ? Pyramid{} : entry.levels, block) == Result::ok);
                return screen.read();
            };
            const Region whole{&all, 1};
            const auto before = behind.read(), free = drawn(look, whole), cut = drawn(cutTo(look, strip, shape), whole), tiled = drawn(cutTo(look, strip, shape), tiles),
                       plate = drawn(cutTo(look, strip, shape), whole, true);
            auto half = shape;
            half.light = 0.5F;
            const auto dimmed = drawn(cutTo(look, strip, half), whole);
            u64 leaked = 0, wrong = 0, edge = 0;
            int apart = 0, dim = 0;
            for (i32 y = 0; y < h; ++y)
                for (i32 x = 0; x < w; ++x) {
                    const auto n = static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x);
                    const double cx = std::max({shape.box.x0 + 30 - (x + 0.5), (x + 0.5) - (shape.box.x1 - 30), 0.0}), cy = std::max({shape.box.y0 + 30 - (y + 0.5), (y + 0.5) - (shape.box.y1 - 30), 0.0});
                    const double out = std::pow(std::pow(cx, 2.8) + std::pow(cy, 2.8), 1 / 2.8) - 30; // px beyond the corner
                    const bool inside = x >= strip.x0 && y >= strip.y0 && x < strip.x1 && y < strip.y1;
                    if (!inside || out > 1.5)
                        leaked += (cut[n] != before[n]) + (tiled[n] != before[n]) + (plate[n] != before[n]) + (dimmed[n] != before[n]);
                    else if (out < -1.5) {
                        wrong += cut[n] != free[n];
                        for (std::size_t c = 0; c < 3; ++c)
                            dim = std::max(dim, std::abs(dimmed[n][c] - (free[n][c] + 1) / 2));
                    } else
                        ++edge;
                    for (std::size_t c = 0; c < 4; ++c)
                        apart = std::max(apart, std::abs(cut[n][c] - tiled[n][c]));
                }
            std::printf("  below a window, %d x %d px, %s: %llu px leaked, %llu px changed inside, slim shader within %d/255, dimmed within %d/255\n", strip.x1 - strip.x0, strip.y1 - strip.y0,
                        dark ? "dark" : "light", static_cast<unsigned long long>(leaked), static_cast<unsigned long long>(wrong), apart, dim);
            CHECK(leaked == 0 && wrong == 0 && apart <= 1 && dim <= 1);
            CHECK(edge > 0 || strip.x0 == 100);
            CHECK(free != before && plate != before);
            gl.release(entry.levels);
        }
    gl.view = {};
}

// The light on the rim goes around the very corner one sees: of a window with a bar at its top, and of a panel. Measured is how
// deep below the outline the line of light lies, in the corner and along the straight edge.
void rimInCorner(GlesPipeline& gl) {
    constexpr i32 w = 700, h = 400;
    const auto flat = [](int, int) { return Pixel{60, 60, 60, 255}; };
    const Picture behind(w, h, flat);
    const Rect all{0, 0, w, h};
    const Region whole{&all, 1};
    const WindowShape window{{60, 40, 640, 380}, 20, 2.8F, 1};
    struct Case {
        const char* name;
        Rect box;
        float radius, power;
        bool follow, cut;
    };
    for (const auto& c : {Case{"window bar, square as before", {60, 40, 640, 166}, 0, 4, false, true}, Case{"window bar", {60, 40, 640, 166}, 0, 4, true, true},
                          Case{"panel 26", {60, 40, 640, 380}, 26 * 1.528F * 1.5F, 3.26F, false, false}, Case{"bar capsule", {60, 40, 640, 103}, 31.5F, 2, false, false}}) {
        Island island;
        auto& l = island.lens;
        l = makeLens({1, 0, 0, static_cast<Fixed>((c.box.x1 - c.box.x0) / 1.5F * unit), static_cast<Fixed>((c.box.y1 - c.box.y0) / 1.5F * unit), 0, 4 * unit, Style::lightInk}, Profile::balancedOptical, 0,
                     {double(c.box.x0), double(c.box.y0), 1.5, 1.5}, 1.0F);
        l.shadowPx = l.shadowDropPx = 0;
        l.radius = c.radius;
        l.power = c.power;
        if (c.follow)
            followWindow(l, window);
        CHECK(c.follow == (l.windowCorners == 3));
        island.paint = c.box;
        const auto f = lensFootprint(island.paint, w, h, l);
        island.key = {{1}, 1, 1, 1, 1, 1, f.tile, f.read};
        CacheEntry entry;
        StateGuard guard;
        CHECK(gl.prepare(variantFor(l)) && fill(gl, entry, island.key, {behind.fbo, behind.texture, w, h, whole, whole}) == Result::ok);
        const auto lit = [&](float catchlight) { // with the pointer in the corner, and without its light
            const View view{1.5F, {-l.w / 3 + 12, -l.h / 3 + 12}, catchlight};
            auto block = finishBlock(l, island.paint, f.tile, view, 1.0F);
            const Picture screen(w, h, flat);
            CHECK(gl.finishWithBlock({screen.fbo, screen.texture, w, h, {}, whole}, island, entry.levels, c.cut ? cutTo(block, island.paint, window) : block) == Result::ok);
            return screen.read();
        };
        const auto on = lit(1), off = lit(0);
        const auto gain = [&](double x, double y) { // between the four pixels around it
            const int i = static_cast<int>(std::floor(x - 0.5)), j = static_cast<int>(std::floor(y - 0.5));
            const double u = x - 0.5 - i, v = y - 0.5 - j;
            const auto at = [&](int a, int b) { const auto n = static_cast<std::size_t>(b) * w + static_cast<std::size_t>(a); return double(on[n][1]) - off[n][1]; };
            return (1 - v) * ((1 - u) * at(i, j) + u * at(i + 1, j)) + v * ((1 - u) * at(i, j + 1) + u * at(i + 1, j + 1));
        };
        const auto line = [&](double x, double y, double nx, double ny) { // where the light is, below the outline
            double sum = 0, depth = 0;
            for (double d = -2; d < 5; d += 0.1) {
                const double g = std::max(gain(x - nx * d, y - ny * d), 0.0);
                sum += g, depth += g * d;
            }
            return std::pair{sum > 0 ? depth / sum : 99, sum / 10};
        };
        const double r = c.cut ? window.radius : c.radius, p = c.cut ? window.power : c.power;
        const auto edge = line(c.box.x0 + r + 6, c.box.y0, 0, -1);
        double off_by = 0, least = 1e9;
        for (double a = 10; a <= 80; a += 5) {
            const double cs = std::cos(a * std::numbers::pi / 180), sn = std::sin(a * std::numbers::pi / 180), k = r / std::pow(std::pow(cs, p) + std::pow(sn, p), 1 / p);
            const double gx = std::pow(k * cs / r, p - 1), gy = std::pow(k * sn / r, p - 1), g = std::hypot(gx, gy);
            const auto here = line(c.box.x0 + r - k * cs, c.box.y0 + r - k * sn, -gx / g, -gy / g);
            off_by = std::max(off_by, std::abs(here.first - edge.first));
            least = std::min(least, here.second / edge.second);
        }
        std::printf("  rim light in the corner, %s: at most %.2f px from where it is along the edge, at least %.0f%% as much of it\n", c.name, off_by, 100 * least);
        CHECK((off_by < 0.5 && least > 0.6) == (c.follow || !c.cut));
        gl.release(entry.levels);
    }
    gl.view = {};
}

void windowAccent(GlesPipeline& gl) {
    CHECK(gl.prepareAccent());
    if (!gl.error().empty())
        std::printf("  %s\n", gl.error().c_str());
    constexpr i32 w = 1920, h = 600;
    const auto ratio = [](double a, double b) { return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05); };
    const auto desktop = [](int x, int y) { return noisy(x / 3, y / 3); };
    const Picture behind(w, h, desktop);
    for (const bool dark : {false, true})
        for (const float inset : {0.0F, 6.0F}) {
            const auto& skin = dark ? nightSkin : daySkin;
            const auto show = [&](int x, int y) { return browser(skin, x, y); };
            const Picture window(w, h, show), screen(w, h, show);
            WindowRegion r;
            r.size = 84 - inset;
            r.inset = inset;
            r.radius = 12;
            AccentScene scene(gl, behind, r, dark);
            scene.over(screen, window);
            const auto before = window.read(), after = screen.read();
            const auto& b = scene.at.box;
            u64 outside = 0, flat = 0, turned = 0, ink = 0, kept = 0;
            double worst = 99, shift = 0;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    const auto n = static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x);
                    const int d = std::max({std::abs(after[n][0] - before[n][0]), std::abs(after[n][1] - before[n][1]), std::abs(after[n][2] - before[n][2])});
                    CHECK(after[n][3] == 255 || y < b.y1);
                    if (x < b.x0 || y < b.y0 || x >= b.x1 || y >= b.y1) {
                        outside += d != 0;
                        continue;
                    }
                    if (x < b.x0 + 30 || x >= b.x1 - 30 || y < b.y0 + 6 || y >= b.y1 - 6)
                        continue;
                    if (inked(x, y) == 1) {
                        ++ink;
                        kept += d <= 2;
                        for (const int side : {-3, 3}) { // against the glass right beside the stroke
                            const auto m = n + static_cast<std::size_t>(side);
                            if (inked(x + side, y) == 0)
                                worst = std::min(worst, ratio(luma(after[n]), luma(after[m])));
                        }
                    } else if (inked(x - 3, y) + inked(x - 2, y) + inked(x - 1, y) + inked(x, y) + inked(x + 1, y) + inked(x + 2, y) + inked(x + 3, y) == 0 &&
                               std::abs(y - tabHeight) > 3 && inked(x, y - 3) + inked(x, y + 3) == 0) {
                        ++flat;
                        turned += d >= 3;
                        shift += d;
                    }
                }
            std::printf("  window accent, %s, inset %.0f: %.1f/255 mean change of the flat bar (%.1f%% of it), ink kept %.1f%%, worst contrast %.1f : 1, %llu px changed outside\n",
                        dark ? "dark" : "light", double(inset), shift / static_cast<double>(flat), 100.0 * static_cast<double>(turned) / static_cast<double>(flat), 100.0 * static_cast<double>(kept) / static_cast<double>(ink), worst,
                        static_cast<unsigned long long>(outside));
            CHECK(outside == 0);
            CHECK(shift / static_cast<double>(flat) > 6);
            CHECK(kept == ink);
            CHECK(worst >= 4.5);

            // What the readback says decides how light or dark the glass is.
            {
                StateGuard guard;
                CHECK(gl.sampleAccent(1, window.texture, scene.block) && gl.submitLuma(21, 0));
            }
            const auto read = awaitLuma(gl);
            CHECK(read.size() == 1 && read[0].owner == 21 && read[0].cells.size() == 1);
            const double expected = (skin.tabs[1] + skin.bar[1]) / 2.0 / 255;
            CHECK(read.size() == 1 && std::abs(double(read[0].cells[0].luma) - expected) < 0.04);

            // A turned light: only the rim is finished again, and it equals glass finished whole.
            gl.view.light = pointerLight(400, 40, scene.at.width / 2, 42, scene.at.width, 84, restingLight);
            scene.look = finishBlock(scene.island.lens, scene.island.paint, scene.island.key.tile, gl.view, dark ? 1.0F : 0.0F);
            auto rims = rimRegion(scene.look, scene.island.paint);
            for (auto& s : rims)
                s = {s.x0 - b.x0, s.y0 - b.y0, s.x1 - b.x0, s.y1 - b.y0};
            const Picture partly(w, h, show), whole(w, h, show);
            { StateGuard guard; CHECK(gl.renderAccent(scene.glass, scene.island, scene.entry.levels, scene.look, rims) == Result::ok); }
            scene.over(partly, window);
            { StateGuard guard; scene.finish(); }
            scene.over(whole, window);
            CHECK(partly.read() == whole.read() && partly.read() != after);

            // The corners of the window stay cut, and an invisible window gets nothing.
            scene.block.v[AccentBlock::cut] = {40, 2, 1, 1};
            const Picture cut(w, h, show);
            scene.over(cut, window);
            CHECK(cut.read()[0] == before[0] && cut.read()[4 * w + 4] == before[4 * w + 4]);
            scene.block.v[AccentBlock::cut] = {0, 2, 0, 1};
            const Picture none(w, h, show);
            scene.over(none, window);
            CHECK(none.read() == before);
        }

    { // a bar without any flat color, such as a photo, keeps every pixel but the light on the rim
        const Picture window(w, h, desktop), screen(w, h, desktop);
        WindowRegion r;
        r.size = 84;
        r.radius = 12;
        AccentScene scene(gl, behind, r, false);
        scene.over(screen, window);
        const auto before = window.read(), after = screen.read();
        u64 changed = 0;
        for (std::size_t n = 0; n < before.size(); ++n)
            changed += before[n] != after[n];
        std::printf("  a bar without a background of its own: %.2f%% of it changed\n", 100.0 * static_cast<double>(changed) / static_cast<double>(scene.at.box.area()));
        CHECK(static_cast<double>(changed) < 0.2 * static_cast<double>(scene.at.box.area()));
    }
    for (const bool right : {false, true}) { // a strip that is wider than the sidebar is: the content below it is none
        const int real = 225, strip = 270; // px
        const auto show = [&](int x, int y) {
            const int in = right ? w - 1 - x : x;
            return in >= real ? Pixel{255, 255, 255, 255} : in > 30 && in < 60 && y % 40 < 12 ? Pixel{35, 38, 41, 255} : Pixel{239, 240, 241, 255};
        };
        const Picture window(w, h, show), screen(w, h, show);
        WindowRegion r;
        r.edge = right ? Edge::right : Edge::left;
        r.size = strip / 1.5F;
        AccentScene scene(gl, behind, r, false);
        scene.over(screen, window);
        const auto before = window.read(), after = screen.read();
        u64 content = 0, glass = 0;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const auto n = static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x);
                (( right ? w - 1 - x : x) >= real ? content : glass) += before[n] != after[n];
            }
        CHECK(content == 0 && glass > real * h * 7 / 10);
    }
    // GPU time of a browser's bar on a 1920 px wide screen at 1.5x
    const auto gen = reinterpret_cast<PFNGLGENQUERIESEXTPROC>(eglGetProcAddress("glGenQueriesEXT"));
    const auto from = reinterpret_cast<PFNGLBEGINQUERYEXTPROC>(eglGetProcAddress("glBeginQueryEXT"));
    const auto to = reinterpret_cast<PFNGLENDQUERYEXTPROC>(eglGetProcAddress("glEndQueryEXT"));
    const auto get = reinterpret_cast<PFNGLGETQUERYOBJECTUI64VEXTPROC>(eglGetProcAddress("glGetQueryObjectui64vEXT"));
    const auto* const extensions = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    if (!extensions || !std::strstr(extensions, "GL_EXT_disjoint_timer_query") || !gen || !from || !to || !get) {
        std::printf("  no GPU timer\n");
        return;
    }
    const Picture window(w, h, [](int x, int y) { return browser(nightSkin, x, y); }), screen(w, h, [](int x, int y) { return browser(nightSkin, x, y); });
    WindowRegion r;
    r.size = 84;
    r.radius = 12;
    AccentScene scene(gl, behind, r, true);
    auditErrors = false;
    const auto time = [&](const char* name, const std::function<void()>& work) {
        GLuint query{};
        gen(1, &query);
        double best = 1e9;
        for (int k = 0; k < 12; ++k) { // the clock of an idle GPU has to come up first
            constexpr int often = 40;
            from(GL_TIME_ELAPSED_EXT, query);
            for (int n = 0; n < often; ++n)
                work();
            to(GL_TIME_ELAPSED_EXT);
            GLuint64 ns{};
            get(query, GL_QUERY_RESULT, &ns);
            best = std::min(best, static_cast<double>(ns) / often / 1000);
        }
        std::printf("  GPU, 1920 x 126 px accent, %-34s %6.1f us\n", name, best);
        return best;
    };
    const Rect all{0, 0, w, h};
    const Target source{behind.fbo, behind.texture, w, h, std::span{&all, 1}, std::span{&all, 1}};
    auto rims = rimRegion(scene.look, scene.island.paint);
    StateGuard guard;
    const double shown = time("over the window (every repaint)", [&] { (void)gl.drawAccent({screen.fbo, screen.texture, w, h, {}, std::span{&all, 1}}, std::span{&scene.at.box, 1}, window.texture, scene.glass, scene.block); });
    time("rim for a turned light", [&] { (void)gl.renderAccent(scene.glass, scene.island, scene.entry.levels, scene.look, rims); });
    time("whole glass finished again", [&] { scene.finish(); });
    time("D1 and D2 for a new backdrop", [&] { (void)fill(gl, scene.entry, scene.island.key, source); });
    CHECK(shown < 4000); // no more than that it is no accident, whatever renders this
    auditErrors = true;
}

} // namespace

// What lies over a picture goes out of focus by what is asked for, evenly from nothing on. The picture itself never does.
void defocus(GlesPipeline& gl, GLenum format) { // of the screen
    CHECK(gl.prepare(0));
    const Canvas sample([](int, int) { return Pixel{}; }, format);
    std::printf("  a screen with %d bits of alpha\n", sample.alphaBits());
    CHECK(sample.alphaBits() == (format == GL_RGB8 ? 0 : 8));
    constexpr std::array sigmas{0.5F, 1.0F, 1.95F, 3.0F, 4.0F, 6.0F, 8.0F, 11.0F, 15.0F};
    // `over` is the picture `below` with what was drawn on it, and its alpha how much of that there is
    const auto blurred = [&](const std::function<Pixel(int, int)>& over, const std::function<Pixel(int, int)>& below, float sigma) {
        Canvas layer(over), screen(below, format);
        StateGuard guard;
        CHECK(gl.defocus({screen.fbo, screen.texture, W, H, everything, everything}, layer.texture, sigma) == Result::ok);
        return screen.read();
    };
    const auto noise = [](int x, int y) {
        const auto n = static_cast<unsigned char>((x * 7919 + y * 104729 + x * y * 31) % 251);
        return Pixel{n, static_cast<unsigned char>(250 - n), static_cast<unsigned char>(n / 2), 255};
    };
    const auto edge = [](int x, int) { return x < W / 2 ? Pixel{20, 20, 20, 255} : Pixel{220, 220, 220, 255}; };
    CHECK(blurred(edge, noise, 0) == Canvas(edge).read());
    double last = 0;
    for (const float sigma : sigmas) {
        const auto out = blurred(edge, noise, sigma);
        // The edge's slope is the kernel. Of many rows, or the noise against banding would count far out.
        double sum = 0, mean = 0, square = 0, steepest = 0;
        const int reach = static_cast<int>(4 * sigma) + 5;
        for (int x = W / 2 - reach; x < W / 2 + reach; ++x) {
            double d = 0;
            for (int y = 50; y < 350; ++y)
                d += (at(out, x + 1, y)[1] - at(out, x, y)[1]) / 300.0;
            sum += d;
            mean += d * (x + 1);
            square += d * (x + 1) * (x + 1);
            steepest = std::max(steepest, d);
        }
        mean /= sum;
        const double measured = std::sqrt(std::max(0.0, square / sum - mean * mean));
        std::printf("  out of focus by %.2f: measured %.2f, steepest %.1f\n", double(sigma), measured, steepest);
        CHECK(measured > last && std::abs(measured - sigma) < 0.12 * sigma + 0.35 && std::abs(mean - W / 2) < 0.5);
        last = measured;
    }
    const auto plain = blurred([](int, int) { return Pixel{31, 32, 34, 255}; }, noise, 15);
    for (const auto& p : plain)
        CHECK(std::abs(p[0] - 31) <= 1 && std::abs(p[1] - 32) <= 1 && std::abs(p[2] - 34) <= 1 && p[3] == 255);

    // Nothing was drawn over it, or something that lets half of it through: every pixel of the picture is as sharp as before
    const auto bare = [&](int x, int y) { auto p = noise(x, y); p[3] = 0; return p; };
    const auto inside = [](int x, int y) { return x > 100 && x < 300 && y > 100 && y < 300; };
    for (const float sigma : sigmas) {
        int worst = 0, apart = 0;
        const auto untouched = blurred(bare, noise, sigma);
        const auto through = blurred([&](int x, int y) {
            auto p = bare(x, y);
            if (inside(x, y))
                p = {static_cast<unsigned char>((p[0] + 201) / 2), static_cast<unsigned char>((p[1] + 41) / 2), static_cast<unsigned char>((p[2] + 11) / 2), 128};
            return p;
        }, noise, sigma);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const auto want = noise(x, y), got = at(untouched, x, y), mixed = at(through, x, y);
                for (std::size_t c = 0; c < 3; ++c)
                    worst = std::max(worst, std::abs(got[c] - want[c]));
                CHECK(got[3] == 255 && mixed[3] == 255);
                if (x > 180 && x < 220 && y > 180 && y < 220)
                    apart = std::max({apart, std::abs(mixed[0] - (want[0] + 201) / 2), std::abs(mixed[1] - (want[1] + 41) / 2), std::abs(mixed[2] - (want[2] + 11) / 2)});
            }
        if (worst > 0 || apart > 2)
            std::printf("  at %.2f the picture is off by %d, and through a window by %d\n", double(sigma), worst, apart);
        CHECK(worst <= (sigma < 1.95F) && apart <= 2); // below that the sharp screen is blended in, in its own eight bits
    }

    // The alpha begins at nothing, and fades with what was drawn
    const auto flat = [](int, int) { return Pixel{200, 100, 0, 255}; };
    Canvas screen([](int, int) { return Pixel{1, 2, 3, 4}; }), ground(noise, format), picture(flat);
    const Target target{screen.fbo, screen.texture, W, H, everything, everything};
    StateGuard guard;
    CHECK(gl.layer(target, ground.texture) == Result::ok);
    const auto begun = screen.read();
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            CHECK(at(begun, x, y) == bare(x, y));
    for (const GLenum poor : {GL_RGB8, GL_RGB10_A2}) { // two bits do not do
        const Canvas none(noise, poor);
        CHECK(gl.layer({none.fbo, none.texture, W, H, everything, everything}, ground.texture) == Result::unavailable);
    }
    const std::array<float, 4> drawn{0, 1, 0, 1};
    glBindFramebuffer(GL_FRAMEBUFFER, screen.fbo);
    glClearBufferfv(GL_COLOR, 0, drawn.data());
    CHECK(gl.fade(target, picture.texture, 0.25F, true) == Result::ok);
    const auto once = at(screen.read(), 7, 9);
    CHECK(std::abs(once[0] - 50) <= 1 && std::abs(once[1] - 216) <= 1 && once[2] == 0 && std::abs(once[3] - 191) <= 1);
    CHECK(gl.fade(target, picture.texture, 0.5F, false) == Result::ok);
    CHECK(std::abs(at(screen.read(), 7, 9)[0] - 125) <= 1 && at(screen.read(), 7, 9)[3] == once[3]);
    // All of it, as on the way into the lock: the picture, a window on it that is half gone, and the blur. Without the memory for
    // one the window is there all the same.
    const auto locked = [&](float sigma) {
        Canvas output(noise, format), over([](int, int) { return Pixel{}; });
        const Target layer{over.fbo, over.texture, W, H, everything, everything};
        CHECK(gl.layer(layer, output.texture) == Result::ok);
        const std::array<float, 4> white{1, 1, 1, 1};
        glBindFramebuffer(GL_FRAMEBUFFER, over.fbo);
        glEnable(GL_SCISSOR_TEST);
        glScissor(100, 100, 300, 200);
        glClearBufferfv(GL_COLOR, 0, white.data());
        glDisable(GL_SCISSOR_TEST);
        CHECK(gl.fade(layer, output.texture, 0.5F, true) == Result::ok);
        const auto result = gl.defocus({output.fbo, output.texture, W, H, everything, everything}, over.texture, sigma);
        return std::pair{result, output.read()};
    };
    const auto limit = gl.pool.limit();
    const auto [sharpened, sharp] = locked(0);
    const auto [softened, soft] = locked(6);
    gl.pool.beginFrame(); // what the last one had may go
    gl.pool.setLimit(1);
    const auto [refused, same] = locked(6);
    gl.pool.setLimit(limit);
    CHECK(sharpened == Result::ok && softened == Result::ok && refused == Result::overBudget && same == sharp);
    int far = 0, inner = 0;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const bool off = x < 70 || x >= 430 || y < 70 || y >= 330, in = x >= 130 && x < 370 && y >= 130 && y < 270;
            for (std::size_t c = 0; c < 3; ++c) {
                const int want = in ? (noise(x, y)[c] + 255) / 2 : noise(x, y)[c];
                if (off || in)
                    (off ? far : inner) = std::max(off ? far : inner, std::abs(at(soft, x, y)[c] - want));
            }
        }
    const auto rise = [&](const std::vector<Pixel>& p) { // of the window, from two pixels before its rim to two behind it
        std::array<double, 2> sum{}, most{};
        for (int y = 130; y < 270; ++y)
            for (std::size_t side = 0; side < 2; ++side) {
                const int x = side ? 102 : 97;
                sum[side] += at(p, x, y)[1] - noise(x, y)[1];
                most[side] += 255 - noise(x, y)[1];
            }
        return sum[1] / most[1] - sum[0] / most[0];
    };
    const double wanted = 0.5 * std::erf(2.5 / (6 * std::numbers::sqrt2)); // half of it is left, and that is what a sigma of 6 makes of it
    std::printf("  into the lock: the picture is off by %d, below the window by %d, whose rim rises by %.3f, and sharp by %.3f (wanted %.3f and 0.5)\n", far, inner,
                rise(soft), rise(sharp), wanted);
    CHECK(far == 0 && inner <= 2 && std::abs(rise(sharp) - 0.5) < 0.01 && std::abs(rise(soft) - wanted) < 0.15 * wanted);

    // And nothing of it is left for whoever draws next
    std::array<GLint, 4> blend{};
    glGetIntegerv(GL_BLEND_SRC_RGB, &blend[0]);
    glGetIntegerv(GL_BLEND_DST_RGB, &blend[1]);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &blend[2]);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &blend[3]);
    CHECK((blend == std::array<GLint, 4>{GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA}));
}

int main(int argc, char** argv) {
    const bool accentsOnly = argc > 1 && !std::strcmp(argv[1], "accents"); // for a quick look
    const auto getDisplay = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(eglGetProcAddress("eglGetPlatformDisplayEXT"));
    const EGLDisplay display = getDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
    eglInitialize(display, nullptr, nullptr);
    eglBindAPI(EGL_OPENGL_ES_API);
    const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 2, EGL_NONE};
    const EGLContext context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
    if (!eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context)) {
        std::printf("no GLES 3.2 context\n");
        return 1;
    }
    std::printf("  %s\n", reinterpret_cast<const char*>(glGetString(GL_RENDERER)));
    glDisable(GL_DITHER);
    {
        PaletteBook book;
        GlesPipeline gl(book);
        auditErrors = true; // the plugin asks after setup only
        if (accentsOnly) {
            belowWindow(gl);
            rimInCorner(gl);
            windowAccent(gl);
            return report("gl");
        }
        iprParity(gl);
        for (const double tint : {0.0, 0.5, 1.0})
            contrast(gl, tint);
        edges(gl);
        frost(gl);
        pointerOrbit(gl);
        bevelCatchlight(gl);
        rimRepaint(gl);
        rimContinuity(gl);
        for (const double tint : {0.0, 0.5, 1.0})
            seamless(gl, tint);
        scaleAnimation(gl);
        perCardOpacityFade(gl);
        lightToDark(gl);
        backdropLuma(gl);
        defocus(gl, GL_RGBA8);
        defocus(gl, GL_RGB8);
        belowWindow(gl);
        rimInCorner(gl);
        windowAccent(gl);
        stateGuard(gl);
        CHECK(gl.counters.errors == 0);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glColorMask(1, 1, 1, 1);
    glBindSampler(1, 0);
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(display, context);
    eglTerminate(display);
    return report("gl");
}
