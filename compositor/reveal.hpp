// How open windows come out of the lock screen: the numbers, without the host.
//
// The bar and the windows are one wave. All of it grows out of the middle of the
// screen on one curve, which taskbar_panel.cpp has as well (kUnlockGrow and
// kUnlockPush there). First the windows, out of the curtain while it clears: the
// one in front leads and those behind it trail a little, which gives them depth.
// They are seen together all the same, since they lie over one another. While
// they still open the bar flows after them, from its ends to its middle. It has
// to wait for that: kUnlockWait there and `bar` here are one number.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace lumen::glass::reveal {

inline constexpr double smallest = 0.80; // the size everything grows from
inline constexpr double bar = 0.08;      // seconds after the curtain began to clear: kUnlockWait
inline constexpr double lead = 0.07;     // how far the windows are ahead of it
inline constexpr double wait = bar - lead;
inline constexpr double trail = 0.02;    // how much later each window grows than the one in front of it
inline constexpr double longest = 0.04;  // and the last of many
inline constexpr double grow = 0.45;     // the bar's spring
inline constexpr double push = 0.35;     // how fast it is let go. 1 is the speed of its own decay: all at once. 0 is from rest
inline constexpr double end = 0.46;      // of the growth. Slower than this text would only crawl
inline constexpr double sweep = 0.06;    // how much later the middle is seen than the rim
inline constexpr double fade = 0.16;
// Hyprland blurs behind every window that does not call itself opaque. On top of
// a clearing curtain that halves the frame rate of a small GPU, for something
// nobody sees yet. It comes in once the curtain is gone.
inline constexpr double blurred = 0.30;
inline constexpr double blurring = 0.16;
inline constexpr double total = wait + std::max(longest + end, sweep + fade);
static_assert(blurred + blurring < total);

struct Pose {
    double scale{1.0};
    double alpha{1.0};
    double blur{1.0};
};

// What is left of the way: 1 at first, soon at speed, slower ever after, 0 at
// `end`. It never turns back, so nothing can bounce or overshoot.
[[nodiscard]] inline double remaining(double seconds) {
    constexpr double speed = 2.0 * std::numbers::pi / grow;
    if (seconds <= 0.0)
        return 1.0;
    if (seconds >= end)
        return 0.0;
    constexpr auto spring = [](double t) { return (1.0 + (1.0 - push) * speed * t) * std::exp(-speed * t); };
    const double rest = spring(end);
    return (spring(seconds) - rest) / (1.0 - rest);
}

// The size of a window with so many others in front of it.
[[nodiscard]] inline double scale(double seconds, std::size_t before) {
    return 1.0 - (1.0 - smallest) * remaining(seconds - wait - std::min(trail * static_cast<double>(before), longest));
}

// `out`: how far from the middle of the screen the windows reach, 1 at its edge.
[[nodiscard]] inline Pose pose(double seconds, double out) {
    const double seen = std::clamp((seconds - wait - sweep * (1.0 - std::clamp(out, 0.0, 1.0))) / fade, 0.0, 1.0);
    return {scale(seconds, 0), 1.0 - (1.0 - seen) * (1.0 - seen),
            std::clamp((seconds - blurred) / blurring, 0.0, 1.0)};
}

// The same way back, when the session locks: the bar leaves first and the windows
// follow it, now the ones behind before the one in front. Time counts from the
// moment os-lock hangs its curtain, which closes over all of this. The lock's own
// picture comes after `gone`, so nothing of the desktop may be left by then.
namespace leaving {
inline constexpr double wait = lead;    // how far the bar is ahead: it leaves at once
inline constexpr double linger = 0.02;  // the windows are seen to move before they fade
inline constexpr double fade = 0.16;
inline constexpr double unblurring = 0.08;
inline constexpr double gone = wait + linger + fade;
static_assert(unblurring < gone);

// The size of a window with so many others behind it.
[[nodiscard]] inline double scale(double seconds, std::size_t behind) {
    return smallest + (1.0 - smallest) * remaining(seconds - wait - std::min(trail * static_cast<double>(behind), longest));
}

[[nodiscard]] inline Pose pose(double seconds) {
    const double left = std::clamp((seconds - wait - linger) / fade, 0.0, 1.0);
    return {scale(seconds, 0), 1.0 - left * left * (3.0 - 2.0 * left), 1.0 - std::clamp(seconds / unblurring, 0.0, 1.0)};
}
} // namespace leaving

} // namespace lumen::glass::reveal
