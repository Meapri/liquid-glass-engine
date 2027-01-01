#pragma once

// Portable half of the plugin: decoding, ownership, palette math, the FBO
// ledger. No Hyprland, Wayland, Lua or GLES types. See DESIGN.hpp.
#include "DESIGN.hpp"

#include <array>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace lumen::glass {

// 32-byte little-endian records, any alignment. False on a bad length.
[[nodiscard]] bool decodeCards(const void* data, std::size_t bytes, std::vector<Card>& out) noexcept;

// ---- palette -------------------------------------------------------------

using Rgb = std::array<float, 3>;

struct Tone { // display-linear, except sigma and guard
    Rgb container{}, rim{}, caustic{}, sigma{};
    float guard{};
    bool operator==(const Tone&) const = default;
};
struct Palette {
    std::string revision{};
    bool isLight{true};
    Tone light{}, dark{};
    bool operator==(const Palette&) const = default;
};
[[nodiscard]] float decodeSrgb(float encoded) noexcept;
[[nodiscard]] bool parseHex(std::string_view text, Rgb& linear) noexcept; // "#rrggbb"
[[nodiscard]] Palette defaultPalette();                                   // neutral crystal, even before Lua configures the plugin
[[nodiscard]] const char* invalidReason(const Palette&) noexcept;         // nullptr when usable

// Revisions are interned to a token. Token 0 always means "the active one".
class PaletteBook {
  public:
    PaletteBook();
    u64 publish(Palette); // returns the token, reuses it when nothing changed
    [[nodiscard]] u64 find(std::string_view revision) const noexcept; // 0 = unknown
    [[nodiscard]] const Palette& get(u64 token) const noexcept;
    [[nodiscard]] const Palette& active() const noexcept { return entries_.back().palette; }
    [[nodiscard]] u64 activeToken() const noexcept { return entries_.back().token; }

  private:
    struct Entry {
        u64 token{};
        Palette palette;
    };
    std::vector<Entry> entries_; // newest last, at most eight
    u64 next_{1};
};

// ---- optics --------------------------------------------------------------

// UiUi's material recipe and IPR's glass, ported 1:1 (MIT, ktiays, see
// LICENSE.uiui-ipr). Lengths are points: a card's logical px, 1 pt = View::scale px.
struct ResolvedGlass {
    double gradientOvalization{};
    double innerRefractionAmount{}, innerRefractionHeight{};
    double outerRefractionAmount{}, outerRefractionHeight{}, outerRefractionDistance{}, outerRefractionOpacity{};
    double blurRadius{}, blurDistance{}, blurDistance1{};
    double blurOpacity0{}, blurOpacity1{}, blurOpacity2{}, blurOpacity3{};
    double blurFillRadius{}, blurFillRimRadius{}, blurFillDepth{}; // from the rim's radius at the outline to its own that deep in
    double blurFillDarkenOpacity{}, blurFillLightenOpacity{}, blurFillNormalOpacity{};
    double faceWhite{1}, faceBlack{}, faceSaturation{1}, faceFillOpacity{}, faceFillWhite{1}, faceOpacity{};
    double faceMaxLuminance{1};
    double bleed{}, bleedBlurRadius{}, bleedOpacity{}, bleedDistance{};
    double bleedWhite{1}, bleedBlack{}, bleedSaturation{1};
    double bleedDarkenBlend{1}; // 1: dark parts take less of it, 0: bright parts do
    double ringShadowWidth{}, ringShadowBlurRadius{}, ringShadowOffset{}, ringShadowOpacity{}, ringShadowMask{1};
    double shadowOpacity{}, shadowRadius{}, shadowOffset{}; // the drop shadow, of UiUi's black at 0.3
    double lightingAmount{}, lightingHeight{}, lightingSpread{}, lightingOffset{}, lightingColorBias{-0.3};
    double highlightSpread{};
    double aberrationAmount{}, aberrationHeight{}, aberrationAngle{};
};
// The one glass of every card, whatever its profile. Geometry, bleed, shadow and light are UiUi's Regular, number by number.
// Ours are the blur, without a seam between rim and middle, and a face that lets more of the backdrop through.
// How dense all glass is: 0 clear, 0.5 as Apple has it, 1 tinted.
inline constexpr double standardTint = 0.5;
[[nodiscard]] constexpr bool validTint(double tint) noexcept { return tint >= 0 && tint <= 1; } // not NaN either
// Floating chrome (bar, OSD, bubbles) leans toward Clear while still following the user's glass_tint slider:
// 0 -> 0 (pure clear), 0.5 -> 0.05 (crystal clear macOS 26 dock feel), 1 -> 0.5 (standard regular).
[[nodiscard]] constexpr double clearLayerTint(double globalTint) noexcept {
    const double t = validTint(globalTint) ? globalTint : standardTint;
    return t <= standardTint ? t * 0.10 : 0.05 + (t - standardTint) * 0.90;
}
[[nodiscard]] ResolvedGlass resolveGlass(double width, double height, bool dark, double displayScale, double tint = standardTint) noexcept;
// Light glass at 0 and dark glass at 1, both to the bit. In between every length, weight and angle is on its way.
[[nodiscard]] ResolvedGlass interpolateGlass(const ResolvedGlass& light, const ResolvedGlass& dark, double darkMix) noexcept;

using Row = std::array<float, 4>; // three weights and a bias
[[nodiscard]] std::array<Row, 3> yccComposite(float white, float black, float saturation, float fillWhite, float fillAlpha) noexcept;

// What a lens does not carry: the scale of its points and the light on it.
using Direction = std::array<float, 2>; // from the card's centre to the light, in points, y down
inline constexpr Direction restingLight{-1e4F, -1e4F}; // far off the top left corner
struct View {
    float scale{1.0F};
    Direction light{restingLight};
    float catchlight{1.0F}; // 0 leaves IPR's own rim, which the parity test compares
    double tint{standardTint};
    bool operator==(const View&) const = default;
};
// The light a pointer casts on a card, all in points. Up to half of `lightReach` off its box
// the light is where the pointer is. Beyond, it nears `lightReach` ever more slowly, so far
// moves change little and the finish shader still knows near from far. Keeps `last` for a pointer that is nowhere.
inline constexpr double lightReach = 240;
[[nodiscard]] Direction pointerLight(double pointerX, double pointerY, double centerX, double centerY, double width,
                                     double height, Direction last) noexcept;
inline constexpr float lightStep = 0.5F; // points, smaller moves do not repaint
[[nodiscard]] bool turned(Direction from, Direction to) noexcept;

// Committed surface coordinates to monitor pixels.
struct Mapping {
    double x{}, y{}, sx{1.0}, sy{1.0};
    [[nodiscard]] float scale() const noexcept { return static_cast<float>(sx < sy ? sx : sy); }
};
[[nodiscard]] Lens makeLens(const Card&, Profile, u64 palette, const Mapping&, float opacity) noexcept;
[[nodiscard]] Rect cardBox(const Lens&, Rect clip) noexcept;  // the card, its fringe and the outer contour
// The card box and the drop shadow around it: all a card paints. The shadow reads no backdrop, so what is
// sampled, measured or lit by the pointer stays with the card box. Empty as soon as that one is.
[[nodiscard]] Rect paintBox(const Lens&, Rect clip) noexcept;
[[nodiscard]] i32 displacement(const Lens&) noexcept;         // farthest outward read, at most maxDisplacement

// A tile on a 32 px grid keeps the blur levels still while a card slides. Damage
// counts only on the source texels the pyramid really reads.
inline constexpr i32 tileGrid = 32;
inline constexpr i32 offscreen = 96; // how far a tile may leave the monitor, physical px, before the grid rounds it up
// Of the card box within `paint`: a shadow samples nothing.
[[nodiscard]] Footprint lensFootprint(Rect paint, i32 width, i32 height, const Lens&) noexcept;

// What the finish shader reads. Order matches the names in shaders.hpp.
struct FinishBlock {
    enum Slot : u32 {
        frame, shape0, shape1, sourceMap, refraction, outerAndBlur, blurDistances, blurWidths, blurFill,
        faceMatrix, faceAndClamp = faceMatrix + 3, bleedMatrix, bleedParams = bleedMatrix + 3, bleedBand,
        dispersion, directions, rimGeometry, rimStyle, ringGeometry, keyLight, diffuseLight,
        catchlight, contour, spot, dropShadow, windowBox, windowCut, slots
    };
    std::array<Row, slots> v{};
    u32 variant{};
    bool operator==(const FinishBlock&) const = default;
};
[[nodiscard]] bool sameButLight(const FinishBlock&, const FinishBlock&) noexcept;
// Every pixel of `paint` that a turned light can change: four disjoint strips (some may be empty)
// around the part of the card that lies deeper than the light reaches.
[[nodiscard]] std::array<Rect, 4> rimRegion(const FinishBlock&, Rect paint) noexcept;
inline constexpr u32 variantCount = 4; // corner power 2, 4, any other, continuous (0)
// The window that glass belongs to, as Hyprland cuts it: nothing of the glass is seen past its corners.
struct WindowShape {
    Rect box{};      // target pixels
    float radius{};  // px
    float power{2.0F};
    float light{1.0F}; // left by the dimming of the window
    bool operator==(const WindowShape&) const = default;
};
// A square card that fills a corner of its window is as round there as the window, or its rim would run past the corner.
void followWindow(Lens&, const WindowShape&) noexcept;
[[nodiscard]] FinishBlock cutTo(FinishBlock, Rect paint, const WindowShape&) noexcept;
// Static glass: the committed ink decides, or the palette for a card without ink.
[[nodiscard]] FinishBlock finishBlock(const Lens&, const Palette&, Rect paint, Rect tile, const View&) noexcept;
// 0 is light glass and 1 is dark glass, bit for bit what the static ones are. Recipe and rim fade in between.
[[nodiscard]] FinishBlock finishBlock(const Lens&, Rect paint, Rect tile, const View&, float darkMix) noexcept;
// The same glass over another capture, whose `tile` is not the one it was planned with.
[[nodiscard]] FinishBlock sampledFrom(FinishBlock, Rect paint, Rect tile) noexcept;
[[nodiscard]] FinishBlock plateBlock(FinishBlock) noexcept; // opaque, readable, samples nothing
[[nodiscard]] u32 variantFor(const Lens&) noexcept;

// ---- adaptive tone -------------------------------------------------------

// What the tone falls back on where the backdrop does not decide: white ink for a panel of the shell, that of its theme for an
// application, and for a surface that belongs to another one (member) the ink of that one.
struct ToneHome {
    bool light{true}, member{};
    constexpr ToneHome(bool isLight, bool isMember = false) noexcept : light(isLight), member(isMember) {}
    bool operator==(const ToneHome&) const = default;
};
// Perceptual luminance of the backdrop, where a gray is its display value. In between nothing changes.
struct ToneBand {
    float dark;  // light glass turns dark below
    float light; // dark glass turns light above
};
// Prefer white ink across dark, mid-tone, and colorful backdrops; switch to black ink only over genuinely bright white windows.
[[nodiscard]] constexpr ToneBand toneBand(ToneHome home) noexcept {
    return !home.member ? ToneBand{0.68F, 0.75F} : home.light ? ToneBand{0.58F, 0.68F} : ToneBand{0.78F, 0.84F};
}
inline constexpr double toneFade = 220, toneHold = 100; // ms
inline constexpr float kSameBackdrop = 0.1F; // as far as two looks at one backdrop may be apart

// Light or dark glass for one surface, from what lies behind all of its cards. Pure: the caller
// passes the time in ms, and asks deadline() when to come back without a new sample.
class AdaptiveTone {
  public:
    enum class Change : unsigned char { none, resolved, flipped }; // the client hears of the last two
    struct Known { // what the client was told before there was glass to look through
        bool light{};
        float luma{};
        bool operator==(const Known&) const = default;
    };
    // What a first look at a backdrop decides.
    [[nodiscard]] static Known first(float luma, ToneHome) noexcept;
    // Fresh: at once what the client knows already, else its home until the first sample. No-op while active.
    void activate(ToneHome, std::optional<Known> known = {}) noexcept;
    void reset() noexcept { *this = {}; }
    // The first sample decides at once, also about a backdrop that is not the one from before. Later ones need a second in a row past the threshold, or
    // toneHold without one that disagrees.
    Change sample(float luma, double now) noexcept;
    Change settle(double now) noexcept; // the held time may have passed
    // A new home decides wherever the backdrop does not.
    Change follow(ToneHome, double now) noexcept;

    [[nodiscard]] bool active() const noexcept { return active_; }
    [[nodiscard]] bool resolved() const noexcept { return resolved_; }
    [[nodiscard]] bool light() const noexcept { return light_; }
    [[nodiscard]] std::optional<Known> known() const noexcept { return resolved_ ? std::optional{Known{light_, luma_}} : std::nullopt; }
    [[nodiscard]] float luma() const noexcept { return luma_; }
    [[nodiscard]] u32 lumaFixed() const noexcept { return fixed(luma_); }
    [[nodiscard]] static u32 fixed(float luma) noexcept; // 0..1000, as in backdrop_tone
    [[nodiscard]] float target() const noexcept { return light_ ? 0.0F : 1.0F; }
    [[nodiscard]] float darkMix(double now) const noexcept; // exactly target() once the fade is over
    [[nodiscard]] std::optional<double> deadline() const noexcept; // when settle() has something to do

  private:
    void turn(bool light, double now) noexcept;
    [[nodiscard]] bool disagrees() const noexcept; // the backdrop, with the tone it has
    bool active_{}, resolved_{}, foretold_{}, light_{true};
    ToneHome home_{true};
    float luma_{}, from_{};
    double start_{-1e300};      // of the fade
    std::optional<double> since_; // of the disagreement
};

// Namespaces of layers that belong to another one, like a menu to its bar: they are as light or as dark as that, as
// long as their own backdrop lets the ink be read.
using ToneSets = std::map<std::string, std::string, std::less<>>;
// Layer namespaces rendered with Clear-leaning glass (bar, OSD, bubbles) while text-heavy panels stay Regular.
using ClearLayers = std::vector<std::string>;

struct LumaPart {
    float luma{};
    u64 area{};
};
[[nodiscard]] std::optional<float> surfaceLuma(std::span<const LumaPart>) noexcept; // area-weighted, none without area

// ---- window accents ------------------------------------------------------

// Glass on the tab bar or the sidebar of an application that knows nothing of it. The rest of its window
// keeps every pixel. Lengths are points.
enum class Edge : u32 { top, left, bottom, right };
enum class AccentMode : u32 { chromaKey, alpha }; // an opaque application, or one whose bar is transparent already
struct WindowRegion {
    Edge edge{Edge::top};
    float size{};      // how deep the strip reaches into the window
    float inset{};     // from the window's edges: 0 lies flush, more floats
    float radius{};
    Profile profile{Profile::balancedOptical};
    AccentMode mode{AccentMode::chromaKey};
    float tolerance{0.085F}; // how far a color may be from the bar's own and still be its background, 0..1
    float strength{0.88F};   // of the glass on such a pixel
    bool operator==(const WindowRegion&) const = default;
};
inline constexpr std::size_t maxRegions = 4, maxRules = 64;
struct WindowRule {
    std::string match; // of the whole class, as in Hyprland's own rules
    std::vector<WindowRegion> regions;
    bool excludeFullscreen{true};
    [[nodiscard]] bool compile() noexcept; // false: not an expression
    [[nodiscard]] bool matches(std::string_view windowClass) const noexcept;
    bool operator==(const WindowRule& o) const noexcept {
        return match == o.match && regions == o.regions && excludeFullscreen == o.excludeFullscreen;
    }

  private:
    struct Expression;
    std::shared_ptr<const Expression> expression_;
};
using WindowRules = std::vector<WindowRule>;
[[nodiscard]] const char* invalidReason(const WindowRegion&) noexcept; // nullptr when usable

struct AccentRect {
    Rect box{};                        // monitor pixels, whole ones: the glass ends exactly there
    float width{}, height{}, radius{}; // the same in points
    [[nodiscard]] bool empty() const noexcept { return box.empty(); }
};
// Nothing for a window that would hardly be more than its accent, such as a dialog or a tooltip.
inline constexpr float accentRest = 64, accentAcross = 80; // points of window left beyond the strip, and along it
[[nodiscard]] AccentRect windowAccentRect(Rect windowBox, const WindowRegion&, float scale) noexcept;

// ---- wallpaper shade -----------------------------------------------------

// A black veil over the whole wallpaper, 0..1, as deep as that wallpaper asks for: its bright parts come down to where
// white ink and clear glass stand out, a dark one stays as it is. `parts`: the luma of equal parts of the picture.
inline constexpr float shadeBright = 0.654F, shadeMost = 0.35F;
inline constexpr float sameWallpaper = 0.02F; // a picture that moves a little keeps the shade it has
[[nodiscard]] float wallpaperBrightness(std::span<const float> parts) noexcept; // one light lamp in a dark picture is none
[[nodiscard]] float wallpaperShade(float brightness) noexcept;

// ---- ownership -----------------------------------------------------------

class Registry final : public RegionRegistry {
  public:
    static constexpr std::size_t maxStaged = 16;
    void add(Surface);
    [[nodiscard]] Result check(const Replacement&) const noexcept; // stage() without the copy
    Result stage(const Replacement&, u64 marker) noexcept override;
    Result apply(Surface, u64 marker, i32 width, i32 height) noexcept override;
    void drop(Surface, u64 marker) noexcept override;
    void unmap(Surface) noexcept override;
    void destroy(Surface) noexcept override;
    [[nodiscard]] Replacement active(Surface) const noexcept override;
    void accept(Surface, u64 serial) noexcept; // a prepare: consumes the serial only
    [[nodiscard]] std::size_t staged(Surface) const noexcept;

  private:
    struct Snapshot {
        u64 marker{}, serial{}, palette{};
        Phase phase{};
        i32 width{}, height{};
        std::vector<Card> cards;
        std::vector<ProfileBinding> profiles;
    };
    struct Record {
        u64 lastSerial{};
        std::deque<Snapshot> staged;
        Snapshot active;
        bool isActive{};
    };
    std::unordered_map<u64, Record> records_;
};

// ---- FBO ledger ----------------------------------------------------------

inline constexpr u64 poolHardLimit = 128ULL << 20;

// Who may have how much of the pool. The shell comes first, then applications that ask for glass, then window rules.
// All in bytes: what everybody but the one who asks now holds or was promised.
struct Holdings {
    u64 limit{}, shell{}, windows{}, accents{};
};
struct Admission {
    bool fits{};
    bool dropAccents{}, dropWindows{}; // the memory they have to give back for it
};
[[nodiscard]] constexpr Admission admit(u64 need, bool shell, const Holdings& h) noexcept {
    const u64 prior = need + h.shell + (shell ? 0 : h.windows); // nothing of this ever gives way
    if (prior > h.limit)
        return {};
    const u64 windows = shell ? h.windows : 0;
    return {true, h.accents && prior + windows + h.accents > h.limit, windows && prior + windows > h.limit};
}
inline constexpr u64 poolSteady = 32ULL << 20;
// Rendered frames an unused slot survives. Long enough for a panel to close and open again: its
// scale animation runs through the same few tile sizes, and finds them here. Half-float defocus
// layers are only used during the brief lock animation and age out promptly afterwards.
inline constexpr u64 idleFrames = 180;
inline constexpr u64 idleLayerFrames = 16;

// Every private texture is counted here, whether leased, staged or idle.
class Pool {
  public:
    struct Backend {
        virtual ~Backend() = default;
        virtual bool create(u32 tileWidth, u32 tileHeight, Pyramid& out) noexcept = 0;
        virtual void destroy(Pyramid&) noexcept = 0;
    };
    explicit Pool(Backend& backend) : backend_(backend) {}
    ~Pool() { clear(); }
    Pool(const Pool&) = delete;
    Pool& operator=(const Pool&) = delete;

    // The fine level, then the coarse one with its own mips. Four bytes a texel.
    [[nodiscard]] static u32 coarseMips(u64 tileWidth, u64 tileHeight) noexcept {
        u32 n = 1;
        for (u64 side = std::min(tileWidth, tileHeight) / 2; side > 1 && n < maxMips; side /= 2)
            ++n;
        return n;
    }
    [[nodiscard]] static u64 cost(u64 tileWidth, u64 tileHeight) noexcept {
        u64 texels = tileWidth * tileHeight;
        for (u32 i = 0; i < coarseMips(tileWidth, tileHeight); ++i)
            texels += (tileWidth / 2 >> i) * (tileHeight / 2 >> i);
        return texels * 4;
    }
    // `layer`: with an alpha of its own, in half floats and so twice as large. Never mixed up with the others.
    Result reserve(u32 tileWidth, u32 tileHeight, Pyramid& out, bool layer = false) noexcept;
    void release(Pyramid&) noexcept;
    [[nodiscard]] bool valid(u64 lease) const noexcept;
    void pin(u64 lease) noexcept;        // protected until the next beginFrame()
    void beginFrame() noexcept;          // GL work: also ages out idle slots
    void setLimit(u64 bytes) noexcept;   // clamped to poolHardLimit
    // Textures other than pyramids, under the same limit. They push out idle slots, never a leased one.
    [[nodiscard]] bool charge(u64 bytes) noexcept;
    void refund(u64 bytes) noexcept;
    void trim() noexcept;                // drops every idle slot
    void clear() noexcept;
    void forget() noexcept;              // the names died with their context
    [[nodiscard]] u64 bytes() const noexcept { return bytes_; }
    [[nodiscard]] u64 peak() const noexcept { return peak_; }
    [[nodiscard]] u64 limit() const noexcept { return limit_; }
    [[nodiscard]] u64 evictions() const noexcept { return evictions_; }
    [[nodiscard]] u64 allocations() const noexcept { return allocations_; }
    [[nodiscard]] std::size_t leases() const noexcept;

  private:
    struct Slot {
        Pyramid levels;
        u32 width{}, height{};
        u64 lease{}, used{}, frame{};
    };
    bool evictOne(bool idleOnly) noexcept;
    void drop(std::size_t) noexcept;
    Backend& backend_;
    std::vector<Slot> slots_;
    u64 limit_{poolHardLimit}, bytes_{}, charged_{}, peak_{}, evictions_{}, allocations_{};
    u64 frame_{1}, clock_{}, nextLease_{1};
};

// ---- control -------------------------------------------------------------

[[nodiscard]] const char* invalidReason(const OptionsV1&) noexcept; // nullptr when usable

} // namespace lumen::glass
