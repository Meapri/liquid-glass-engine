#pragma once

// lumen-glass v1. Portable contract for the compositor and its tests.
// Keep all Hyprland, Qt, Wayland, Lua and GLES includes in their adapters.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>

extern "C" {
struct lua_State;
}

namespace lumen::glass {

using u32 = std::uint32_t;
using i32 = std::int32_t;
using u64 = std::uint64_t;
using Fixed = i32; // signed 24.8 surface-local logical units
inline constexpr u32 protocolVersion = 1;
inline constexpr std::size_t maxCards = 64;
inline constexpr i32 maxExtent = 32'768;
inline constexpr i32 unit = 256;

enum class Style : u32 { neutral, lightInk, darkInk };
enum class Phase : u32 { prepare, activate, clear };
enum class Profile : u32 { clearLiquid, balancedOptical, focusedSheet };

struct ProfileBinding {
    u32 id{};
    Profile profile{Profile::balancedOptical};
};

// Eight little-endian words in the v1 wl_array. Decode fields into aligned
// storage first. Never reinterpret a client buffer as a C++ object.
// Word 7 packs Style in bits 0..7 and invAlpha (0..254) in bits 8..15;
// bits 16..31 must be zero. invAlpha == 0 means full opacity (1.0).
struct Card {
    u32 id{};
    Fixed x{}, y{}, w{}, h{}, r{}, power{2 * unit};
    Style style{Style::neutral};
    constexpr bool operator==(const Card&) const = default;
};
static_assert(sizeof(Card) == 32 && std::is_trivially_copyable_v<Card>);

[[nodiscard]] constexpr u32 cardStyleWord(const Card& c) noexcept {
    return static_cast<u32>(c.style);
}
[[nodiscard]] constexpr Style packStyle(Style s, u32 invAlpha = 0) noexcept {
    return static_cast<Style>((static_cast<u32>(s) & 0xFFu) | ((invAlpha & 0xFFu) << 8));
}
[[nodiscard]] constexpr Style cardStyle(const Card& c) noexcept {
    return static_cast<Style>(cardStyleWord(c) & 0xFFu);
}
[[nodiscard]] constexpr u32 cardInvAlpha(const Card& c) noexcept {
    return (cardStyleWord(c) >> 8) & 0xFFu;
}
[[nodiscard]] constexpr float cardOpacity(const Card& c) noexcept {
    const u32 inv = cardInvAlpha(c);
    return inv == 0 ? 1.0F : 1.0F - static_cast<float>(inv) / 255.0F;
}

// Server-generated, never supplied by a client. A new binding gets a fresh
// generation even when the allocator or Wayland reuses an object ID.
struct Surface {
    u64 generation{};
    constexpr bool operator==(const Surface&) const = default;
};

struct Replacement {
    Surface owner{};
    u64 serial{};                  // strictly increasing within a binding
    Phase phase{};
    i32 surfaceWidth{}, surfaceHeight{};
    std::span<const Card> cards{}; // borrowed for this call, in paint order
    std::span<const ProfileBinding> profiles{}; // optional set_profile sideband
    u64 paletteRevision{}; // server lookup token, zero selects the default
};

enum class Result : u32 { ok, stale, invalid, unavailable, overBudget };

[[nodiscard]] constexpr Result validate(const Replacement& msg, u64 lastSerial) noexcept {
    if (!msg.owner.generation || !msg.serial || msg.serial <= lastSerial)
        return Result::stale;
    if (msg.phase == Phase::clear)
        return msg.cards.empty() && msg.profiles.empty() ? Result::ok : Result::invalid;
    if ((msg.phase != Phase::prepare && msg.phase != Phase::activate) ||
        msg.surfaceWidth <= 0 || msg.surfaceWidth > maxExtent ||
        msg.surfaceHeight <= 0 || msg.surfaceHeight > maxExtent ||
        msg.cards.empty() || msg.cards.size() > maxCards || msg.profiles.size() > msg.cards.size())
        return Result::invalid;
    constexpr auto limit = maxExtent * unit;
    for (std::size_t i = 0; i < msg.cards.size(); ++i) {
        const auto& c = msg.cards[i];
        const u32 styleWord = cardStyleWord(c);
        const u32 styleLow = styleWord & 0xFFu;
        const u32 invAlpha = (styleWord >> 8) & 0xFFu;
        if (!c.id || c.x < -limit || c.x > limit || c.y < -limit || c.y > limit ||
            c.w <= 0 || c.w > limit || c.h <= 0 || c.h > limit ||
            c.r < 0 || c.r > std::min(c.w, c.h) / 2 ||
            (c.power != 0 && (c.power < 2 * unit || c.power > 8 * unit)) ||
            styleLow > static_cast<u32>(Style::darkInk) || invAlpha > 254u || (styleWord >> 16) != 0u)
            return Result::invalid;
        for (std::size_t j = 0; j < i; ++j)
            if (msg.cards[j].id == c.id)
                return Result::invalid;
    }
    for (std::size_t i = 0; i < msg.profiles.size(); ++i) {
        const auto& binding = msg.profiles[i];
        if (binding.profile > Profile::focusedSheet ||
            std::ranges::none_of(msg.cards, [&](const Card& c) { return c.id == binding.id; }))
            return Result::invalid;
        for (std::size_t j = 0; j < i; ++j)
            if (msg.profiles[j].id == binding.id)
                return Result::invalid;
    }
    return Result::ok;
}

// A marker identifies the applied surface state, even over fences and merges.
// All methods run on the compositor thread. stage() copies the complete list.
class RegionRegistry {
  public:
    virtual ~RegionRegistry() = default;
    virtual Result stage(const Replacement&, u64 marker) noexcept = 0;
    virtual Result apply(Surface, u64 marker, i32 width, i32 height) noexcept = 0;
    virtual void drop(Surface, u64 marker) noexcept = 0;
    virtual void unmap(Surface) noexcept = 0;
    virtual void destroy(Surface) noexcept = 0;
    // Valid until the next mutation. Queued draws own an immutable snapshot.
    [[nodiscard]] virtual Replacement active(Surface) const noexcept = 0;
};

// Half-open, monitor-local, scaled pixels before the output transform.
// The adapter bounds coordinates before conversion and canonicalizes regions.
struct Rect {
    i32 x0{}, y0{}, x1{}, y1{};
    constexpr bool operator==(const Rect&) const = default;
    [[nodiscard]] constexpr bool empty() const noexcept { return x0 >= x1 || y0 >= y1; }
    [[nodiscard]] constexpr u64 area() const noexcept {
        return empty() ? 0 : u64(std::int64_t{x1} - x0) * u64(std::int64_t{y1} - y0);
    }
    [[nodiscard]] constexpr Rect clip(Rect b) const noexcept {
        return {std::max(x0, b.x0), std::max(y0, b.y0), std::min(x1, b.x1), std::min(y1, b.y1)};
    }
};
using Region = std::span<const Rect>; // disjoint pixman rectangles, never just extents

[[nodiscard]] constexpr bool touches(Region damage, Rect box) noexcept {
    for (const auto& r : damage)
        if (!r.clip(box).empty())
            return true;
    return false;
}

[[nodiscard]] constexpr bool covers(Region valid, Rect box) noexcept {
    u64 covered = 0;
    for (const auto& r : valid)
        covered += r.clip(box).area();
    return !box.empty() && covered == box.area();
}

struct Footprint {
    Rect paint{}; // clipped, outward-rounded card including the AA fringe, without its shadow
    Rect tile{};  // virtual, aligned to four, may extend beyond the monitor
    Rect read{};  // tile intersected with the real source
    [[nodiscard]] constexpr u64 texels() const noexcept { return tile.area() + tile.area() / 4; }
};

// What the levels spread around a pixel: three pixels, six and twelve for the first three below the capture, and the
// reconstruction from the last of them.
inline constexpr i32 filterSupport = (1 + 8 * 2 + 4) + (1 + 2 + 4);
// ceil(max displacement), physical px. UiUi's edge bleed reads 0.35 of a card's shorter side past it and has no
// limit of its own. This one is for arithmetic: a card would have to be 5,800 px high to meet it.
inline constexpr i32 maxDisplacement = 2048;

[[nodiscard]] constexpr Footprint footprint(Rect paint, i32 width, i32 height, i32 displacement) noexcept {
    if (width <= 0 || height <= 0 || width > maxExtent || height > maxExtent ||
        displacement < 0 || displacement > maxDisplacement)
        return {};
    const Rect monitor{0, 0, width, height};
    const Rect b = paint.clip(monitor);
    if (b.empty())
        return {};
    const i32 pad = displacement + filterSupport;
    const auto floor4 = [](i32 v) { return v & ~i32{3}; };
    const Rect tile{floor4(b.x0 - pad), floor4(b.y0 - pad),
                    floor4(b.x1 + pad + 3), floor4(b.y1 + pad + 3)};
    return {b, tile, tile.clip(monitor)};
}

struct SampleKey {
    Surface owner{};
    u32 card{};
    u64 outputEpoch{};  // unique output lifetime, scale, mode and transform
    u64 planeEpoch{};   // scene order and visibility discontinuities
    u64 formatEpoch{};  // GL context, color description and storage
    u64 kernelEpoch{};  // prefilter changes only
    Rect tile{}, read{};
    constexpr bool operator==(const SampleKey&) const = default;
};

inline constexpr u32 maxMips = 9; // of the coarse level
struct Level {
    u32 fbo{}, texture{}, width{}, height{};
    std::array<u32, maxMips> mipFbos{}; // coarse level only, from its first mip below `fbo` on
};
struct Pyramid {
    // The backdrop pixel by pixel, and all of it at half the size with mips below. Pool-owned names in distinct textures.
    Level fine{}, coarse{};
    u64 lease{};             // zero or an expired lease is invalid
    bool layer{};            // with alpha, see GlesPipeline::defocus()
};
struct CacheEntry {
    SampleKey key{};
    Pyramid levels{};
    bool dirty{true}; // stays set through discard, hidden frames or failed fills
};

struct Damage {
    Region belowOrUnknown{}; // new source changes only, including lower glass
    Region repair{};         // buffer age, own text, exposure and other repaints
};
enum class Work : u32 { skip, finish, rebuildAndFinish };
struct Plan {
    Work work{Work::skip};
    Rect requireBelow{}; // must be freshly composed before the underlay runs
    Rect invalidate{};   // same-frame output change in scaled pixels
};

// Called once per island before pass simplification. The caller also damages
// the old paint rectangle on moves/removals and validates the pool lease.
[[nodiscard]] constexpr Plan plan(CacheEntry& entry, const SampleKey& key, Rect paint,
                                  Damage damage, bool visible, bool finishChanged) noexcept {
    if (!visible || paint.empty() || key.read.empty() || key.tile.empty()) {
        entry.dirty = true;
        return {};
    }
    entry.dirty = entry.dirty || !entry.levels.lease || entry.key != key ||
                  touches(damage.belowOrUnknown, key.read);
    if (entry.dirty)
        return {Work::rebuildAndFinish, key.read, paint};
    if (finishChanged)
        return {Work::finish, {}, paint};
    return {touches(damage.repair, paint) ? Work::finish : Work::skip, {}, {}};
}

struct Lens {
    // Continuous, unclipped monitor-pixel box. Geometry remains fractional.
    float x{}, y{}, w{}, h{}, radius{}, power{2.0F};
    float bevelPx{}, refractionPx{}, dispersionPx{}, opacity{1.0F};
    Style style{};
    Profile profile{Profile::balancedOptical};
    u64 paletteRevision{};
    // How far the drop shadow reaches past the card on every side, and how far down it lies.
    // Zero for a card without one. Kept last: the tests read the front as the older Lens.
    float shadowPx{}, shadowDropPx{};
    // Of a card in a window: the corners it has in common with the window, which have radius and power. The others are
    // square. Bits: 1 to the right, 2 below, so 1 << 0 is the top left one. 0: every corner is the card's own.
    u32 windowCorners{};
    constexpr bool operator==(const Lens&) const = default;
};
struct Target {
    u32 fbo{}, texture{}; // borrowed current work buffer, valid only within draw
    i32 width{}, height{};
    Region validBelow{};  // proven lower-scene coverage for this plane
    Region repaint{};     // final per-element damage, clipped again at finish
};
struct Island {
    SampleKey key{};
    Lens lens{};
    Rect paint{};
    Plan scheduled{};
    CacheEntry* entry{}; // pinned until the element draws or is discarded
};

// A single compositor element may batch a plane's islands. Finish never
// samples the target it writes. All same-plane D1 reads precede any finish.
class Pipeline {
  public:
    virtual ~Pipeline() = default;
    // Return two complete, correctly sized levels distinct from every live
    // lease. Any partial allocation must also be safe to pass to release().
    virtual Result reserve(const SampleKey&, Pyramid& out) noexcept = 0;
    // True when a live lease has exactly the size `key` needs and its passes cannot fail
    // half way, so that fill() may draw over it instead of swapping in a second set.
    [[nodiscard]] virtual bool refillable(const SampleKey&, const Pyramid&) const noexcept { return false; }
    virtual Result capture(const Target&, const SampleKey&, const Level& fine) noexcept = 0;
    virtual Result reduce(const Level& fine, const Level& coarse) noexcept = 0;
    virtual void release(Pyramid&) noexcept = 0; // clears lease, idempotent
    virtual Result finish(const Target&, const Island&, const Pyramid&) noexcept = 0;
    virtual void loseContext() noexcept = 0;
};

// No publication of partial textures. The caller guards the backend state,
// aborts the plane on error, and calls finish only after all fills succeed.
[[nodiscard]] inline Result fill(Pipeline& gpu, CacheEntry& entry, const SampleKey& key,
                                 const Target& target) noexcept {
    entry.dirty = true;
    if (!covers(target.validBelow, key.read))
        return Result::unavailable;
    if (gpu.refillable(key, entry.levels)) {
        auto again = gpu.capture(target, key, entry.levels.fine);
        if (again == Result::ok)
            again = gpu.reduce(entry.levels.fine, entry.levels.coarse);
        if (again == Result::ok)
            entry = {key, entry.levels, false};
        return again;
    }
    Pyramid next{};
    auto result = gpu.reserve(key, next);
    if (result == Result::ok && !next.lease)
        result = Result::unavailable;
    if (result == Result::ok)
        result = gpu.capture(target, key, next.fine);
    if (result == Result::ok)
        result = gpu.reduce(next.fine, next.coarse);
    if (result != Result::ok) {
        gpu.release(next);
        return result;
    }
    gpu.release(entry.levels);
    entry = {key, next, false};
    return Result::ok;
}

// Only the C++23 host adapter calls HyprlandAPI::addLuaFunction. The portable
// side exposes no C++ library objects through the versioned control table.
struct OptionsV1 {
    u32 bytes{sizeof(OptionsV1)};
    u32 enabled{};
    u32 budgetMiB{96};
    u32 reserved{};
};
struct ControlV1 {
    u32 version{protocolVersion};
    u32 bytes{sizeof(ControlV1)};
    void* instance{};
    u32 (*configure)(void*, const OptionsV1*) noexcept{}; // Result as u32
    u32 (*ready)(void*) noexcept{};                        // 0 or 1
};
static_assert(std::is_standard_layout_v<ControlV1> && std::is_trivially_copyable_v<ControlV1>);
static_assert(sizeof(OptionsV1) == 16);

namespace lua {
inline constexpr char nameSpace[] = "lumen_glass";
using Callback = int (*)(lua_State*);
// Exactly the PLUGIN_LUA_FN signature. Implement in the pinned Lua adapter.
int configure(lua_State*);
int ready(lua_State*);
int stats(lua_State*);
} // namespace lua

} // namespace lumen::glass
