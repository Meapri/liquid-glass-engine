# 04 · LumenGlass interaction and Material You

**Implementation contract v1** · Quickshell + Qt 6, Hyprland, GTK 3/4, Qt/KDE, Kitty and `hanul-ime`. The [QML reference](../qml/EngineSpec.qml) is loadable policy code. The [Python generator](#generator) produces the reference colors. Rendering, native registration and system installation are integration work.

## What the user sees

Under a taskbar that crosses a white page, a terminal and a photo, one row of labels keeps one ink color. The page bows along the outer edge, detail recedes under each label and the photo keeps its hue. Pressing a switch lifts a translucent lens over the track. Letting go returns it to a precise, stationary thumb. The menu opens from the control that summoned it. Keyboard focus and click targets remain fixed throughout.

Use [Apple's optical and physical design principles](https://developer.apple.com/videos/play/wwdc2025/219/), [Android's wallpaper-derived tonal roles](https://developer.android.com/develop/ui/views/theming/dynamic-colors) and [Windows motion guidance](https://learn.microsoft.com/en-us/windows/apps/design/motion/timing-and-easing) as design references. The profiles below are LumenGlass choices. They do not claim parity with a private Apple shader or an Android 17 system palette.

- **Hierarchy.** One glass plane per visible outer island. Put rows, labels and status indicators above it. Inner controls may lens their own track. Keep just one dominant `primary` fill per group, use `tonal` for selected peers and `surfaceContainer` for reading areas. Preserve warning, error and success semantics with a symbol and text as well as color.
- **Geometry.** Use logical px (dp) until the renderer boundary. Retain 42 dp bar height, 8 dp margin, 14 dp island radius, 16 dp menu radius, 22 dp sheet radius and pill radius `min(w,h)/2`. Use 4 dp spacing steps, 12 dp row insets and 16 dp section insets. Snap hairlines to one **physical** pixel, centers and label baselines at rest to the device grid. Keep moving lenses fractional. At 1.5× a hairline is 2/3 dp.
- **Type and input.** Keep Pretendard with a Hangul-capable fallback, 13/18 dp body, 12/16 labels, 16/22 headings, normal/medium/semibold weights and tabular digits for levels. Use native text above glass with full ink opacity. Keep the existing shortcut, hover, snap and focus policies, including the 10 px corner trigger. Give small controls a minimum 32 dp mouse target and 44 dp touch target where layout permits. A 2 dp focus stroke in `primary` on a 1 dp `surface` isolation line stays distinct from active fills. Use an additional position, tick or shape cue for every selected state.

### Material profiles

| Material | Use | Shape power | Bevel dp | Path D | Film f | RGB spread cap | Blur mix |
|---|---|---:|---:|---:|---:|---:|---:|
| Clear Liquid | icon-only pills, handles, switch/slider thumbs, moving segmented lens | 2 | 7 | .80 | 0 | .80 | .08 |
| Balanced Optical | Start Menu, Control Center / Quick Settings, taskbar, OSD, notifications, snap popover, IME badge | 4 | 14 | 1.10 | .055 | .38 | .46 |
| Focused Sheet | Settings, AgentHub, Launcher, search/results and dense editors | 4 | 18 | 1.35 | .140 | .20 | .76 |

`power=2` with a half-height radius is a capsule, `4` the quartic panel in the [optics reference](../shaders/optics_reference.glsl). Clamp bevel to `min(profile.bevel, radius, .9*min(w,h)/2)` before scaling. For a capsule union use the smallest radius in the group. Respect the shader's minimum one-pixel dimensions. Use a plain rectangle for a zero-radius face. A legacy 2.8-power contour requires a matching renderer or the Tier A fallback. Avoid mismatched masks. Large working windows keep opaque content and use matching color roles. The compositor only processes opted-in regions.

Bind `island.optics.optical` to the existing `optical` uniform. Its four values are dome height divided by bevel width, blue-ray excess, saturation multiplier and light strength. The compositor ships `(.80,.30,1,1)` for Clear and Balanced and `(.74,.22,1,.85)` for Focused, with an extra `rim` vector (slab depth, extra prism px, bevel clarity, line strength) of `(.18,2.15,1,.80)`, `(.18,2.15,.90,.70)` and `(.12,1.15,.75,.60)`; `compositor/core.cpp` is the source of truth. A zero `rim` reproduces the optics reference exactly. The shader fades dispersion in only above 0.5 physical px of separation and caps blue offset at 0.85 px relative to green (0.85 + `rim.y` in the compositor). Pass 3 is achromatic. For text-dense and color-critical controls compile `LG_CHROMA=0` as in [the optics design](01-optical-math.md). Keep dispersion out of foreground text.

## One seed, two modes

**Generation runs on wallpaper or explicit seed changes.** Use an already decoded, oriented, SDR sRGB, straight RGBA8 view of the visible wallpaper crop on the primary output. A pinned user seed takes precedence. Use a still poster for animated wallpapers. An album cover may affect local optics through ordinary damage. It never republishes the OS theme. Keep the last valid revision after a decode or profile error.

1. Sample the centers of 32 × 32 equal cells. Ignore alpha below 224. Bin by the upper three bits of each channel and retain the original byte sums. Rank the 24 most populous bins, breaking ties by ascending bin number. Reject bins with fewer than four samples, CAM16 chroma below 8 or L* outside [12,92].
2. Score each mean by `count^.7 × (.42 + min(C,60)/60) × (1 − |T−55|/100)`. Highest score wins, then lowest bin number. An image with no eligible bin gets `#6750a4`. For an explicitly supplied neutral seed use hue 285° and accent chroma 24. Otherwise keep the seed hue H and use `A = clamp(.72 C + 8, 32, 52)`.
3. Use CAM16 hue/chroma and CIE L* tone, with D65, background L* 50, average surround and the [Material default viewing conditions](https://github.com/material-foundation/material-color-utilities/blob/main/typescript/hct/viewing_conditions.ts). The appendix uses a bounded inverse CAM16 solve at fixed luminance and bisects chroma when outside sRGB. Quantize once to sRGB8. This is a custom tonal recipe and gamut search. Individual 8-bit results can differ from [Material Color Utilities' solver](https://github.com/material-foundation/material-color-utilities/blob/main/typescript/hct/hct_solver.ts) at gamut boundaries.
4. Generate only requested tone stops. Compute the optical coefficients and contrast bounds **from the quantized colors**. Validate both modes and publish the pair together. Never recompute HCT in a binding or per frame.

| Token | Hue, chroma | T light / dark | Light `#6750a4` | Dark `#6750a4` | Role |
|---|---|---|---|---|---|
| `surface` | H, 4 | 98 / 6 | `#fdf8fd` | `#141316` | canvas, isolation |
| `surfaceContainer` | H, 7 | 96 / 10 | `#f8f1fb` | `#1d1a21` | film, solid fallback |
| `ink` | H, 5 | 6 / 98 | `#141317` | `#fdf7fe` | text and essential symbols |
| `secondary` | H, 7 | 26 / 84 | `#3f3c44` | `#d5cfd9` | metadata, hints |
| `primary` | H, A | 34 / 82 | `#57448a` | `#d4c3ff` | active switch/rail, focus |
| `onPrimary` | H, 4 | 98 / 8 | `#fdf8fd` | `#18171a` | ink on primary |
| `tonal` | H, 20 | 89 / 28 | `#e6dafc` | `#463e59` | selected tab, tile or candidate |
| `onTonal` | H, 10 | 12 / 96 | `#211e28` | `#f8f1ff` | ink on tonal |
| `outline` | H, 10 | 46 / 63 | `#706b78` | `#9c96a4` | controls on opaque containers |
| `absorption` | H, 8 | 78 / 78 | `#c5bfca` | `#c5bfca` | spectral reference only |
| `rim` | H, 5 | 96 / 96 | `#f7f2f8` | `#f7f2f8` | reflected key light |
| `caustic` | H + 12°, 14 | 84 / 84 | `#dbcde2` | `#dbcde2` | opposite-edge bounce |

### The finish pass

The [shader](../shaders/optics_reference.glsl) supplies signed distance, normal, refracted UV, ray length, optional dispersion and the final contrast function. Retain those operations and their sampling limits. Sampled passes already accept center optical depths in `overlay.xyz`. The **color extension** below adds the film, saturation cap, colored lighting and cursor direction in the production finish. It requires a coordinated shader build.

1. Work in straight, display-linear SDR sRGB on an opaque source. Decode once. Use the existing half and quarter pyramid and the ray's minimum antialiasing LOD. For two levels, set the quarter fraction to `max(profile.blur, clamp(requiredLod,0,1))`. A one-level local texture uses LOD 0. Avoid another blur chain.
2. Let `a = linear(absorption)` and `sigma = .010 + .060 × (1 − a/max(a))` componentwise. For the fixture, `sigma = (.01327911, .01707291, .01000000)`. The shader already normalizes `ray.path` by the central dome height. Pass `overlay.xyz = sigma × D` to sampled passes and use `tau = min(.06, overlay.xyz × ray.path)`. The zero-tap variant keeps its own `(estimatedY, bodyAlpha, bodyGray)` convention. Beer–Lambert transmission is `exp(−tau)`. The reference uses `1 − tau + tau²/2` with absolute error ≤ .000036 per channel at this cap. Never multiply by device scale again. A thin rim approaches unit transmission. The absorption swatch is never painted over the whole window.
3. For transmitted sample `v`, set `y = dot(v, (.2126,.7152,.0722))` and `sat = min(1, cap/max(max(v)−min(v),1e−9))`. Use `mix((1−.08y) × mix(vec3(y),v,sat), linear(surfaceContainer), f)`. This keeps quiet backgrounds quiet and bounds colorful artwork independently at every sample.
4. In `lighting`, keep the Fresnel and key terms together, and split off the existing `.16 × back² × band` bounce. Preserve their common gain, shadow and luminance rolloff. Let `tint(c,q) = mix(white,linear(c)/max(linear(c)),q)`. Use `tint(rim,.35)` for the key and `tint(caustic,.55)` for the bounce. Blend the two targets by their lobe weights, using white if both are zero, then apply the clamped sum as a single coverage. Add cursor light to the key weight before clamping. Hair and exterior shadow stay outside protected ink.
5. Clip RGB to [0,1], run `protectInk` last, encode once, then premultiply for the destination. Encode before premultiplication in encoded Qt targets. Keep dither before protection or outside the reading area. Do not layer a second tint, duplicate blur or animation over the protected result.

Bind `island.legibility` and `vec4(island.opticalDepth,hairAlpha)` to the sampled pass at offsets 192 and 208. Start with hair alpha .16 in light and .20 in dark. The production extension appends three `vec4` values after the 224-byte reference block. In order they are `(engine.containerRgb,f)`, `(engine.keyTint,cap)` and `(engine.bounceTint,blur)`. Keep the existing uniform prefix intact and reflect offsets from the new build. Use one optional `vec4(lightDir.xy,weight,0)` for pointer light. [Qt premultiplies QColor uniforms](https://doc.qt.io/qt-6/qml-qtquick-shadereffect.html), so numeric vectors carry the optical data.

## Legibility over a moving, mixed backdrop

Keep ink polarity stable for the whole card. Correct **each final sample beneath the ink** in the existing finish pass. This handles a white T3 Code pane, a black terminal and an album cover under one surface in the same frame. A wallpaper average, delayed CPU readback or a single average per card cannot bound all three. The v1 protocol has no label rectangles, so protect the entire fully covered face of an ink-bearing card. In local Qt rendering a known reading rectangle may restrict protection. Cover the glyph bounds plus 3 dp at full weight, feathering only in the next 6 dp outside that area. Keep glyphs at least 2 physical pixels inside full coverage.

Use [WCAG relative luminance](https://www.w3.org/TR/WCAG22/#dfn-relative-luminance) on the intended, opaque foreground and underlying background. For sRGB channel `x` in [0,1], decode with `x/12.92` at or below .04045, else `((x+.055)/1.055)^2.4`. For linear RGB, `Y = .2126r + .7152g + .0722b`. Compare `(max(Yf,Yb)+.05)/(min(Yf,Yb)+.05)` without rounding. Require [7:1 for primary ink](https://www.w3.org/WAI/WCAG22/Understanding/contrast-enhanced.html), [4.5:1 for secondary ink](https://www.w3.org/WAI/WCAG22/Understanding/contrast-minimum.html) and [3:1 for essential non-text indicators](https://www.w3.org/WAI/WCAG22/Understanding/non-text-contrast.html). Antialiased edge pixels are coverage blends. Measure solid ink and the background directly beneath the glyph, including when it moves.

For `a = Y(ink)+.05` and `b = Y(secondary)+.05`, reserve .006 luminance for SDR quantization. The worst nearest-code sRGB8 decode error is below .0045 per channel. These clauses assume final display-referred SDR, full face coverage and no later tone mapping. If a later transform invalidates those bounds, guard after that transform or choose the opaque plate.

| Theme | Bound on final background | `legibility.xyzw` for sampled passes |
|---|---|---|
| Light, dark ink | `Y ≥ L = max(7a, 4.5b) − .05 + .006` | `(1, 1−L−.10, .10, 0)` |
| Dark, light ink | `Y ≤ U = min(a/7, b/4.5) − .05 − .006` | `(0, U−.03, .03, 0)` |
| Decoration with no ink | unbounded | `(0, 1, .03, 0)` |

For a sampled color `c` use the shader's smooth shoulder. Set `risk = 1−Y(c)` for light mode and `Y(c)` for dark. With knee `k` and span `s` from the table, `d = max(0,risk−k)`, `alpha = d²/max(1e−8,risk×(d+s))`. Mix toward the target gray in `legibility.x` by `alpha`. Below the knee the color survives unchanged. Above it, corrected risk is `k + sd/(s+d) < k+s`. This proves the bound for any combination of optical effects applied **before** this operation. For the fixture `L=.3927625361` and `U=.0862284749`. Reject a palette with an invalid shoulder or failing opaque pairs.

**Reference outputs** for a flat Balanced Optical center, seed `#6750a4`, zero gleam and no rim. Each cell shows the protected sRGB8 background then primary and secondary ratios, rounded for display only.

| Underlying pixel | Light | Dark |
|---|---|---|
| `#ffffff` web / T3 Code | `#f5f4f5` · 16.86 / 9.86 | `#525253` · 7.40 / 5.11 |
| `#09090b` editor / terminal | `#acacac` · 8.15 / 4.77 | `#0b0a0d` · 18.72 / 12.94 |
| `#ff00cc` album art | `#d1a0c0` · 8.37 / 4.89 | `#743f63` · 7.56 / 5.22 |
| `#00ff80` wallpaper | `#b2e4bf` · 12.99 / 7.60 | `#405846` · 7.37 / 5.09 |

A clear lens over a decorative rail can skip the guard. Use `hasInk:true` for a moving segment lens beneath labels unless their separate opaque pair already protects them. A meaningful icon gets a protected patch or its own opaque disk. Readouts, selected tabs and badges use opaque `primary/onPrimary` or `tonal/onTonal` pairs. Avoid dimming a text group with opacity. Change the background, border or symbol for disabled state. Swap foreground and background in one frame on a mode change. Never fade dark ink through mid-gray on its way to light ink.

**Missing sampler or missing guarantee.** The zero-tap overlay cannot see another application's content. Under each label place an opaque `surfaceContainer` patch with 4 dp horizontal and 3 dp vertical inset around the glyphs, or cover the whole reading area when bounds are unknown. Keep plate and ink at unit opacity. Set `needsPlate` during startup, stale revisions, lost ownership, a legacy unguarded shader and any compositor path unable to preserve the bound through failure. An alpha estimate based on wallpaper cannot clear that flag. Reduced transparency and high-contrast mode choose solid surfaces, skip registration and discard lenses.

## Interaction model

### Droplets

Positions are dp, time is seconds, velocities are dp/s. Solve `m x″ + c x′ + k(x−target) = 0` with `m=1`. `EngineSpec.advance` evaluates the underdamped solution directly for each display frame using the supplied `dt`. Carry position and velocity across reversals. Use this integrator directly. [Qt SpringAnimation](https://doc.qt.io/qt-6/qml-qtquick-springanimation.html) has its own parameter scale.

| Channel | k | c | Target |
|---|---:|---:|---|
| Swell | 2304 | 72 | lift `p=1` on press |
| Release | 1936 | 72 | `p=0` after release or cancel |
| Switch travel | 1681 | 62 | center of committed stop |
| Slider travel | 2116 | 80 | keyboard, wheel or backend destination |
| Segmented travel | 1296 | 56 | selected cell center |
| Segmented width | 1024 | 52 | target cell width, including unequal labels |

Drag centers follow the pointer one-to-one, honoring the grab offset. Use the spring for programmatic travel and release. For clicks or key activation without a hold, swell for 72 ms of the same frame clock, then release. Clamp rendered lift to [0,1.04]. Use a short velocity estimate `v ← v + (1−exp(−dt/.030)) × (Δx/dt−v)` with `dt≥.001` on pointer samples. Between events decay `v` by `exp(−dt/.030)`, measured from the last sample. During free travel use the spring's velocity directly. Reset the estimate on a fresh grab.

| Control | Rest w × h | Δw, Δh | stretch gain | reference speed |
|---|---|---|---:|---:|
| `GlassSwitch` in a 54 × 30 track | 26 × 22 | 12, 6 | .16 | 520 |
| `GlassSlider` on a 10 dp track | 28 × 18 | 14, 8 | .16 | 900 |
| `GlassSegmented` in a 36 dp row | cell width × 30 | 8, 8 | .13 | 780 |

Let `s = 1 + gain × min(1, |v|/referenceSpeed) × min(1,p)`. Draw `w = (w0 + p Δw)s` and `h = (h0 + p Δh)/s`. Horizontal stretch conserves the swollen bounding area. Keep the center of mass under the pointer. Permit at most 4 dp visual overhang by shifting or limiting the lens near endpoints. Always clamp the semantic position to [0,1]. Neither the text baseline nor the input region stretches.

- **Switch.** Travel between `x=17` and `width−17`. Below 3 dp travel a release toggles once. Otherwise use the nearest stop with an exact midpoint retaining the old state. Emit `toggled(bool)` on change. Escape, grab loss or disable restores the bound value. Space toggles, and the accessible checked state follows the committed value.
- **Slider.** A 14 dp end pad bounds the center. Use the live local level while grabbed, coalesce `moved(real)` to one per presented frame and flush the final value. Ignore stale backend echoes during the grab. Wheel steps are 5%, arrows 1%, Home/End reach bounds. Keep the percentage readout on its own paired fill.
- **Segments.** Hit-test original cell midpoints, preserve the selected value on cancel and emit `selected(index,value)` only once per change. Resolve a new layout by item identity. A nonsemantic copy of rails, ticks and icons can travel through the lens. Draw actual Hangul/Latin labels once, above the lens. Keep arrow navigation, Space/Enter, focus and RTL order consistent with the model.
- **Stop.** One [FrameAnimation](https://doc.qt.io/qt-6/qml-qtquick-frameanimation.html) per active group. Sleep when position/width error < .05 dp, velocity < 2 dp/s, lift error < .004, lift speed < .1/s and stretch contribution < .001. Snap all values exactly and stop. A 320 ms bound after the last target/input, a frame gap ≥80 ms, hide, unmap or reduced motion snaps immediately to the current resting or held target. A held, motionless lens keeps its frozen texture. Resume only on a new event.

### Merging and light

Use the **same cubic smooth minimum** as `mergeWeight` for same-track hover and active peers. For signed distances `a,b` and positive support `k` in the same units, `h=max(1−|a−b|/k,0)`, `d=min(a,b)−k h³/6`. Blend the original gradients by `w=.5−.5 sign(a−b)(1−h²)`. Preserve the zero gradient at a neck. A centered gap `g` has midpoint distance `g/2−k/6`, hence a true bridge at **g < k/3**. For zero support take ordinary `min` or switch out the combined shader.

- Set `K=min(18 dp,1.2×min(r1,r2))`. Arm at `g≤5K/18`, release at `g≥7K/18` or when neither peer is active. Ramp `k` to K over 90 ms and back over 110 ms with OutCubic. At a 15 dp radius those distances are 5 dp in, 6 dp neck and 7 dp out. Multiply K by DPR exactly once for `mergePx`. Pad each combine level by `K/6` plus one physical AA pixel, then include the optical sampling footprint.
- Use two to four capsules in a stable, identity-ordered tree in a small local shader quad. Do not merge input regions or sequential actions. No merging unrelated islands, text, destructive controls, disabled controls or separate surfaces.
- **Directional gleam.** Default key `K0=(−.6,−.8)`. For pointer displacement `p` from the center in dp, set `q=p/max(1,|p|)` and target `normalize(K0+.55q)`. Use `.08` extra key weight on hover, `.12` on press and zero on leave. Return the direction to `K0` on leave. Retarget from the current direction and weight. Interpolate by `1−(1−clamp(elapsed/180 ms,0,1))³`, renormalize direction and set the exact target at 180 ms. Ignore unchanged physical pointer pixels. No global pointer polling, time uniform or stationary shimmer. A compositor may use its own pointer listener. The card packet never carries pointer updates.

### Window and overlay bloom

Use `NumberAnimation` with `Easing.BezierSpline`. Enter with `[.16,.84,.24,1,1,1]`, exit with `[.40,0,.90,.55,1,1]`. The last two values are the segment endpoint. Start at the indicated translation and scale. End at (0,0), scale 1. Reverse to the initial pose on dismissal. Reopen from the current presentation pose. Never scale a cached text layer. Translate the foreground with snapped baseline positions and reveal it inside the protected face. Use the transform on the glass and clip only. A faded parent can invalidate the contrast bound.

| Target | Origin | Initial dx, dy | Scale | Enter / exit ms |
|---|---|---|---:|---|
| Start Menu | bottom edge aligned to Start button | 0, +18 | .965 | 220 / 130 |
| Quick Settings | bottom-right system tray anchor | +8, +12 | .973 | 190 / 120 |
| `WindowCornerControls` snap popover | top-right maximize anchor | 0, −4 | .974 | 140 / 95 |
| `hanul-ime` language badge | caret-side edge | 0, +2 | .960 | 110 / 80 |

Mirror offsets toward the invoking edge for top/side bars or RTL. Cap the visible shape to the available work area. During a caret swap, change the semantic state immediately, keep the caret and preedit position fixed, and replace the whole `한` / `A` grapheme on the next frame. Animate only the badge shell. Skip travel when crossing outputs or relocating the caret. No per-keystroke bloom, focus theft or change to composition behavior. With reduced motion, use the final geometry immediately, disable swell, merges and tracking light, and retain color, focus and selection cues.

## QML and compositor handoff

[EngineSpec.qml](../qml/EngineSpec.qml) exposes an ordinary Qt Quick object and its inline `EngineSpec.LumenGlass` descriptor. The file ends with integration examples. It does not import an unavailable plugin, create a window or install a singleton. Put one instance behind `Theme.lumen`, then split out a production `LumenGlass.qml` that paints the selected renderer. Keep `GlassSwitch.checked/toggled`, `GlassSlider.value/moved` and `GlassSegmented.model/currentIndex/selected` as the public interaction APIs. Consumers keep their own bindings.

| Case | One owner of the underlay | Rendering contract |
|---|---|---|
| External island, proven active commit | `compositor` | compositor pass 0 below native text. No QML film, second blur, replica or Qt shadow over the guarded face |
| Same-window, ready, opaque source | `refract` | Tier A `liquid_glass_refract.frag.qsb`, pass 1 or pass 3 for grouped capsules. Coexists with an outer compositor card |
| External, unprepared or unsupported | `overlay` | Tier A `liquid_glass_overlay.frag.qsb`, pass 2. Ordinary compositor blur may supply the base only when no other renderer owns it. Use a reading plate |
| Missing shader/texture, reduced transparency or software renderer | `solid` | plain `surfaceContainer` and paired ink. Keep geometry, controls and keyboard behavior |

The filenames refer to the staged shell wrappers. Match QSB reflection to the actual QML property names, types and binding numbers. A rebuilt pass with a changed block needs its matching wrapper. A sampled source is an opaque sibling copy of the rail or segment artwork in the **same window**. Keep text, shadows, hover handlers and the lens out of the source tree. Allocate one fixed maximum-size padded texture per active control/group, scale via UV and clamp at edges. Set [ShaderEffectSource](https://doc.qt.io/qt-6/qml-qtquick-shadereffectsource.html) `live:false` and `recursive:false`. Call `scheduleUpdate()` once when the source is first needed and once per coalesced source change. Moving UV alone needs no new capture. Release the texture when unused. Never request screen capture as a fallback.

### Card lifecycle

Follow [the compositor design](02-compositor-engine.md) and [the C++ v1 header](../compositor/DESIGN.hpp). The QML signal is a request to the bridge. It cannot itself establish Wayland commit ordering.

1. **Collect.** One native owner per actual `wl_surface`, on Qt's existing connection. At scene synchronization map each visible outer item through its ancestors to an axis-aligned surface-local box. Include the uniform scale in the radius. Do this again after a parent movement, resize, output change or overlay animation. Reject rotation, nonuniform scaling or clipping that cannot be represented exactly. Never send shadow padding, hit masks, trigger windows, transparent full-window bounds or inner controls.
2. **Encode.** `card(id, box, radius, tier, hasInk)` gives `[id,x,y,w,h,r,power,style]`. Pack a little-endian u32, six signed 24.8 fixed-point words and a u32, 32 bytes total. Round geometry ×256 once. Clamp r to half the short side after quantization. The compositor applies output scale and transform. For id 42, `(-1.125,.5,100,43)`, r=16, Balanced in light mode, expect `[42,-288,128,25600,11008,4096,1024,2]`. Styles are 0 neutral, 1 light ink on dark and 2 dark ink on light. Stable IDs are local to one surface. Require unique positive IDs, ≤64 cards in paint order and the header's ±32768 logical bounds.
3. **Stage.** `replace(owner,islands)` emits `replaceRequested(owner,cards,profiles,revision)`. `profiles` contains `[id,material]` pairs for the proposed `set_profile` extension (Clear 0, Balanced 1, Focused 2). Keep them out of the eight-word card. The native adapter parses `revision` as a positive decimal u64 without conversion through a JavaScript number. Without the extension, use a pre-agreed owner profile. Examples are `qs-bar`, `qs-start-menu` and `qs-control-center` for Balanced and `qs-settings`, `qs-agent-hub` and `qs-launcher` for Focused. A namespace only selects a preset after verifying ownership. A missing preset or revision falls back. Send no raw wallpaper or desktop pixels.
4. **Own one frame.** The native adapter deduplicates unchanged lists, holds the server-issued generation and strictly increasing 64-bit serial, and binds each change to the corresponding buffer using the verified pre-commit path. During `prepare` keep the fallback. After `prepared`, stage `activate` and remove the competing Qt glass in the matching buffer. `compositorActive` means ownership of that buffer. `active` confirms the transition. Only set `guardVerified` with a matching revision, valid transform, full opacity and verified protection. If a backend could lose its guard before a client repaint, retain the client reading plate or require an independently guaranteed compositor substitute. Abrupt plugin loss can otherwise expose a transition frame.
5. **Replace or clear.** Send later changed lists atomically. On invalid/duplicate/overflow, restore the fallback and request a clear. `replace(owner,[])` means `clear`, including before hide or a planned renderer change. On rejection/revocation, shader failure or backend loss, drop pending state, request one repaint and reprepare only on a capability or layout event. Ignore stale replies. Unmap/destroy releases the entire binding. A paused or hidden menu creates no frame requests.

Keep per-card old and new paint damage separate. Invalidate the pyramid on lower or unknown damage in the read region, capture footprint or kernel changes and cache lifetime events such as output or context loss. Light, palette and guarded-ink changes normally invalidate the finish only. Require **zero LumenGlass-generated frames, resampling, timer wakeups and IPC** once an undamaged scene settles. A video or blinking cursor behind a card is real damage. No battery switch or periodic refresh is involved.

## System-theme publication

The existing `~/.local/bin/system-theme` accepts `get`, `toggle`, `light` and `dark`. It checks 14 files under `~/.config/system-themes/{light,dark}/`, copies them to live destinations, writes the plain mode to `~/.local/state/system-theme` and sends desktop updates. It currently has no HCT input, palette transaction or direct `hanul-ime` target. The following is the proposed extension. No preset or live file is changed by the reference.

- Serialize generation and application with one user-scoped lock. Resolve `toggle` once. Render **both** preset trees from typed template fields. Preserve unrelated settings, typography, keyboard behavior, ANSI syntax colors, lock policy and the existing icon mode. Require complete, nonempty files, valid color syntax and every ink/active-pair check. Reject invalid, stale or partial input and leave the last good state available.
- Stage the pair under a new immutable revision. The proposed `~/.local/state/lumen-glass/current.json` is `{"schema":1,"revision":"42","mode":"dark","seed":"#6750a4","light":{…},"dark":{…}}`, with exactly the role dictionaries in the appendix. Increment the decimal-string revision on **every** publication, including a mode-only change. Keep the existing mode file a single word. Use same-directory temporary files and rename for each destination. Journal prior destinations for rollback. Multiple independent files cannot be atomically replaced in a single rename.
- Publish the complete JSON last as the reader commit point. On pre-commit failure restore previous files and mode. On startup finish or roll back an interrupted transaction before refresh. A notification failure can be retried on the next explicit apply. Preserve the existing GNOME color-scheme/icon updates, Hyprland reload, Fcitx classic UI reload and Kitty `SIGUSR1`. Toolkit reload support varies, so verify running apps and fresh launches separately.
- Watch the **directory** for an atomic replacement, then read and validate once. Replace `Theme.validatedSnapshot` wholesale. Quickshell, the compositor and the IME consume the same resolved mode and revision. Keep prior and current palettes until all active surfaces transition. A stale compositor gets a protected fallback. No file polling, wallpaper access in the compositor, per-keystroke parsing or separate per-app seed selection.

| Preset / reader | Mapping and constraints |
|---|---|
| `gtk3.css`, `gtk4.css` | named window/view colors use `surface/ink`, panels `surfaceContainer`, selection `tonal/onTonal`, suggested action `primary/onPrimary`. Test GTK 3, GTK 4 and apps that honor only the desktop light/dark preference |
| `qt6.conf`, `kdeglobals` | qt6ct Window/Base, Text/WindowText, Highlight/HighlightedText and KDE Window/View/Selection groups use the same pairs. Keep active, inactive and disabled entries and Qt palette indices intact |
| `kitty.conf` | theme background and foreground use `surface/ink`, cursor and cursor text `primary/onPrimary`, selection `tonal/onTonal`. Keep terminal opacity at 1 for the guaranteed pairs. Preserve ANSI 0–15 independently |
| `decorations.lua` | active border `primary`, inactive `outline`. Serialize into the existing Hyprland Lua color format with opaque alpha. Preserve rules, corners and input geometry |
| `hyprlock.conf` | use the paired opaque canvas for protected content. No capture, profile registration or desktop samples while locked |
| `fcitx-theme.conf`, `fcitx-panel.svg`, `fcitx-highlight.svg`, `fcitx-check.svg`, `fcitx-prev.svg`, `fcitx-next.svg`, `fcitx-submenu.svg` | panel `surfaceContainer/ink`, selection `tonal/onTonal`, active mark `primary`. Preserve SVG geometry and margins. This covers Fcitx classic UI only |
| `Theme.qml`, `hanul-ime` | map `fg/fgSecondary` to `ink/secondary`, `accent/accentFg` to `primary/onPrimary`, `glassBodyColor` to `surfaceContainer`. A proposed IME reader uses `tonal/onTonal` for language state and `ink` for labels. Keep independent IME rendering functional with the fixture on cold start. Never require Fcitx to deliver this snapshot |

Opaque GTK, Qt and Kitty windows participate through color roles. Cross-client refraction belongs to an opted-in renderer. Native applications need their own support to opt in.

## Verification and handoff

**Measured here, Python 3.14.10.** Each fixture had 25 warmups and 500 measured calls. Times cover both palettes. They exclude image decode, interpreter startup, serialization, disk I/O, application reloads and GPU work.

| Input | First run elapsed p95 | Repeat elapsed p95 | Repeat thread CPU p95 | Repeat max elapsed |
|---|---:|---:|---:|---:|
| Seed `#6750a4` | 0.25 ms | 3.26 ms | 0.55 ms | 9.04 ms |
| Synthetic 1920 × 1200 decoded RGBA8 | 0.78 ms | 4.91 ms | 1.77 ms | 25.03 ms |

The repeat wallpaper run used at most 1.95 ms of thread CPU per call. A separate stress run with 2,048 random seeds and 2,048 predecoded 32 × 32 frame calls had elapsed p95 of 0.46 and 1.03 ms respectively. **The <10 ms target holds at warm p95.** The elapsed-time outlier rules out a hard deadline guarantee. Generate asynchronously in an existing worker, retain the last validated pair or the fixture until completion, and discard superseded jobs by generation. The UI never waits for extraction, even on first paint. Opening a menu costs no generation.

The solver round-tripped 5,007 sRGB inputs exactly in a sample test. A separate 768-seed × 2-mode sweep tested 96 post-optics RGB values per mode (147,456 protected results after encoding). Minima were 7.302 for primary, 4.708 for secondary, 7.614 for `onPrimary` and 9.004 for `onTonal`. These are numerical checks. They establish no live GPU, display, battery or application-reload result.

Qt 6.12.1 loaded the descriptor from a separate offscreen QML file. The exported fixture matched the Python result. The C++20 header's `validate` accepted the QML-generated cards and profile bindings for both modes and a clear request. The check included fractional and negative coordinates, a maximum u32 ID and a maximum u64 revision carried as a string.

**Integration acceptance**

1. Run `/usr/lib/qt6/bin/qmllint --max-warnings 0 qml/EngineSpec.qml` and load it from a second QML file. Exercise light/dark replacement, unknown guard, denied compositor, shader failure, hidden panel, duplicate ID, 65 cards, stale serial, remap, reduced transparency and reduced motion. Check one visible underlay and a readable foreground in every case.
2. At 1×, 1.5× and 2× put white, `#09090b`, saturated blocks and a one-pixel checker under a **single** bar. Slide the boundaries through English, Hangul, an IME caret, a selected control and a focus ring. Compare foreground tokens against the final background sampled from an identical frame without foreground. Exercise the brightest gleam, clipping, animation reversal and an entire mode swap. Reject any ratio below threshold. Verify no chromatic fringes in foreground glyphs.
3. Repeat a start/close reversal, quick flyout, snap hover, slider drag, 10 s still press and IME language swap at 60 and 120 Hz. Compare the same elapsed-time positions. Verify one action per commit, no stale captures, and no merge across unrelated buttons. Trace scene swaps, capture updates, card submissions, compositor cache rebuilds and finish calls. After settling on an undamaged background all five deltas must be zero for 10 s. Separately test video and cursor damage with the [power harness](../bench/measure_power.sh).
4. Test the proposed exporter in a disposable prefix. Omit one required SVG and inject a failed copy. Both modes and the old revision must remain usable. Switch light/dark twice and verify matching revision, selected text, terminal colors, border, shortcut behavior and IME position. Check failures on cold start and with pinned neutral, transparent, malformed and high-chroma inputs.

## Appendix · executable reference

To rerun the numerical checks from the engine root, extract the Python blocks from this document into one process.

```sh
awk '/^```python$/ { run=1; next } /^```$/ { run=0 } run' docs/04-interaction-and-materialyou.md | python3 -B -
```

The blocks use the Python 3.9+ standard library and perform no file or session changes. `palette(seed)` returns both modes. `wallpaper_seed` accepts a contiguous buffer with byte stride including row padding. The input must already be color-managed. Use `dict(palette(seed), schema=1, mode="light", revision="42")` as the complete example snapshot.

The matrix M combines linear sRGB → XYZ, CAT16, illuminant discount and adaptation on [0,1]. I is its inverse. W is the achromatic white response divided by Nbb, Z is `c z`, G is the chroma factor and E is `12500 Ncb/13` under average surround. The [CAM16 definitions](https://github.com/material-foundation/material-color-utilities/blob/main/typescript/hct/cam16.ts) and [published color tests](https://github.com/material-foundation/material-color-utilities/blob/main/typescript/hct/hct_test.ts) provide independent checks. The bounded solver targets the role table above. A failed solve reduces chroma at constant hue and tone before falling back to the L* neutral.

### Generator

```python
import math as m

# Linear sRGB on [0,1] -> discounted CAT16 responses, and the inverse.
M = ((.12008335687845, .23896944921709, .02795742885861),
     (.05891086651376, .29785502573439, .03270666104008),
     (.01014669249164, .05364214359187, .32979401770712))
I = ((13.73219870959, -11.00425119075, -.07278681089),
     (-2.71815969078, 5.59658046594, -.32460474828),
     (.01962289960, -.57173814539, 3.08723319781))
W, Z, G, E = 29.48218282332, 1.317327002254, .883452567041, 977.806904275

def decode(x):
    return x / 12.92 if x <= .04045 else ((x + .055) / 1.055)**2.4

def encode(x):
    u = 12.92*x if x <= .0031308 else 1.055*x**(1/2.4) - .055
    return min(255, max(0, int(255*u + .5)))

def linear(hexcolor):
    return tuple(decode(c / 255) for c in bytes.fromhex(hexcolor[1:]))

def Y(rgb):
    r, g, b = rgb
    return .2126*r + .7152*g + .0722*b

def hct(rgb):
    r, g, b = rgb
    if r == g == b == 0:
        return 0., 0., 0.
    l, n, s = (400 / (1 + 27.13 / (a*r+d*g+e*b)**.42)
               for a, d, e in M)
    u, v = l - n + (s-n)/11, (l+n-2*s)/9
    h = m.atan2(v, u)
    j = ((2*l+n+.05*s) / W)**Z
    k = E*(3.8+m.cos(h+2))*m.hypot(u, v) / (l+n+1.05*s+.305)
    y = Y(rgb)
    t = 116*y**(1/3)-16 if y > (6/29)**3 else y*24389/27
    return m.degrees(h) % 360, G*m.sqrt(j)*k**.9, t

def tone(h, c, t):
    y = ((t+16)/116)**3 if t > 8 else 27*t/24389
    theta = m.radians(h)
    x, z = m.cos(theta), m.sin(theta)
    eccentricity = E*(3.8 + m.cos(theta+2))
    dl, dn, ds = (451*x+288*z)/1403, (-891*x-261*z)/1403, (-220*x-6300*z)/1403
    (ir, ig, ib), (jr, jg, jb), (kr, kg, kb) = I

    def solve(chroma):
        j = m.sqrt(y)
        for _ in range(9):
            p = W * j**(1/Z)
            k = (chroma / (G*m.sqrt(j)))**(1/.9)
            radius = (p+.305)*k / (eccentricity + k*(11*x+108*z)/23)
            q = p/3.05
            l, n, s = q + radius*dl, q + radius*dn, q + radius*ds
            if min(l, n, s) < 0:
                return None
            a = (27.13*l/(400-l))**(1/.42)
            b = (27.13*n/(400-n))**(1/.42)
            d = (27.13*s/(400-s))**(1/.42)
            rgb = ir*a+ig*b+ib*d, jr*a+jg*b+jb*d, kr*a+kg*b+kb*d
            actual = Y(rgb)
            if actual <= 0:
                return None
            if abs(actual-y) < 1e-8:
                return rgb if min(rgb) >= -1e-7 and max(rgb) <= 1.0000001 else None
            j *= m.sqrt(y / actual)
        return None

    rgb = solve(c) if c > 0 and 0 < t < 100 else None
    if rgb is None and c > 0 and 0 < t < 100:
        lo, hi = 0., c
        for _ in range(14):
            mid = (lo+hi)/2
            trial = solve(mid)
            if trial is None:
                hi = mid
            else:
                lo, rgb = mid, trial
    return "#" + bytes(encode(v) for v in (rgb or (y, y, y))).hex()

DEFAULT = "#6750a4"

def wallpaper_seed(rgba, width, height, stride):
    data = memoryview(rgba).cast("B")
    if width < 1 or height < 1 or stride < 4*width or len(data) < stride*height:
        raise ValueError("invalid RGBA8 frame")
    bins = {}
    offsets = [4*((2*i+1)*width//64) for i in range(32)]
    for j in range(32):
        row = ((2*j+1)*height//64)*stride
        for offset in offsets:
            o = row + offset
            if data[o+3] < 224:
                continue
            r, g, b = data[o], data[o+1], data[o+2]
            key = (r>>5)*64 + (g>>5)*8 + (b>>5)
            cell = bins.get(key)
            if cell is None:
                cell = bins[key] = [0, 0, 0, 0]
            cell[0] += 1
            cell[1] += r
            cell[2] += g
            cell[3] += b
    choices = []
    for key in sorted(bins, key=lambda k: (-bins[k][0], k))[:24]:
        count, *sums = bins[key]
        if count < 4:
            continue
        seed = "#" + bytes((u+count//2)//count for u in sums).hex()
        _, c, t = hct(linear(seed))
        if c >= 8 and 12 <= t <= 92:
            score = count**.7 * (.42 + min(c, 60)/60) * (1-abs(t-55)/100)
            choices.append((score, -key, seed))
    return max(choices, default=(0, 0, DEFAULT))[2]

def palette(seed):
    if len(seed) != 7 or seed[0] != "#" or len(bytes.fromhex(seed[1:])) != 3:
        raise ValueError("expected #RRGGBB")
    h, c, _ = hct(linear(seed))
    if c < 8:
        h, accent = 285., 24.
    else:
        accent = min(52., max(32., .72*c+8))
    roles = { # hue offset, chroma, light tone, dark tone
        "surface": (0, 4, 98, 6), "surfaceContainer": (0, 7, 96, 10),
        "ink": (0, 5, 6, 98), "secondary": (0, 7, 26, 84),
        "primary": (0, accent, 34, 82), "onPrimary": (0, 4, 98, 8),
        "tonal": (0, 20, 89, 28), "onTonal": (0, 10, 12, 96),
        "outline": (0, 10, 46, 63), "absorption": (0, 8, 78, 78),
        "rim": (0, 5, 96, 96), "caustic": (12, 14, 84, 84)
    }
    pair = {"seed": seed.lower(), "light": {}, "dark": {}}
    cache = {}
    for role, (offset, chroma, light, dark) in roles.items():
        for mode, t in (("light", light), ("dark", dark)):
            key = ((h+offset) % 360, chroma, t)
            if key not in cache:
                cache[key] = tone(*key)
            pair[mode][role] = cache[key]
    for mode in ("light", "dark"):
        p = pair[mode]
        ref = linear(p["absorption"])
        p["sigma"] = [round(.01+.06*(1-v/max(ref)), 8) for v in ref]
        a, b = (Y(linear(p[k]))+.05 for k in ("ink", "secondary"))
        p["guard"] = (max(7*a, 4.5*b)-.05+.006 if mode == "light"
                      else min(a/7, b/4.5)-.05-.006)
    return pair
```

### Reference finish and checks

```python
def ratio(a, b):
    x, y = Y(linear(a)) + .05, Y(linear(b)) + .05
    return max(x, y) / min(x, y)

def protect(b, p, light):
    g = p["guard"]
    risk, limit, span = (1-Y(b), 1-g, .10) if light else (Y(b), g, .03)
    over = max(0., risk - (limit-span))
    alpha = over**2 / max(1e-8, risk*(over+span))
    return "#" + bytes(encode(v + alpha*(int(light)-v)) for v in b).hex()

def center(color, p, light, path=1.10, film=.055, cap=.38):
    a = linear(p["surfaceContainer"])
    tau = [min(.06, s*path) for s in p["sigma"]]
    rgb = [x*(1-t+.5*t*t) for x, t in zip(linear(color), tau)]
    y = Y(rgb)
    sat = min(1., cap / max(1e-9, max(rgb)-min(rgb)))
    b = [(1-film)*(1-.08*y)*(y+sat*(x-y)) + film*z for x, z in zip(rgb, a)]
    return protect(b, p, light)

def check(pair):
    for mode in ("light", "dark"):
        p = pair[mode]
        assert ratio(p["onPrimary"], p["primary"]) >= 7
        assert ratio(p["onTonal"], p["tonal"]) >= 7
        for bg in (p["surface"], p["surfaceContainer"], p["tonal"]):
            assert ratio(p["ink"], bg) >= 7
            assert ratio(p["secondary"], bg) >= 4.5
        for c in ("#ffffff", "#09090b", "#ff00cc", "#00ff80", "#000000"):
            bg = center(c, p, mode == "light")
            assert ratio(p["ink"], bg) >= 7
            assert ratio(p["secondary"], bg) >= 4.5

for rgb, ref in (("#ff0000", (27.408, 113.358, 53.233)),
                 ("#00ff00", (142.140, 108.410, 87.737)),
                 ("#0000ff", (282.788, 87.231, 32.303))):
    result = hct(linear(rgb))
    assert all(abs(x-z) < .001 for x, z in zip(result, ref))
    assert tone(*result) == rgb
assert tone(282.788, 87.230, 90) == "#e0e0ff"
assert wallpaper_seed(bytes(4), 1, 1, 4) == DEFAULT
for seed in (DEFAULT, "#000000", "#ffffff", "#ff0099", "#00ff80"):
    check(palette(seed))
```

### Timing

```python
import random, statistics, time

# The frame is already decoded. Only the 32x32 stratified sample sites matter.
rng = random.Random(17)
w, h = 1920, 1200
buf = bytearray(w*h*4)
for j in range(32):
    for i in range(32):
        o = 4*(((2*j+1)*h//64)*w + (2*i+1)*w//64)
        buf[o:o+4] = rng.randbytes(3) + b"\xff"

def from_frame():
    return palette(wallpaper_seed(buf, w, h, w*4))

for generate in (lambda: palette(DEFAULT), from_frame):
    for _ in range(25):
        check(generate())
    samples = []
    cpu = []
    for _ in range(500):
        work = time.thread_time_ns()
        start = time.perf_counter_ns()
        result = generate()
        samples.append((time.perf_counter_ns()-start)/1e6)
        cpu.append((time.thread_time_ns()-work)/1e6)
    check(result)
    print(result["seed"], "CPU ms p50/p95/max", statistics.median(cpu),
          statistics.quantiles(cpu, n=100)[94], max(cpu))
    print(result["seed"], "wall ms p50/p95/max", statistics.median(samples),
          statistics.quantiles(samples, n=100)[94], max(samples))
```

### Reproduce the round-trip and contrast sweeps

```python
import itertools

rng = random.Random(5)
seeds = [DEFAULT, "#ff0000", "#00ff00", "#0000ff", "#ffffff", "#000000", "#09090b"]
seeds.extend("#%06x" % rng.randrange(1 << 24) for _ in range(5000))
for seed in seeds:
    assert tone(*hct(linear(seed))) == seed

rng = random.Random(813)
worst = [21.] * 4
grid = list(itertools.product((0., .04, .5, 1.), repeat=3))
for _ in range(768):
    pair = palette("#%06x" % rng.randrange(1 << 24))
    check(pair)
    for mode in ("light", "dark"):
        p = pair[mode]
        worst[2] = min(worst[2], ratio(p["onPrimary"], p["primary"]))
        worst[3] = min(worst[3], ratio(p["onTonal"], p["tonal"]))
        for rgb in grid + [tuple(rng.random() for _ in range(3)) for _ in range(32)]:
            bg = protect(rgb, p, mode == "light")
            for i, role in enumerate(("ink", "secondary")):
                worst[i] = min(worst[i], ratio(p[role], bg))
assert all(x >= limit for x, limit in zip(worst, (7, 4.5, 7, 7)))
print("Minimum ratios", worst)
```
