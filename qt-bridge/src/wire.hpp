#pragma once

// lumen-glass v1 wire encoding. No Qt and no Wayland, so tests can compare it
// directly with compositor/DESIGN.hpp.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace lumen::wire {

inline constexpr std::size_t maxCards = 64;
inline constexpr std::size_t cardBytes = 32;
inline constexpr double maxExtent = 32'768;

enum Material : int { ClearLiquid, BalancedOptical, FocusedSheet };
enum class Style : std::uint32_t { Neutral, LightInk, DarkInk };

struct CardInput {
    std::uint32_t id{};
    double x{}, y{}, w{}, h{}, radius{}; // surface-local logical px
    int material{BalancedOptical};
    Style style{Style::Neutral};
    double opacity{1.0}; // (0.01, 1.0]; 1.0 encodes invAlpha = 0
};
using CardWords = std::array<std::uint32_t, 8>;

[[nodiscard]] constexpr bool validMaterial(int m) noexcept { return m >= ClearLiquid && m <= FocusedSheet; }

// Superellipse power per material, as in EngineSpec.materials.
[[nodiscard]] constexpr std::int32_t powerOf(int material) noexcept {
    return (material == ClearLiquid ? 2 : 4) * 256;
}

// Light mode draws dark ink and dark mode draws light ink, as in EngineSpec.card.
[[nodiscard]] constexpr Style styleOf(bool hasInk, bool lightMode) noexcept {
    return !hasInk ? Style::Neutral : lightMode ? Style::DarkInk : Style::LightInk;
}

[[nodiscard]] inline std::int32_t fixed(double v) noexcept {
    return static_cast<std::int32_t>(std::lround(v * 256.0));
}

[[nodiscard]] inline std::uint32_t packStyle(Style style, double opacity = 1.0) noexcept {
    const double clamped = std::clamp(opacity, 0.0, 1.0);
    const auto invAlpha = static_cast<std::uint32_t>(
        std::clamp<long>(std::lround((1.0 - clamped) * 255.0), 0L, 254L));
    return (static_cast<std::uint32_t>(style) & 0xFFu) | (invAlpha << 8);
}

// Empty when the compositor would refuse the card.
[[nodiscard]] inline std::optional<CardWords> encode(const CardInput& c) noexcept {
    for (const double v : {c.x, c.y, c.w, c.h, c.radius})
        if (!std::isfinite(v) || std::abs(v) > maxExtent)
            return std::nullopt;
    if (!c.id || !validMaterial(c.material) || !std::isfinite(c.opacity) || c.opacity <= 0.01
        || static_cast<std::uint32_t>(c.style) > static_cast<std::uint32_t>(Style::DarkInk))
        return std::nullopt;
    const auto w = fixed(c.w), h = fixed(c.h);
    if (w <= 0 || h <= 0)
        return std::nullopt;
    const auto r = std::clamp(fixed(c.radius), 0, std::min(w, h) / 2);
    const auto u = [](std::int32_t v) { return static_cast<std::uint32_t>(v); };
    return CardWords{c.id, u(fixed(c.x)), u(fixed(c.y)), u(w), u(h), u(r), u(powerOf(c.material)),
                     packStyle(c.style, c.opacity)};
}

inline void store(const CardWords& words, unsigned char* out) noexcept {
    for (const auto word : words)
        for (int shift = 0; shift < 32; shift += 8)
            *out++ = static_cast<unsigned char>(word >> shift);
}

[[nodiscard]] constexpr std::uint32_t high(std::uint64_t s) noexcept { return static_cast<std::uint32_t>(s >> 32); }
[[nodiscard]] constexpr std::uint32_t low(std::uint64_t s) noexcept { return static_cast<std::uint32_t>(s); }
[[nodiscard]] constexpr std::uint64_t join(std::uint32_t hi, std::uint32_t lo) noexcept {
    return std::uint64_t{hi} << 32 | lo;
}

} // namespace lumen::wire
