// How open windows come out of the lock screen: the numbers, without the host.
//
// The bar and the windows are one body. All of it grows out of the middle of the
// screen at the speed of taskbar_panel.cpp (kUnlockGrow, kUnlockWait and
// kUnlockSweep there), and what lies furthest out is seen first. The windows
// are seen together: they lie over one another, the parts of the bar do not.
// The bar goes first and the windows flow after it on the same curve. One after
// the other come into sight: the ends of the bar, its dock, and once that is
// there the windows. With 50 ms the user found them too close together.
#pragma once
#include <algorithm>
#include <cmath>
#include <numbers>

namespace lumen::glass::reveal {

inline constexpr double smallest = 0.80; // the size everything grows from
inline constexpr double bar = 0.05;      // seconds after the curtain began to clear: kUnlockWait
inline constexpr double behind = 0.10;   // how far the windows are behind it
inline constexpr double wait = bar + behind;
inline constexpr double grow = 0.60;     // the bar's spring, let go at the speed of its own decay
inline constexpr double end = 0.46;      // of the growth. Slower than this text would only crawl
inline constexpr double sweep = 0.06;    // how much later the middle is seen than the rim
inline constexpr double fade = 0.12;
// Hyprland blurs behind every window that does not call itself opaque. On top of
// a clearing curtain that halves the frame rate of a small GPU, for something
// nobody sees yet. It comes in once the curtain is gone.
inline constexpr double blurred = 0.30;
inline constexpr double blurring = 0.16;
inline constexpr double total = wait + std::max(end, sweep + fade);
static_assert(blurred + blurring < total);

struct Pose {
    double scale{1.0};
    double alpha{1.0};
    double blur{1.0};
};

// What is left of the way: 1 at first, fast at once, slower ever after, 0 at
// `end`. It never turns back, so nothing can bounce or overshoot.
[[nodiscard]] inline double remaining(double seconds) {
    constexpr double speed = 2.0 * std::numbers::pi / grow;
    if (seconds <= 0.0)
        return 1.0;
    if (seconds >= end)
        return 0.0;
    const double rest = std::exp(-speed * end);
    return (std::exp(-speed * seconds) - rest) / (1.0 - rest);
}

// `out`: how far from the middle of the screen the windows reach, 1 at its edge.
[[nodiscard]] inline Pose pose(double seconds, double out) {
    const double seen = std::clamp((seconds - wait - sweep * (1.0 - std::clamp(out, 0.0, 1.0))) / fade, 0.0, 1.0);
    return {1.0 - (1.0 - smallest) * remaining(seconds - wait), 1.0 - (1.0 - seen) * (1.0 - seen),
            std::clamp((seconds - blurred) / blurring, 0.0, 1.0)};
}

} // namespace lumen::glass::reveal
