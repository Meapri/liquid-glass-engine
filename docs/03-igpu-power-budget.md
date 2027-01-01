# 03 · Always-on glass on the Core 5 320

**Decision.** Keep glass enabled on both power sources. For each visible island, capture directly into a full-size texture, reduce to half size, then reconstruct, refract, protect ink and blend in one full-detail draw. Retain the two small textures. When nothing changes, issue **zero glass draws and zero wakeups**. A brighter OLED image keeps drawing power even when the GPU sleeps.

The [compositor contract](./02-compositor-engine.md) and [portable planner](../compositor/DESIGN.hpp) define this three-draw path. The [passive harness](../bench/measure_power.sh) measures the running system. A separate [offscreen test](#reproduce-the-offscreen-test) below measures a simplified GPU workload. The battery deltas below are targets. Controlled A/B validation is still pending.

## Release limits

These are proposed acceptance gates for this single 60 Hz output. Compare matching runs with and without the material in a test build, using the same widgets, scene, output, workload and power profile. Measure total system power including the panel. Also run a pixel-matched comparison to isolate rendering overhead. Never select a different path just because AC was removed.

| Workload | Maximum increment or pool limit | Required behavior |
|---|---:|---|
| Settled desktop, static glass | **0.10 W** | No self-scheduled frames, timers, backdrop refills, polling or readbacks. Additional Hyprland + shell RCS duty ≤0.05 percentage points. |
| Caret flashing twice per second | **0.15 W** | Zero refills outside source support. At most one refill per affected island per transition, no animation tail. |
| Typing at 5 keys/s with the caret active | **0.25 W** | Coalesce all damage into the next demanded frame. No global blur or periodic retry. |
| Continuous scroll or drag at 60 Hz | **0.75 W** | Glass GPU time ≤1.0 ms p95 and ≤2.0 ms p99 for all islands together. Added CPU submission ≤0.30 ms p95. Whole render ≤12.0 ms p95 and ≤15.0 ms p99. Fewer than 0.1% of active presentation intervals over 25 ms. |
| All workloads | **96 MiB** total private FBO pool (128 MiB at most), **48 MiB** steady target. The backdrop is captured pixel by pixel, four times the memory of a capture at half the size | 100,663,296-byte allocation budget including padding, old and staged replacements, in-flight and pooled images. Count retained shell-side effect textures too when budgeting the whole effect. |

At the historical proxy of 7.06 W and the observed 61.089 Wh full capacity, adding 0.10 W continuously would reduce ideal runtime from 8.65 h to 8.53 h, about 7.3 minutes or 1.4%. This is a sensitivity calculation. For base draw `P` and added load `d` the fractional loss is `d/(P+d)`. At a 4 W base the same 0.10 W costs 2.44%. For a mixed day weight the deltas by time in each **mutually exclusive** state.

## What is actually in this laptop

Inspected on 2026-12-29, Asia/Seoul, with a final sample ending just after midnight on December 30. All sizes below use physical pixels unless marked logical. MB and GB/s use powers of 1000. MiB uses 1,048,576 bytes.

| Component | Observed on the HP OmniBook 5 Laptop 14-mh0xxx |
|---|---|
| CPU and package | Core 5 320, Wildcat Lake, 2 P + 4 LP-E, 6 threads, 6 MB CPU L3. Intel specifies 15 W base and 35 W maximum turbo. The local package powercap exposed long/short limits of 25/35 W at inspection. These are shared package limits, neither a GPU allowance nor battery draw. |
| GPU | Intel Graphics `8086:fd80` rev 01 at `0000:00:02.0`. CachyOS kernel `7.4.0-6-cachyos`, `xe`, `card1` and `renderD128`. Graphics GT0 IP 30.3.1, media GT1 IP 30.2.0. One render engine (RCS), one copy engine and one compute engine on GT0. No device-local VRAM region. |
| Physical execution units | Read-only `DRM_IOCTL_XE_DEVICE_QUERY` on the render node returned geometry and compute DSS masks `0x3`, SIMD16 EU mask per DSS `0xff` and L3 bank mask `0x3`. Geometry and compute refer to the **same two** Xe3-LPG cores. That gives 2 × 8 = 16 vector engines, 256 FP32 lanes. GT timestamp reference **19,200,000 Hz**. |
| GPU power management | `tile0/gt0/freq0` reported RPn 100, RPe 1000, RP0 2500 MHz, requested limits 1000–2500 MHz, profile `base`. `act_freq` is resolved MHz and may read 0 between bursts. `cur_freq` is requested MHz. Power profile was `balanced`. Never pin clocks to make timing numbers look better. |
| Memory | 16 GiB onboard. The udev DMI database reports LPDDR5, `CONFIGURED_SPEED_MTS=6400`, rank 2, part `TEL5XMF64ECB-128G`. Its 9600 MT/s part field is not the configured rate. The reported data/total widths of 19/16 bits conflict, and EDAC reported an inconsistent 52,224 MiB DDR4. Do not infer bus population from those fields. |
| Output | Samsung Display `SDC425A` eDP-1, DisplayID OLED, 301.8 × 188.6 mm, gamma 2.20, 300 cd/m² at both full and 10% coverage, suggested SDR range 4–300 cd/m². An 8-bpc RGB interface, XRGB8888 scanout, 1920 × 1200 at 60.000 Hz, VRR off, DPMS on, scale 1.5. Brightness read 300/300 in raw control units. EDID and the slider do not measure actual luminance. |
| Software | Hyprland 0.57.2 (`11cbc6c5`), Quickshell 0.3.2, Mesa 26.3.3. `glxinfo -B` identified accelerated WCL and unified memory. Wayland EGL 1.5 `iris`, desktop GL 4.6 / GLSL 4.60, GLES 3.2 / ESSL 3.20. The Intel Vulkan ICD reported WCL, API 1.4.363, support for `shaderFloat16` and 64 valid timestamp bits on the graphics queue. |

[Intel's SKU sheet](https://www.intel.com/content/www/us/en/products/sku/246018/intel-core-5-processor-320-6m-cache-up-to-4-60-ghz/specifications.html) gives the part limits. [Intel datasheet 913965, sections 15 and 20](https://www.mouser.com/catalog/specsheets/Intel_913965_001.pdf#page=131) describes one x64 controller with up to four x16 LPDDR subchannels, memory speed changes and Xe3. At 6400 MT/s the **interface ceiling** is `6400×10⁶ × 64/8 = 51.2 GB/s` assuming all lanes. A 32-bit sensitivity case is 25.6 GB/s. At the SKU maximum 7467 MT/s the x64 figure would be 59.736 GB/s. Use **51.2 as an upper bound** here. The physical data pins, active lane population and memory clock residency were not measured directly. CPU, display and GPU share DRAM, and low-power operating points can reduce throughput.

**Measured GPU streaming rate.** In three AC-powered runs at 23:58:56–23:59:04 KST a Vulkan compute copy with one integer XOR per word delivered **46.27, 43.99 and 42.81 GB/s** median useful read + write traffic. That is consistent with the x64 case. It does not prove wiring or measure physical DRAM transactions. For each run, initialize a private 64 MiB coherent buffer with pseudorandom bytes, bind as an aligned `uvec4` array and dispatch 32,768 groups of 64. Invocation `i` writes `x[i+2097152] = x[i] ^ uvec4(0x51fce087u)`. Check output words including both ends. Exclude initialization, use eight warm-ups and 32 timed dispatches, and divide 67,108,864 useful bytes by each GPU timestamp interval. Median times were 1.450, 1.526 and 1.568 ms. This is a short streaming workload. The compositor has cache reuse, texture filtering and competing CPU traffic. Do not reserve 43 GB/s for glass or extrapolate the AC burst rate to battery.

To reproduce the hardware checks, inspect `lscpu`, `lspci -nnk -s 00:02.0`, `udevadm info -q property -p /sys/devices/virtual/dmi/id` (the `MEMORY_DEVICE_0_*` fields), `edid-decode /sys/class/drm/card1-eDP-1/edid`, `hyprctl -j monitors`, `glxinfo -B` and `eglinfo -p wayland -s`. The topology queries were `ENGINES`, `GT_LIST`, `GT_TOPOLOGY` and `MEM_REGIONS` as defined in [the installed Xe UAPI](/usr/include/drm/xe_drm.h). Vulkan capabilities came from `vkGetPhysicalDeviceProperties`, `vkGetPhysicalDeviceFeatures2` and `vkGetPhysicalDeviceFormatProperties` via `libvulkan.so.1`. [Xe frequency documentation](https://docs.kernel.org/gpu/xe/xe_gt_freq.html) distinguishes resolved from requested clocks.

## Battery and GPU baseline

**A simultaneous idle discharge measurement was unavailable.** Compiler jobs saturated all six CPUs during discharge. AC came online at about 23:39 and the pack started charging. The intervals below describe different workloads. None measures a glass-on versus glass-off delta.

| Local time | Observation | What can be concluded |
|---|---|---|
| 23:21–23:26 | UPower BAT0 discharge history, 11 updates. Median **7.059 W**, range **6.704–8.509 W**, unweighted mean 7.506 W. | Recent lower-load reference. CPU use, scene and GPU counters were not recorded then. It is an idle proxy only. |
| 23:34:12–23:36:42 | BAT0 discharging, OB03XL, 62.169 Wh design / 61.089 Wh full. `energy_now` fell from 30,849,000 to 30,028,000 µWh in 149.990 s. **19.705 W** whole-system estimate. CPU busy 99.74%, GT0 C6 77.40%. | A measured **loaded** baseline. The raw `power_now` mean of 727.907 W across 31 reads is physically implausible. UPower's five rate updates averaged 19.37 W. |
| Same 149.990 s | Hyprland PID 981, client 16, **134,165,149 / 2,880,040,344** RCS ticks = **4.6584%**. Quickshell PID 277754, client 5356, **2,810,718 / 2,879,897,763** = **0.0976%**. Other Hyprland clients had zero delta. | Each denominator advances at about 19.2 MHz, independent of a 1–2.5 GHz GT request. These are client render-engine duty fractions. |
| 23:40:09–23:40:39 | A quiet compositor interval. Hyprland **14,208 / 576,271,058 = 0.00247%**, Quickshell **0 / 576,433,199 = 0%**. GT0 C6 92.31%, CPU busy 87.46%, charging. | A measured low-activity GPU reference for those clients only. No corresponding battery discharge power is available. |
| 23:49:06, 5.002 s | Executed `./bench/measure_power.sh 5 --pid 981 --pid 584953` after Quickshell restarted. Six reads, BAT0 charging 38.913 W mean, ADP1 online. CPU busy 100%, CPU sampled mean 2642.9 MHz. GT0 actual samples 0 MHz, request 1000 MHz, C6 93.71%. Hyprland **2,184,959 / 96,360,577 = 2.2675%**, Quickshell **0 ticks, 0%**. | Live smoke test passed. The harness correctly withheld discharge estimates. The instantaneous frequency samples missed short render bursts. Neither charging current nor sampled MHz gives system power. |
| 23:57:13, 5.001 s | Final default `./bench/measure_power.sh 5` test. CPU busy 9.06%, mean 1194 MHz, C6 87.29%. Hyprland **1,833,973 / 96,458,269 = 1.9013%**, Quickshell **0 ticks**. | Correctly detected the live session, deduplicated 12→4 and 4→1 descriptors and withheld the 45.637 W charge rate from discharge results. |
| 23:57:18, 60.001 s | Lower host load with no injected benchmark workload. CPU busy 8.33%, C6 90.01%. Hyprland **22,160,738 / 1,152,373,888 = 1.9231%**, Quickshell **204,419 / 1,152,376,491 = 0.0177%**. | AC still connected. This is a live desktop GPU baseline with background activity, not a controlled static screen. |
| 23:59:59, 75.001 s | Passive repeat with no simultaneous diagnostic probes. Hyprland **28,152,171 / 1,440,296,751 = 1.9546%**, Quickshell **127,293 / 1,440,280,113 = 0.0088%**. CPU busy 13.73%, GT0 C6 89.58%. | Charging throughout. The foreground render-engine duty is similar to the prior minute. This run exceeds the proposed idle CPU threshold. |

**Why the raw watts fail.** For example, `power_now=729183000` µW and `voltage_now=11419000` µV imply roughly 63.86 A. A sign-wrapped 16-bit milliamp reading could produce this pattern. The diagnostic expression `65.536 × volts − raw_watts` averaged 19.16 W in the loaded run. Linux [documents a similar signed current issue](https://kernel.googlesource.com/pub/scm/linux/kernel/git/torvalds/linux/%2B/master/drivers/acpi/battery.c) for batteries reporting mA. This pack exposes power in µW. The agreement does not establish its firmware mapping. The harness never silently corrects the value. It retains raw readings, rejects implausible ones and computes `(start_µWh − end_µWh) × 0.0036 / elapsed_s` only for a valid discharge. The [Linux supply ABI](https://docs.kernel.org/power/power_supply_class.html) distinguishes energy from charge. A rate based on the observed ~11–12 mWh steps has roughly **8.4 W per step in five seconds**, **0.35 W in two minutes** and **0.035 W in twenty minutes**. Five seconds tests wiring, not a 100 mW budget. The active USB-C supply also reported 0 µV, so adapter power could not be reconstructed by subtracting the charge rate.

## Pixel, bandwidth and storage model

The logical desktop is 1280 × 800. After scaling **once**, `N=1920×1200=2,304,000` visible pixels per frame, 138.24 Mpx/s, **16.6667 ms** per refresh. One 4-byte full image is 9.216 MB or 8.789 MiB. A single stream of visible pixels at 60 Hz is 0.55296 GB/s. A full read plus a full write is 1.10592 GB/s. The 149.76 MHz EDID pixel clock includes blanking. It is not a fragment count. Scanout can continue while a static compositor submits nothing.

### Dual-Kawase comparison

Here `passes=P` means **P reductions and P expansions**, following [Hyprland's loop convention](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/gl/blur/Kawase.cpp#L208-L291). The table covers just the symmetric blur. A working root reduced by `s=1,2,4` per axis is already available for this comparison. The next column group prices the missing setup and finish. Different resolutions at fixed P have different optical reach.

- `nᵢ = ceil(1920/(s·2ⁱ)) × ceil(1200/(s·2ⁱ))`. The last quarter-root P3 target is 60 × 38. `D = Σ n₁…nₚ` and `U = Σ n₀…nₚ₋₁` count destination pixels for the two directions.
- Each reduction samples the center with weight 4 and four diagonals with weight 1, divided by 8. Each expansion uses four axial samples with weight 1 and four diagonal samples with weight 2, divided by 12. Thus `F=D+U` stores, `T=5D+8U` bilinear texture operations.
- **Stream model** assumes every input image is read once per draw, every output written once, with reuse within a draw. A matched chain totals `2F·b` bytes. **Tap model** charges one texel per filtered operation and one per write, `(T+F)·b`. Four independent texels per bilinear lookup would give `(4T+F)·b`. All three are traffic scenarios, not measured DRAM bytes or strict bounds. Adjacent taps can share cache lines, intermediates can remain cached, and tiling, compression, overfetch and synchronization all matter.

| Working root | P / draws | F Mpx/frame | T M/frame | F Mpx/s | MB/frame, 4 B tap | 4 B stream GB/s | 4 B tap GB/s | 8 B tap GB/s |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 1920×1200 | 2 / 4 | 3.6000 | 26.6400 | 216.000 | 120.960 | 1.7280 | 7.2576 | 14.5152 |
| 1920×1200 | 3 / 6 | 3.7800 | 27.9720 | 226.800 | 127.008 | 1.8144 | 7.6205 | 15.2410 |
| 960×600 | 2 / 4 | 0.9000 | 6.6600 | 54.000 | 30.240 | 0.4320 | 1.8144 | 3.6288 |
| 960×600 | 3 / 6 | 0.9450 | 6.9930 | 56.700 | 31.752 | 0.4536 | 1.9051 | 3.8102 |
| 480×300 | 2 / 4 | 0.2250 | 1.6650 | 13.500 | 7.560 | 0.1080 | 0.4536 | 0.9072 |
| 480×300 | 3 / 6 | 0.23628 | 1.7484 | 14.177 | 7.93872 | 0.1134 | 0.4763 | 0.9526 |

For example, full-root P2 writes 720,000 down and 2,880,000 up. It issues 1.5984 billion bilinear operations/s. The independent-four-texel scenario reaches 26.4384 GB/s for 4 B and 52.8768 GB/s for 8 B, above the nominal x64 ceiling in the latter case. The tap model for 4 B costs 14.175% of that ceiling. If 120.96 MB really crossed DRAM, it would take 2.363 ms at 51.2 GB/s or 6.048 ms at an illustrative 20 GB/s. A GPU timer below 2.363 ms is entirely possible with cache reuse. Do not convert these byte estimates directly into watts.

**Include endpoints before selecting a resolution.** Starting from full resolution, charge each extra reduction `6·b` per output pixel and a full finish two samples, one destination read and one write. At 4 B that adds `6·4·Σprep + 4·4·N` bytes, where `Σprep` is 0, 576,000 or 720,000. The complete P2/P3 tap scenarios are **9.4694 / 9.8323 GB/s** at full, **4.8557 / 4.9464** at half and **3.7022 / 3.7250** at quarter. A full finish alone costs 2.21184 GB/s here. Shrinking blur textures cannot compensate for shading every empty pixel.

If “two passes” literally means **two draws**, one down and one up cost 5.80608, 1.45152 and 0.36288 GB/s at the three 4 B roots. A third full-screen blended finish adds 2.21184 GB/s before setup. LumenGlass instead uses the following three draws.

### Price the actual D1 + D2 + finish design

Let `A` be the **padded, aligned** virtual tile area and `B` the number of full-resolution pixels painted. D1 stores `A/4`, D2 `A/16`, then the finish reads half and quarter at a displaced coordinate. With 4 B storage and working target, one achromatic reconstruction, and source-over blending, each miss costs

`private bytes = 4·5A/16`, `bilinear ops = 25A/16 + 2B`, `tap bytes = 4·(6·5A/16 + 4B)`.

A cached repaint pays only `16B` bytes in this model. A settled cache pays **zero**. Separate red and blue rays can add four bilinear samples, or `16B` bytes if enabled everywhere. Restrict them to the visible dispersive rim when the ray separation warrants it. With 8 B private textures but 4 B input and output, a miss costs `(5×4+8)A/4 + (6×8)A/16 + (2×8+2×4)B`. Only the private allocations double. No full-size backdrop scratch or separate refraction surface is required.

| Example | A / B pixels | Half + quarter bytes, 4 B | Bilinear ops/miss | MB/miss | 60 misses/s GB/s | 60 cached repaints/s GB/s |
|---|---:|---:|---:|---:|---:|---:|
| Bare full-frame arithmetic, no halo | 2,304,000 / 2,304,000 | 2,880,000 | 8,208,000 | 54.144 | 3.249 | 2.212 |
| 42 dp bar with 8 dp margins | 234,240 / 123,370 | 292,800 | 612,740 | 3.731 | 0.224 | 0.118 |
| 360×480 dp menu | 462,496 / 391,324 | 578,120 | 1,505,298 | 9.730 | 0.584 | 0.376 |
| 320×44 physical island from `02` | 37,600 / 14,080 | 47,000 | 86,910 | 0.507 | 0.030 | 0.014 |

*The shipped compositor uses 28 px of filter support (8×8 quarter-resolution Gaussian, `compositor/DESIGN.hpp`), so real tiles are 28 px wider and taller than these 14 px examples; the measured nested peak for bar, menu and settings is 4.23 MB.*

The bar and menu examples include a one-pixel AA fringe, 13 px maximum ray displacement, 14 px filter support and a four-pixel grid. The bar face spans `[12,1908) × [12,75)`. Its AA box is 1898×65 and its virtual tile 1952×120. A menu with origins divisible by four has a 542×722 AA box and 596×776 tile. A real split bar uses the sum over its islands, including overlap in halos. Account separately for the cost of lower-scene reconstruction and host buffer repair. Two bar refills per second model just 7.46 MB/s. A forced 60 Hz loop makes that 224 MB/s and prevents long sleep intervals.

### Format decisions on this Mesa build

| Storage | B/px | Full image MB | Half + quarter MB, no padding | Use |
|---|---:|---:|---:|---|
| RGBA8 UNORM | 4 | 9.216 | 2.880 | SDR default with alpha. Validate banding in dark gradients, especially when storing linear light in 8 bits. Decode and encode exactly once. |
| R11G11B10F | 4 | 9.216 | 2.880 | Opaque linear RGB intermediates. Unsigned, no alpha, 6/6/5 fraction bits. Cannot retain negative values or premultiplied coverage. No byte savings over RGBA8. |
| RGBA16F | 8 | 18.432 | 5.760 | For demonstrated precision, signed range or HDR needs. Double private bytes and less cache reach. It does not force half-precision arithmetic. |

A private GLES 3.2 context returned `GL_FRAMEBUFFER_COMPLETE` (`0x8CD5`) for each 64×64 color attachment with linear min/mag filtering and no GL error. Wayland EGL advertised `EXT_color_buffer_float`, `EXT_color_buffer_half_float`, `OES_texture_half_float_linear`, `EXT_float_blend` and `EXT_disjoint_timer_query`. Vulkan optimal-tiling feature flags were `0x1dd83` for `R8G8B8A8_UNORM`, `B10G11R11_UFLOAT_PACK32` and `R16G16B16A16_SFLOAT`, including sampled, linear-filterable, storage, color and blend bits. [Vulkan format feature semantics](https://docs.vulkan.org/refpages/latest/refpages/source/VkFormatFeatureFlagBits.html) apply to Vulkan images. Recheck real GL attachments on context loss and keep the final premultiplied output separate.

Cap the pool **before** reserving both new levels. For this display even `d=64` and a full card give a 2080×1360 virtual tile, 3.536 MB in 4 B or 7.072 MB in 8 B. A new pair and an old in-flight pair can coexist. Include allocator granularity and metadata in the allowance, evict hidden and unpinned leases first, and verify high water with allocator tracking. `drm-total-gtt` includes unrelated buffers and shared objects. It cannot establish the effect's private memory cost by itself.

## Arithmetic and measured frame cost

The vector roofline counts one fused multiply-add as two operations. For an active frequency `g` in GHz, `16 engines × 16 lanes × 2 × g = 512g GFLOP/s` FP32. Ideally packed FP16 doubles the lane count. This is a vector FMA model, not the SKU's INT8 matrix TOPS. At 1.0 GHz the two ceilings are **512 / 1024 GFLOP/s**, and at 2.5 GHz **1280 / 2560 GFLOP/s**. At a 51.2 GB/s interface the FP32 balance points are 10 and 25 FLOP per DRAM byte respectively. Texture throughput, register moves, branching, dependencies, transcendental operations and partially occupied SIMD groups lower achievable rates. A hypothetical 100 FP32 FLOP finish costs at least 0.450 ms over N or 0.0241 ms over the example bar at 1 GHz if limited only by that FMA roof.

**Verify any speedup from `mediump`.** On this WCL GLES context `glGetShaderPrecisionFormat` returned exponent range [127,127] and 23 fraction bits for low, medium and high fragment floats. The [ESSL precision specification](https://registry.khronos.org/OpenGL/specs/es/3.2/GLSL_ES_Specification_3.20.pdf#page=92) sets minimums. Precision qualifiers and storage formats do not guarantee the generated arithmetic. Vulkan [explicit shaderFloat16](https://docs.vulkan.org/refpages/latest/refpages/source/VkPhysicalDeviceShaderFloat16Int8Features.html) is supported. Keep ray coordinates, derivatives, SDFs, optical paths, contrast comparisons and accumulators high precision. Around 1024–2048, a binary16 coordinate has 1 px spacing. That loses subpixel motion at 1.5×. Try half precision only on bounded colors and weights after image and timing comparisons.

### Local FMA check

A separate headless Vulkan compute probe on the same Mesa ICD timed 268,435,456 useful nominal FLOPs per dispatch, alternating FP32 and explicit FP16, with no output displayed. GPU queries used 64-bit timestamps at 52.08333 ns/tick. Each row used 16 warm-up pairs then 80 timed pairs. These are short burst results under AC and background load.

| Same recurrence | Median FP32 | Median FP16 | FP32 / FP16 useful GFLOP/s |
|---|---:|---:|---:|
| 128 loop iterations | 0.2311 ms | 0.5801 ms | 1161 / 463 |
| 8 loop iterations, 16 copies of the body | 0.2207 ms | 0.1256 ms | 1216 / 2138 |

To replicate, compile with `glslc --target-env=vulkan1.2 -O -fshader-stage=compute` and `GL_EXT_shader_explicit_arithmetic_types_float16`. Dispatch 1024 groups of 64 invocations. Use `T=vec4` or `f16vec4`, `i=gl_GlobalInvocationID.x`. Initialize `a=T(float(i&127u)*.001)+T(.1,.2,.3,.4)`, `b=a+T(.5)`, `c=a+T(.25)`, `d=a+T(.1)`. The body updates each accumulator with `x=fma(x,mul,add)` using splatted push constants 0.99853515625 and 0.0009765625 converted to T. Store `vec4((a+b)+(c+d))` once per invocation to a storage buffer. Timestamp around the dispatch with [Vulkan query commands](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdWriteTimestamp.html). The operation count is `65536 × 128 × 4 vectors × 4 components × 2`. Both variants wrote distinct finite outputs. The compact loop disassembly showed SIMD32, 64 versus 142 instructions, no spills and many extra half-word moves in the FP16 case. Sampled clocks were 2300–2450 MHz in the first run and reached 2500 MHz in the second. Code generation changed the result substantially. These are not expected gains for a sampled fragment shader.

### Local GLES frame-time probe

On 2026-12-29 at 23:50:22–30 KST, AC online, one-minute load average 8.7–8.9 on six CPUs. Each row is 256 offscreen GPU elapsed-time queries after six warm-ups, with highp shaders, an opaque synthetic scene, linear filtering, a constant UV shift and a two-sample blended finish. The P2/P3 cases include setup from full resolution and full-resolution finish. The direct cases use D1 + D2 + finish with the same ±1-texel reductions as the proposed engine.

| Path | Root or tile | Private format | p50 ms | p95 ms | p99 ms |
|---|---|---|---:|---:|---:|
| Symmetric P2 | Full | RGBA8 | 1.373 | 2.527 | 3.224 |
| Symmetric P3 | Full | RGBA8 | 1.409 | 2.173 | 2.802 |
| Symmetric P2 | Half | RGBA8 | 0.710 | 1.157 | 1.635 |
| Symmetric P3 | Half | RGBA8 | 0.728 | 1.362 | 2.108 |
| Symmetric P2 | Quarter | RGBA8 | 0.532 | 0.657 | 1.133 |
| Symmetric P3 | Quarter | RGBA8 | 0.552 | 0.776 | 1.122 |
| Direct three draws | 1920×1200 | RGBA8 | 0.458 | 0.663 | 0.795 |
| Direct three draws | 1920×1200 | R11G11B10F | 0.485 | 0.536 | 1.064 |
| Direct three draws | 1920×1200 | RGBA16F | 0.573 | 0.744 | 0.988 |
| Direct three draws | 1952×120 | RGBA8 | 0.074 | 0.084 | 0.086 |
| Direct three draws | 1952×120 | R11G11B10F | 0.072 | 0.082 | 0.088 |
| Direct three draws | 1952×120 | RGBA16F | 0.077 | 0.088 | 0.091 |
| Direct three draws | 596×776 | RGBA8 | 0.131 | 0.153 | 0.155 |

The strip and menu probes deliberately finish over the **whole padded tile**. The real design scissors the finish to the painted area, but also adds contour math, lighting, color management, optional split rays, the compositor and visible client work. The probe excludes presentation, scanout and panel power. Test order, cache warmth, competing processes, burst clocks and the synthetic pattern affect the tails. Treat the table as a feasibility check, not a ranking from a controlled experiment. A p95 of 0.084 ms at 60 frames/s corresponds to about 5 ms of GPU elapsed time per second **if every frame took that time**. It does not specify GPU joules or promise 60 Hz delivery.

## Damage, caching and wakeups

Hyprland 0.57.2 computes `R = 2·max(size,1)·(2^clamp(P,1,8)−1)` plus material reach. For positive acrylic refraction it adds `ceil(clamp(refraction,0,48)+1)`. See the pinned [Kawase](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/gl/blur/Kawase.cpp#L45-L110) and [acrylic](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/gl/blur/Acrylic.cpp#L15-L28) code. This is the provider’s conservative expansion at multiplier 1. Other host passes can expand working damage further.

For **size 8** and optional **24 px** refraction, the following example uses a 2×16 logical caret (3×24 physical) or a 900×480 physical scroll rectangle, horizontally centered. Both overlap a 63 px high bar. For illustration place the caret at y=32 and scroll damage at y=48 with the bar starting at y=12. The expanded rectangle covers the bar's full height. The last two columns use bare Kawase. These are geometric intersections, not instrumented draw counts.

| P | Radius px | With acrylic px | Expanded caret area before clipping | Caret ∩ bar px | Scroll ∩ bar px |
|---|---:|---:|---:|---:|---:|
| 2 | 48 | 73 | 99×120 = 11,880 | 6,237 | 62,748 |
| 3 | 112 | 137 | 227×248 = 56,296 | 14,301 | 70,812 |
| 4 | 240 | 265 | 483×504 = 243,432 | 30,429 | 86,940 |

A third level adds 5% to full-root blur operations but multiplies the uncut caret damage area by 4.74. Adding the acrylic reach makes the three caret rectangles 25,330, 82,546 and 295,282 px. For a menu or near a screen edge evaluate `intersect(expand(damage,R),visibleGlass)` per rectangle. Source reads need their own halo. Preserve disjoint rectangles across gaps.

**LumenGlass has its own support bound.** The two reductions plus reconstruction each allow one input-texel offset and another texel for linear filtering. Sum `2×(1+2+4)=14` physical px and add the upward-rounded largest per-axis RGB displacement `d≤64`. Expand the outward-rounded AA box by `14+d` and align out to four. Clip that virtual tile to the monitor for real reads and clamp every offset to valid texel centers. For `d=13` the example bar source ends at y=104 exclusive. A blink wholly below it needs no refill. A 320×44 island from the planner example costs only 47 kB of cached RGBA8.

1. Convert logical box edges through the committed surface-to-monitor mapping once, floor minima and ceil maxima. Keep the optical coordinates fractional. Invalidate both previous and new extents on movement. Rebuild on scale, transform, plane order, color, context, kernel or lease changes.
2. A hardware pointer plane above the glass cannot change its backdrop. A caret rendered by the terminal can. Feed only lower-scene changes and unknown damage into the refill test. If they touch a source rectangle, the v1 planner conservatively rebuilds **that whole island** once this frame. A clock, pointer highlight, own text repaint or buffer-age repair normally needs only a clipped cached finish. Never drop the last real caret or scroll update to meet a quota.
3. Use compositor demand as the only clock. Merge repeated updates before submission, stop finite transitions at rest, skip covered and unmapped islands, invalidate stale content on reveal and preserve direct scanout when eligible. No 30/60 Hz polling, animated noise, unconditional repaint, CPU screenshot, GPU-to-CPU luminance read or periodic cache expiry. Cache geometry and program variants as well as textures.
4. On pressure, reuse valid levels, trim unpinned leases, restrict RGB dispersion to the bevel, simplify optional lighting and reduce the dynamic region. Never layer a second native blur or allocate full-screen copies as a routine fallback. Keep the core refracted material active on either power source. Privacy, invalid coverage and accessibility fallbacks remain governed by the compositor contract.

## Samsung OLED interaction

This SDC425A is self-emissive. Finishing a frame once can leave a higher-power image on the panel for hours. Separate the fixed electronics from a fitted emission term. At a fixed brightness setting `b` a useful model is

`Ppanel = Pblack(b) + mean_pixels[fr(R,b) + fg(G,b) + fb(B,b)] + residual(APL,temperature)`.

Measure channel curves on this unit for colored images. OLED power depends on subpixel composition and nonlinear drive, as shown by [Dong et al.](https://www.yecl.org/publications/dong09dac.pdf) and [APL-dependent OLED measurements](https://library.imaging.org/admin/apis/public/api/ist/website/downloadArticle/cic/32/1/5). Those measurements cannot supply a Samsung laptop watt coefficient.

For near-neutral SDR fixtures, use [linear sRGB luminance](https://www.w3.org/TR/WCAG22/#dfn-relative-luminance) `Y` as a first-order proxy for average picture level (APL). Define `K(b)` as the **measured** difference in settled full-white and full-black watts at the same control setting. Then `ΔP ≈ K × coverage × (Ynew−Yold)`. The actual panel rail and K are unavailable in this read-only session. Below, **4 W is a sensitivity example**, not a claim about this display. Multiply the normalized column by any calibrated K. Brightness 300/300 does not mean K is 300 or that electrical power scales linearly with the slider.

The [material fixtures](./04-interaction-and-materialyou.md) give a light and dark finish over the same input. On white the neutral centers `#f5f4f5` and `#525253` have Y≈0.9071 and 0.0845. On a nominal 300-nit SDR white these correspond to roughly 272 and 25 cd/m² under the sRGB approximation. Substituting the panel's 2.2 gamma gives 0.9099 and 0.0826. On a dark `#09090b` terminal the fixture outputs `#acacac` and `#0b0a0d` have Y≈0.4125 and 0.0032.

| Region, uniform center proxy | Fraction of screen | Light minus dark, normalized to K | Light minus dark if K = 4 W |
|---|---:|---:|---:|
| 63 px full-width bar on white | 5.25% | 0.04318 K | 173 mW |
| Same bar on dark terminal | 5.25% | 0.02149 K | 86 mW |
| 540×720 menu on white | 16.875% | 0.13880 K | 555 mW |
| Same menu on dark terminal | 16.875% | 0.06908 K | 276 mW |

This uses the **visible face**, never the padded tile. A full-width strip is an upper area example. Scale by actual coverage and visible time, excluding gaps, text and occluded regions. The comparison with the **unmodified backdrop** can even change sign. On white, the light bar decreases the neutral estimate by 0.00488 K and the dark bar by 0.04806 K. Over the terminal, the light bar adds 0.02151 K and the dark bar adds only 0.000021 K. A clear neutral pass that merely redistributes light need not increase mean luminance. Large pale films and broad highlights often do.

For scale, the white-backed strip's light–dark difference exceeds the entire 100 mW static allowance if K exceeds **2.32 W**. A hypothetical 4 W of extra GPU power only during 0.084 ms per refresh at 60 Hz would average about **20 mW** before wake costs, memory, CPU or clock tails. With zero idle draws the GPU work term vanishes while the emission difference persists. Neither example measures a rail. Favor the existing dark shoulder, preserve black, keep bright rims narrow and static, and maintain text contrast. Do not change the user's brightness or theme on battery events.

**Calibration protocol for a controlled test session.** Keep brightness, SDR transform, mode and background services fixed. Display matched static black, neutral gray, white and primary fields in a separate test client, vary bright area at 5.25%, 16.875% and full field, and compare stabilized discharging energy slopes in balanced order. Keep repaint counts equal and exclude initial draws. Derive K from white minus black and fit each color separately if the gray-area residual is material. Repeat at the user's normal brightness. A battery-only difference includes display-pipeline and platform effects. A calibrated panel-rail meter is needed for absolute OLED watts. No calibration images were shown on the live desktop.

## Reproduce the passive measurements

Run from the project root. The harness requires a POSIX shell and Python 3 standard library. It creates no log, installs no package, opens no GPU context and changes no compositor, frequency, power or brightness setting. Sampling still uses CPU time and driver reads can wake the GT. Keep cadence identical between variants.

```sh
./bench/measure_power.sh 5
./bench/measure_power.sh 120 -i 5 --json
./bench/measure_power.sh 1200 -i 5 --card card1
./bench/measure_power.sh 5 --pid "$(pgrep -xo Hyprland)" --pid "$(pgrep -xo quickshell)"
```

Use the last form only after verifying the oldest processes really are the intended session. The script normally selects the compositor named in the current Hyprland runtime lock. It excludes Quickshell children directly launched by other Hyprland processes. Without a valid lock it scans matching processes. Shell instances launched by other parents can still appear together. Check the reported PIDs and pass `--pid` once per target for isolation. Never reuse the historical PIDs blindly.

- Read `BAT*/power_now` in µW, `voltage_now` in µV and `energy_now` in µWh. When power is absent use `abs(current_now) × voltage_now / 10¹²` for a W estimate if both exist. No batteries are summed. A 150 W sanity screen is specific to this laptop. Reject charging, mixed status, connected mains, suspension, resets, flat or rising energy and any brightness change for release measurements. The energy figure is authoritative here. Raw values and flags remain in `--json`. The historical comparison came from `org.freedesktop.UPower.Device.GetHistory("rate",3600,3600)`, filtering discharge state 2 and the indicated KST windows.
- CPU busy uses the first eight aggregate `/proc/stat` fields with idle and iowait excluded from busy. CPU frequency samples use per-CPU `scaling_cur_freq` in kHz. GT clocks are resolved and requested MHz. `100 × Δidle_residency_ms/(1000 × elapsed_s)` measures GT0 C6 residency. Time outside C6 includes idle-but-awake time. It cannot be reported as GPU utilization.
- Read `/proc/<pid>/fdinfo/*` for DRM FDs at both endpoints, match `xe` and PCI address, and deduplicate by `(drm-pdev,drm-client-id)`. Hyprland had 12 FDs but **four** clients and Quickshell four FDs but **one** client. For each target, `RCS% = 100 × Σclient [Δdrm-cycles-rcs / (Δdrm-total-cycles-rcs × capacity)]`. Missing capacity means 1. Sum client fractions, never the common denominators. Do not divide by GT MHz. Missing, restarted, shared-between-targets or invalid sets yield an unavailable aggregate, not zero. Endpoint-only sampling cannot see a short-lived client that starts and ends between reads. [DRM accounting rules](https://docs.kernel.org/gpu/drm-usage-stats.html) and the [Xe implementation](https://docs.kernel.org/gpu/xe/xe-drm-usage-stats.html) define the fields.
- RCS measures render work charged to each process, including unrelated effects. It excludes other clients and copy, compute and media queues. It does not provide frames, ALU occupancy, LPDDR counters or joules. GPU and DRAM package energy counters were not readable as this user. No elevated permissions are needed for the harness.

### Acceptance run

1. Use an unplugged, stable-charge-range session with the same desktop, brightness, image, refresh, thermal state and background tasks. Warm shaders and caches first, wait for load and fan activity to settle, then exclude startup. A candidate idle window should have <10% aggregate CPU busy, no build jobs, user input, video, moving wallpaper, DPMS change or notifications. Log the actual scene and check each PID. Reject unrelated workloads instead of subtracting a guessed CPU cost.
2. Run matched A/B/B/A blocks. A is the test control, B the always-on engine. For a rendering-only test use a cached still of the same visual output as control. Separately compare the actual control appearance against the actual material for end-user battery impact. Keep the release engine available on battery throughout. No changes to a live configuration are needed.
3. For idle and caret power use 1200 s windows at 5 s cadence, at least three independent blocks. Repeat for fixed 5-key/s typing and a deterministic looping scroll/drag trace. Compare block means `(B₁+B₂−A₁−A₂)/2` and report their spread. Require the upper 95% confidence limit of the paired mean to stay below the budget, using independent blocks and a small-sample t interval. Treat an unresolved 0.10 W difference as inconclusive. Add blocks if needed. Five-second samples are never acceptance evidence.
4. Check four damage traces separately. A stationary caret outside support causes no incremental RCS work. An overlapping caret refills only the relevant island. Terminal scroll through a menu reuses all disconnected islands. Repaint of foreground text alone causes no D1/D2. Include a bright and a dark fixture, a cold first reveal, a hot drag, movement at monitor edges and direct-scanout transitions. Track private bytes and separate skip, hit, refill and dropped-frame counts.

### Frame-time input

Live passive counters have no frame timestamps. For real acceptance bracket all glass commands on the render thread with [EXT_disjoint_timer_query](https://registry.khronos.org/OpenGL/extensions/EXT/EXT_disjoint_timer_query.txt) in a test build. Use a ring and consume available results several frames later. Invalidate disjoint runs, keep all queries out of production idle, never block the compositor for a result. Record `present_ns` from actual [presentation feedback](https://wayland.app/protocols/presentation-time) for the active output, and separately measure `render_ns` from render start to completion on a consistent clock. Join by frame ID. Keep a separate counter for discarded presentations. A callback request is not proof of presentation.

Feed consecutive **active** frames for one output, in timestamp order, as integer nanoseconds. Any nonempty subset of these columns is accepted. Timed cache skips can explicitly report zero GPU work. A missing result must not be filled with zero. Provide a separate valid trace instead. The analyzer reports nearest-rank p50/p95/p99, max, gaps over 25 ms (1.5 refresh periods at 60 Hz) and render times over 1/60 s. Long intentional pauses are legitimate in an idle scene. Exclude those from active-cadence tests. Use at least 3,600 active frames per trace for acceptance.

```sh
# Synthetic parser check, one long interval and one render over budget.
./bench/measure_power.sh --frames - <<'CSV'
present_ns,glass_gpu_ns,render_ns
1000000000,400000,8000000
1016666667,500000,8500000
1050000000,950000,18000000
CSV
# For a captured trace use ./bench/measure_power.sh --frames trace.csv --json
```

## Reproduce the offscreen test

<details>
<summary>Optional Bash and Python probe for the measured GPU table</summary>

This separate test creates a private surfaceless GLES context, uses synthetic textures, runs a short GPU workload and streams elapsed times into the passive CSV analyzer. Run it **outside** a power baseline. Mesa's disk shader cache is disabled for this process. It does not attach to a Wayland surface or inspect desktop pixels. No project build or installed Python GPU package is required.

The five arguments are `log2(s) P format width height`. For P2 or P3 choose root 0, 1 or 2 and dimensions 1920 1200. The special pair `2 0` performs two reductions and a direct half/quarter finish. Use dimensions 1920 1200, 1952 120 or 596 776. Format indices 0, 1, 2 select RGBA8, R11G11B10F and RGBA16F. The comparators use ±1 input-texel reduction offsets, one-texel axial and half-texel diagonal expansion offsets. A synchronous drain after warm-up and result reads after each eight-query batch are confined to this standalone probe.

```bash
(set -o pipefail; MESA_SHADER_CACHE_DISABLE=true python3 -IBS - 1 2 0 1920 1200 <<'PY' | ./bench/measure_power.sh --frames -
from ctypes import *
import sys
E, G = CDLL("libEGL.so.1"), CDLL("libGLESv2.so.2")
P, I, U = c_void_p, c_int, c_uint
def egl(name, result, *args):
    f = getattr(E, "egl"+name)
    f.restype, f.argtypes = result, args
    return f
d = egl("GetPlatformDisplay", P, U,P,P)(0x31DD,None,None)
assert d and egl("Initialize", U, P,P,P)(d,None,None)
assert egl("BindAPI", U, U)(0x30A0)
c = egl("CreateContext", P, P,P,P,P)(d,None,None,(I*3)(0x3098,3,0x3038))
assert c and egl("MakeCurrent", U, P,P,P,P)(d,None,None,c)
G.glGetString.restype = c_char_p
assert b"WCL" in G.glGetString(0x1F01)
assert b"GL_EXT_disjoint_timer_query" in G.glGetString(0x1F03).split()
getproc = egl("GetProcAddress", P, c_char_p)
result64 = CFUNCTYPE(None,U,U,P)(getproc(b"glGetQueryObjectui64vEXT"))
target, fb, color = 0x0DE1, 0x8D40, 0x8CE0
def image(w, h, fmt):
    t, f = U(), U()
    G.glGenTextures(1,byref(t))
    G.glBindTexture(target,t)
    for key in (0x2800,0x2801): G.glTexParameteri(target,key,0x2601)
    for key in (0x2802,0x2803): G.glTexParameteri(target,key,0x812F)
    G.glTexStorage2D(target,1,fmt,w,h)
    G.glGenFramebuffers(1,byref(f))
    G.glBindFramebuffer(fb,f)
    G.glFramebufferTexture2D(fb,color,target,t,0)
    assert G.glCheckFramebufferStatus(fb) == 0x8CD5
    return t,f,w,h
def program(expr):
    p = G.glCreateProgram()
    vs = """out vec2 v;
void main(){v=vec2((gl_VertexID<<1)&2,gl_VertexID&2);gl_Position=vec4(v*2.-1.,0,1);}"""
    fs = """precision highp float;
in vec2 v; uniform highp sampler2D src, base; out vec4 o;
#define S(x,y) texture(src,v+vec2(x,y)*t)
void main(){vec2 t=0.5/vec2(textureSize(src,0));o="""+expr+";}"
    for typ, code in [(0x8B31,vs),(0x8B30,fs)]:
        s = G.glCreateShader(typ)
        source = c_char_p(("#version 300 es\n"+code).encode())
        G.glShaderSource(s,1,byref(source),None)
        G.glCompileShader(s)
        G.glAttachShader(p,s)
    G.glLinkProgram(p)
    ok = I()
    G.glGetProgramiv(p,0x8B82,byref(ok))
    assert ok.value
    G.glUseProgram(p)
    G.glUniform1i(G.glGetUniformLocation(p,b"base"),1)
    return p
diag = "(S(1,1)+S(-1,1)+S(1,-1)+S(-1,-1))"
down = program("(4.*S(0,0)+S(2,2)+S(-2,2)+S(2,-2)+S(-2,-2))/8.")
up = program("(S(2,0)+S(-2,0)+S(0,2)+S(0,-2)+2.*"+diag+")/12.")
finish = program(".96*mix(texture(base,v+vec2(.001,0)),texture(src,v+vec2(.001,0)),.46)")
seed = program("vec4(fract(v*vec2(31,23)),fract(dot(v,vec2(51,83))),1)")
def draw(p, src, dst):
    G.glUseProgram(p)
    G.glBindTexture(target,src[0])
    G.glBindFramebuffer(fb,dst[1])
    G.glViewport(0,0,dst[2],dst[3])
    G.glDrawArrays(4,0,3)
k, levels, fmt, w, h = map(int,sys.argv[1:])
assert ((k in (0,1,2) and levels in (2,3)) or (k,levels) == (2,0)) and 0 <= fmt <= 2
assert 1 <= w <= 2080 and 1 <= h <= 1360
src, dst = image(w,h,0x8058), image(w,h,0x8058)
chain = [None if k and s == 1 else image((w+s-1)//s,(h+s-1)//s,(0x8058,0x8C3A,0x881A)[fmt])
         for s in (2**i for i in range(k+levels+1))]
draw(seed,dst,src)
draw(seed,src,dst)
G.glBlendFunc(1,0x0303)
G.glActiveTexture(0x84C1)
G.glBindTexture(target,src[0] if levels else chain[1][0])
G.glActiveTexture(0x84C0)
def frame():
    prev = src
    for out in chain[1:]:
        draw(down,prev,out)
        prev = out
    for out in reversed(chain[k:-1]):
        draw(up,prev,out)
        prev = out
    G.glEnable(0x0BE2)
    draw(finish,prev,dst)
    G.glDisable(0x0BE2)
for _ in range(6): frame()
G.glFinish()
disjoint = I()
G.glGetIntegerv(0x8FBB,byref(disjoint))
queries = (U*8)()
G.glGenQueries(8,queries)
times = []
for batch in range(32):
    for q in queries:
        G.glBeginQuery(0x88BF,q)
        frame()
        G.glEndQuery(0x88BF)
    for q in queries:
        ns = c_uint64()
        result64(q,0x8866,byref(ns))
        assert ns.value > 0
        times.append(ns.value)
G.glGetIntegerv(0x8FBB,byref(disjoint))
assert not disjoint.value and G.glGetError() == 0
print("glass_gpu_ns",*times,sep="\n")
PY
)
```

</details>
