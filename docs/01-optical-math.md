# 01 · Glass optics for Hyprland and Qt Quick

**Target** · 1920 × 1200 OLED at 1.5×, Intel Wildcat Lake with two Xe3 cores, Hyprland 0.57.2, Qt 6 RHI. The implementation is [optics_reference.glsl](../shaders/optics_reference.glsl). The [compositor design](02-compositor-engine.md) owns capture and damage. [Interaction and Material You](04-interaction-and-materialyou.md) owns the palette, ink roles and optional extended finish.

## Shipping choice

Draw a tight padded rectangle around each visible control. Use a single signed contour for coverage, the bevel slope and lighting. Trace an orthographic ray through a bounded convex dome into the **opaque lower scene**. Draw actual glyphs after glass. Keep one renderer responsible for each backdrop. A QML overlay cannot read other Wayland clients.

| Compile setting | Input and intended use | Backdrop sample instructions per fragment |
|---|---|---|
| `LG_PASS=0` | Compositor finish on a separate linear capture, before native content | 1 normally, 3 only for a resolved spectral split |
| Add `LG_PYRAMID=1` to pass 0 | Separate half and quarter textures as in the compositor design | 1 in the flat center, up to 2 for a green ray or 6 with RGB |
| `LG_PASS=1` | Internal Qt source such as a track or a background in the same scene | 1 or 3 |
| `LG_PASS=2` | Procedural relief over a compositor-provided base | 0, no sampler declared |
| `LG_PASS=3 LG_COUNT=2…4` | Moving capsules and droplets on a shared local background | 1 achromatic, no conditional branch |
| Add `LG_MORPH_OVERLAY=1` to pass 3 | Moving relief without a source | 0, no conditional branch |

A tap here means one shader texture sampling instruction. Bilinear, trilinear and anisotropic footprints can fetch multiple physical texels. Neighboring lanes can still execute a divergent branch with some lanes masked off. No claim of a globally minimal machine program or universal freedom from aliasing follows from an instruction count. Section [Validation](#validation) quantifies image error, temporal variation, branch counts and hardware code size.

The reference is a clear optical preset. The optional Material You finish has its own saturation cap and blur floor for denser surfaces. A starting preset for an SDR test card uses `radiusPx=24`, `bevelPx=12`, `optical=(.8,.26,1.24,1)`, `overlay=(.013,.017,.010,.28)` and a one-device-pixel exterior line. For a real material, choose center optical depths from its theme. Set `LG_CHROMA=0` for color-critical or dense text controls. For small text moving under a full-resolution lens, prefer `LG_GRAD=1` **when** the host supplies a 4× anisotropic sampler and valid mips. The default explicit LOD path needs only a trilinear sampler. Use `LG_CONTOUR=1` for ordinary panels where applicable, `2` for full radius, and `0` during size transitions that cross those regimes. Keep expensive optical work inside the damaged region.

## What the sources actually do

The links below pin the audited source snapshots. The Android and Flutter implementations describe their own reconstructions. Apple [describes adaptation, layering and the dimming needed by clear materials](https://developer.apple.com/videos/play/wwdc2025/219/), without publishing a portable pixel kernel. Source facts, inferred design goals and the equations chosen here have different levels of evidence.

### Installed baseline, inspected read-only

* [Hyprland's rounded profile](/usr/include/hyprland/src/render/shaders/acrylicfinish.frag.inc:38) evaluates a power norm, then holds the corner radius fixed while insetting both half extents. The radius saturates at the smaller inset half extent. Inside the bulb it brackets the depth and performs eight bisections, recomputing the normal on that final contour. Its [optical branch](/usr/include/hyprland/src/render/shaders/acrylicfinish.frag.inc:132) constructs a quintic entry over 0–.08 of the band, an exit from .16–1 and delayed clarity over .25–.6. The local-to-texture Jacobian multiplies the **outward** normal and the result is added. Red moves farthest, blue least. A base blurred sample, optional displaced blur, sharp green and optional sharp red and blue give up to five explicit lookups in this stage. At high clarity even a flat center starts with both blurred and sharp reads. The [finish](/usr/include/hyprland/src/render/shaders/acrylicfinish.frag.inc:192) already has exponential tint transmission, a fifth-power Fresnel term with $F_0=.0204$, a power-40 highlight, luminance scaling and a counter-rim. Brightness, noise and possible color management follow in [blurFinish](/usr/include/hyprland/src/render/shaders/blurFinish.glsl.inc:15). Later operations matter to an ink bound.
* [QuickShell refraction](/home/naen/.config/quickshell/shaders/liquid_glass_refract.frag:39) divides an implicit superellipse by its gradient magnitude near the edge. It evaluates a larger second corner radius for the lens. [Sampling](/home/naen/.config/quickshell/shaders/liquid_glass_refract.frag:76) correctly subtracts the outward direction. Its circular sag is $A(1-\sqrt{1-t^2})$. It branches on **main bend in logical pixels**. Below .5 it drops even the green displacement. Above .5 it takes three samples even at zero chroma. At 1.5× this can introduce a .75-device-pixel jump. The split fraction is $.16\,\mathrm{chroma}$. Implicit derivatives in divergent texture calls are unsuitable for controlling a rapidly changing footprint. A saturation of 1.22 and a light lift or $C/(1+.9Y)$ precede additional films and highlights. None of these steps bounds final contrast.
* [QuickShell overlay at the final read](/home/naen/.config/quickshell/shaders/liquid_glass_overlay.frag:50) is a zero-tap film. It computes coverage and optional shadow from the superellipse, mixes straight body and tint at $.35\alpha_{\rm tint}$, then restores body alpha. The cursor uses $\exp(-\|p-p_l\|^2/9000)$ with a .05 multiplier. Its device-snapped hairline adds .05 before flooring and its static dither is half an 8-bit code in either direction. The bevel and chroma controls do no optical work in this version. The compositor must provide the displacement. A strong opaque film here can still obscure it.
* The earlier read of that same file used a second, larger lens radius, a colored power falloff and three Gaussian highlight lines at offset depths. That version could suggest a beveled surface even with a flat backdrop. It could also leave a crescent where the two radii disagreed. Neither overlay samples actual backdrop texels.

The installed Hyprland package was `0.57.2-6.1`. SHA-256 prefixes were `b95a9905f67b2e7d` for acrylic and `f82693ec59305c9b` for QuickShell refraction. The overlay changed independently during this read-only study, from `01c50d4050a0eb0f` to `41ce88266ebd59ab`. These hashes identify the observations even if the paths change again.

### Upstream implementations

| Project and exact source | Optical choices | Decision for this engine |
|---|---|---|
| Kyant0/AndroidLiquidGlass · [AGSL](https://github.com/Kyant0/AndroidLiquidGlass/blob/28df770f7a7b4e5aec58b3a27e4e242c72739625/backdrop/src/commonMain/kotlin/com/kyant/backdrop/internal/Shaders.kt#L33-L158), [uniform upload](https://github.com/Kyant0/AndroidLiquidGlass/blob/28df770f7a7b4e5aec58b3a27e4e242c72739625/backdrop/src/commonMain/kotlin/com/kyant/backdrop/effects/Lens.kt#L44-L54), [cached SDF example](https://github.com/Kyant0/AndroidLiquidGlass/blob/28df770f7a7b4e5aec58b3a27e4e242c72739625/app/src/commonMain/kotlin/com/kyant/backdrop/catalog/utils/SdfShader.kt#L49-L74) | Circular rounded rectangles, radius per quadrant. The normal uses up to $1.5r$ and optionally a radial term. The shader adds signed circular sag. Kotlin supplies the **negative** amount for an inward ray. The spectral branch takes seven weighted samples spaced by thirds, with a signed $xy/(H_xH_y)$ factor. The SDF demo decodes distance from R and normal from GB. | Keep the one-read core. Track the host sign and Y convention. Eliminate the sign-changing quadrant tint and avoid a geometry texture for a few analytic controls. |
| hyprnux/hyprglass · [bevel and directions](https://github.com/hyprnux/hyprglass/blob/b4a302e3714c73e8d0ac78df61775708cfe47a17/src/Shaders.hpp#L219-L342), [lens and color](https://github.com/hyprnux/hyprglass/blob/b4a302e3714c73e8d0ac78df61775708cfe47a17/src/Shaders.hpp#L440-L646) | For power 2 the circular inset radius grows as $r+x$. Its corner solve is $7x^2+[4(a_x+a_y)-2r]x+\|a\|^2-r^2=0$, then a stadium limit. For other powers it uses the original contour. The soft path has exponential falloff, a center direction optionally mixed with a seventh-power field and channel scales $1\pm.35c$. The lens path uses an ellipse, finite-difference gradient, `refract` at $1.5\pm.25c$, a `tanh` reach limit and optional reflected backdrop. Local adaptation uses a smooth .25–.55 luma window and an optional map. | The circular quadratic solves a different radius law from installed Hyprland's. Keep the signed inward direction and reach control. Use an analytic derivative and one source. |
| NEORUAA/Glasmio · [material observations](https://github.com/NEORUAA/Glasmio/blob/6334a14ff3e75da2ff81bafece100e7250a3a1bb/docs/native-materials.md#L5-L31), [transfer](https://github.com/NEORUAA/Glasmio/blob/6334a14ff3e75da2ff81bafece100e7250a3a1bb/glasmio-glass/src/main/java/io/github/neoruaa/glasmio/glass/render/optics/NativeGlassRefraction.kt#L7-L53), [lens wiring](https://github.com/NEORUAA/Glasmio/blob/6334a14ff3e75da2ff81bafece100e7250a3a1bb/glasmio-glass/src/main/java/io/github/neoruaa/glasmio/glass/render/effects/Lens.kt#L53-L72), [union](https://github.com/NEORUAA/Glasmio/blob/6334a14ff3e75da2ff81bafece100e7250a3a1bb/glasmio-glass/src/main/java/io/github/neoruaa/glasmio/glass/NavigationNativeUnion.kt#L84-L121) | Android translation of reported QuartzCore observations. Signed displacement is $A[1-\sqrt{u(2-u)}]$ with $u=\operatorname{sat}(-d/B)$. Inner and outer rays have separate amounts and mixing. The optional spectral routine has seven bands. Its reported face gain $g=\operatorname{sat}(1-Y(1-M))$ boosts chroma by $1+.3(1-g)$ before the matrix. Regular light/dark saturation is 1.2/1.3. Clear is **1.06**, with an active inner ray. Union smoothness varies as $(1-n_a\cdot n_b)/2$ and the mixed vector keeps its length. | Use a luma shoulder in display-linear SDR and a final ink constraint. Our 1.24 saturation is a Linux design choice. Preserve cancellation at the saddle. |
| sdegenaar/liquid_glass_widgets · [union](https://github.com/sdegenaar/liquid_glass_widgets/blob/62ec3ec53054edf320d06aa05ec880a0b5d139a2/shaders/sdf.glsl#L470-L535), [geometry](https://github.com/sdegenaar/liquid_glass_widgets/blob/62ec3ec53054edf320d06aa05ec880a0b5d139a2/shaders/liquid_glass_geometry_blended.frag#L96-L233), [render](https://github.com/sdegenaar/liquid_glass_widgets/blob/62ec3ec53054edf320d06aa05ec880a0b5d139a2/shaders/liquid_glass_render.frag#L679-L735), [face](https://github.com/sdegenaar/liquid_glass_widgets/blob/62ec3ec53054edf320d06aa05ec880a0b5d139a2/shaders/liquid_glass_render.frag#L1348-L1379), [lightweight](https://github.com/sdegenaar/liquid_glass_widgets/blob/62ec3ec53054edf320d06aa05ec880a0b5d139a2/shaders/lightweight_glass.frag#L567-L604) | The blended path selects two nearby fields, gates the normal-weighted quadratic union, differences the scene in X and Y and encodes normal, progression and coverage. It floors the multi-shape gradient divisor at .85. The render path supports circular sag, a paraxial model and full `refract`, with a reach guard. One dark recipe maps $Y$ with $Y\,\mathrm{mix}(1,M,Y)$. The lightweight path reuses a center sample and uses an offset proportional to .006 in normalized UV. | Evaluate capsule gradients once. Bind the dispersion limit to pixels so aspect ratio and resolution cannot change the fringe. |
| noctalia-dev/umbriel · [example shader](https://github.com/noctalia-dev/umbriel/blob/50e779166a98cc75faf859933a783f89f7930ebb/examples/effects/backdrop/liquid-glass/shader.glsl#L42-L85), [Snell response](https://github.com/noctalia-dev/umbriel/blob/50e779166a98cc75faf859933a783f89f7930ebb/examples/effects/backdrop/liquid-glass/shader.glsl#L151-L224), [preset](https://github.com/noctalia-dev/umbriel/blob/50e779166a98cc75faf859933a783f89f7930ebb/examples/effects/backdrop/liquid-glass/effect.toml#L1-L17) | The backdrop example credits trivisa-itihasa. It moves arc centers quadratically, takes three Newton steps in corners, turns normals with quintic angular interpolation and handles flare and overlapping opposite bevels. For a fourth-root dome it forms sine/cosine from $(s^3,(1-s^4)^{3/4})$, refracts at 1.5 and normalizes tangent by $\sqrt{1.5^2-1}$. It subtracts the outward shift. The example starts with a 24 px bezel and bend, .1 dispersion and zero blur radius. | Keep the explicit optics and restrained base. Avoid the angular trig, opposite-wall overlap and iterative solve for known pills and panels. |
| Kube · [explanation](https://kube.io/blog/liquid-glass-css-svg/), [surface functions](https://github.com/kube/kube.io/blob/bd091c537fd502f2d1d4d60817e6f05626508e6b/app/data/articles/2025_10_04_liquid_glass_css_svg/lib/surfaceEquations.ts#L6-L14), [displacement map](https://github.com/kube/kube.io/blob/bd091c537fd502f2d1d4d60817e6f05626508e6b/app/data/articles/2025_10_04_liquid_glass_css_svg/lib/displacementMap.ts#L3-L51), [specular](https://github.com/kube/kube.io/blob/bd091c537fd502f2d1d4d60817e6f05626508e6b/app/data/articles/2025_10_04_liquid_glass_css_svg/lib/specular.ts#L63-L87) | The circular and squircle heights are $\sqrt{1-(1-x)^2}$ and $(1-(1-x)^4)^{1/4}$. Its 128-sample default uses $i/N$, a $.0001$ finite difference, a vertical ray and travel through base thickness plus bevel height. It projects offsets into an RG map. The specular map uses an absolute directional dot. | Compare the profiles, then choose a finite edge slope. Retain independent primary and opposing lobes. |

**Private layer evidence.** [Lrdcq's iOS 26 inspection](https://lrdcq.com/me/read.php/165.htm) reports `CASDFElementLayer` children, `CASDFLayer` with an effect, a shape map and a `CABackdropLayer` consuming `glassBackground`. Its illustrative Core Image reconstruction uses a linear inner height/amount mapping. [Glasmio's later native-material report](https://github.com/NEORUAA/Glasmio/blob/6334a14ff3e75da2ff81bafece100e7250a3a1bb/docs/native-materials.md#L63-L77) distinguishes geometric gradients, optical coordinates, original-color completion and a separate exterior strip. [The control measurements](https://github.com/NEORUAA/Glasmio/blob/6334a14ff3e75da2ff81bafece100e7250a3a1bb/docs/native-materials.md#L80-L106) distinguish moving foreground and lower-scene planes. These are useful clues about ownership and pass order. Neither source establishes one formula for every Apple device or OS build. The Linux reference uses no private API.

### Why a blurred plate survives even with a bright rim

If a base has already lost letter strokes to blur, shifting it a fraction of a pixel shows little parallax. A stack of films with alpha $a_i$ leaves only $\prod(1-a_i)$ of the backdrop. Two .35 films leave .4225. A highlight cannot recover that contrast. A second, mismatched SDF can also illuminate where no lens exists. The direction of an inverse warp controls **which texels enter the glass**. A positive outward offset imports content from outside a card and makes a cropped texture stick to its edge. A large inward offset that collapses too quickly can reverse text. Measure the derivative of the destination-to-source map, keep the center clean, and adapt the *finished* face to the actual ink.

## Geometry and units

Use the padded quad's upper-left pixel **edge** as the origin. Pixel centers are half integers. $+x$ goes right, $+y$ down. $p$ is a point relative to the shape center, $H$ its half extents, $m=\min(H_x,H_y)$, $r\in[1,m]$ its radius, $B$ the effective bevel width, $d<0$ inside, $g=\nabla d$ outward. This section uses $P$ for the power, 4 unless otherwise stated. Define positive part $[v]_+=\max(v,0)$ componentwise.

Scale logical geometry once using the actual physical render-target ratio. At 1.5×, a 1280 × 800 logical output occupies 1920 × 1200 physical pixels. A 16 dp corner becomes 24 px, an 8 dp bevel becomes 12 px and a 1 px outline is $2/3$ dp. Preserve fractional centers and half extents. Round the scissor outward. A fractional-scale compositor may resample a surface buffer, so derive Qt dimensions from its backing allocation, then account for the last resample when assessing a final edge. A full output contains 2,304,000 fragments before overdraw. Avoid full-output effects for a small control.

### The signed field and the Euclidean SDF

The zero contour satisfies

$$
 a=|p|-H,\qquad \|[a+r]_+\|_P=r .
$$

For $P=4$ the scalar $[x]_+^4$ has three continuous derivatives. At either tangent its curvature tends to that of the adjoining straight side, zero. Reflections across an axis introduce no kink on the outline. Where the center offset is zero the fourth power removes the absolute value. The contour gradient is nonzero. The implicit function theorem gives a $C^2$ or better outline and a genuine $C^2$ signed **Euclidean** distance in a sufficiently narrow normal tube. There is no global differentiable exact distance at the medial axis of a closed pill. In particular, the center has multiple nearest boundary points.

The shader therefore carries two quantities. The optical coordinate $d$ is a signed **inset depth** with an exact analytic gradient. Its level sets follow the installed nested-box convention, with a small smooth transition explained below. Coverage uses $d/\|g\|$, a local Euclidean distance estimate. Equating inset depth, a raw power norm and Euclidean distance everywhere would invalidate a subpixel error claim. For example, at a fixed-radius diagonal $\|g\|=1/\sqrt2$. A unit of inset there spans $\sqrt2$ units along the normal. A single field could not match both metrics to .2 px even at a 1 px inset. The shader never needs a unit direction on the inactive medial axis.

### Closed form for a translated corner

Every trial depth $x$ in [the installed search](/usr/include/hyprland/src/render/shaders/acrylicfinish.frag.inc:56) uses half extents $H-x$ and radius $R=\min(r,m-x)$. First suppose $R$ is fixed. The contour equation at $d=-x$ is

$$
  \sum_{i=x,y}[a_i+R-d]_+^P=R^P .
$$

Where both coordinates are positive they can be written $z+b,z-b$, with $b=(a_x-a_y)/2$. Clamp $b$ to $[-R/2,R/2]$. At the clamp exactly one coordinate vanishes, so the same solution covers a single straight side. With $P=4$,

$$
 2(z^4+6z^2b^2+b^4)=R^4,\qquad
 z=\sqrt{\sqrt{R^4/2+8b^4}-3b^2},
$$

$$
 F(a,R)=\max(a_x,a_y)-|b|+R-z .
$$

For $P=2$, $z=\sqrt{R^2/2-b^2}$. At $|b|=R/2$ both choices give $z=R/2$ and $F=\max a_i$. In the two-coordinate corner, $\max a_i-|b|=(a_x+a_y)/2$ and $z$ is even in $b$. This cancels the apparent diagonal crease. No finite differences or transcendental powers are required.

Let $c=(z+b,z-b)^{P-1}$ componentwise and $S=c_x+c_y$. Implicit differentiation gives

$$
 \nabla_a F\big|_R=c/S,\qquad
 F_R=1-R^{P-1}/S,\qquad
 g=\operatorname{sign}(p)\odot(c/S+F_R\nabla_a R).
$$

All denominators are positive in the active band. At the diagonal the two weights are exactly equal. On a straight side the vanished component tends to zero cubically for $P=4$, matching both first and second derivatives there. The early flat test follows from $F\le\max a_i+(1-2^{-1/P})R$. The implementation rounds that coefficient up to .16 or .30 and keeps an extra pixel. It may return a constant only where the visible shading is already flat. Circular corners ($P=2$) have $C^1$ joins, useful for actual capsules. Use the quartic for curvature-continuous panel corners.

### When the inset radius saturates

With $R=m-x$ the arc center stops translating. Define

$$
 q=[a+m]_+,\quad s=\|q\|_P,\quad \nabla_a s=q^{P-1}/s^{P-1}.
$$

The signed concentric solution is $s-m$. For $s\ge r$ the inset reaches the requested contour before saturation. For $s<r$ it reaches it afterwards. Substituting $R=s$ into $F$ gives $s-m$, so the exact inverse for the interior is $F(a,\min(r,s))$. A full-radius shape uses the concentric solution throughout. The literal min would change slope at $s=r$.

Use a compact cubic smooth minimum with **constant** support $k$,

$$
 h_k=\max(1-|u-v|/k,0),\qquad
 M_k(u,v)=\min(u,v)-kh_k^3/6,
$$

$$
 w=\partial_u M_k=\tfrac12-\tfrac12\operatorname{sign}(u-v)(1-h_k^2),\qquad
 \partial_v M_k=1-w .
$$

In the blend interval this is $(u+v)/2-k/6-(u-v)^2/(2k)+|u-v|^3/(6k^2)$. The second derivatives match at the support ends and remain continuous through the tie. Set $k=\min(2\,\mathrm{px},r/4,m-r)$, $R=M_k(s,r)$ and $\nabla_aR=w\nabla_a s$. At $m=r$ bypass the smooth min entirely. At $s\le r-k$ use the cheaper concentric solution. At the outer boundary $s\ge m$ because the norm grows by at least $m-r$ as the common offset increases. Its derivative is $\|q\|_{P-1}^{P-1}/\|q\|_P^{P-1}\ge1$. Thus $s-r\ge k$ there. The silhouette is unchanged.

In a reflected quadrant the effective translating radius never exceeds $s$. Its corner center cannot pass the short axis before it meets the concentric solution. At a fold axis the corresponding positive component vanishes or the concentric formula applies. Together with the tangent and diagonal results this gives $C^2$ optical depth on the active quartic band. Only a bounded smooth min and one algebraic solve are needed. During uniform specialization, an ordinary panel with $m-r\ge B+2$ never enters the radius blend in the visible band. One may remove the concentric evaluation from that program.

### Accuracy claims and their domains

**Inset depth.** Norm inequalities give $R^{P-1}\le S\le 2^{1/P}R^{P-1}$. The mean value theorem and $0\le\min(u,v)-M_k\le k/6$ imply

$$
 |d_{\rm smooth}-d_{\rm exact}|\le(1-2^{-1/P})k/6 .
$$

The installed eight-step midpoint has error at most $B/512$ on $[0,B]$. Clipping both depths to that interval cannot increase their difference. For $1\le B\le32$ px the real-arithmetic discrepancy is at most **.115535 px** for power 4 and **.160132 px** for power 2, even across the smoothed transition. The quartic bound is still below .2 at $B=64$. There is no claim for a different compositor power, the growing-radius Hyprglass law, tiny invalid boxes or a different optical transfer. A root bound on depth alone does not bound every RGB value near a sharp texture edge.

**Edge metric.** In a normal tube with $\|g\|\ge g_0$ and $\|\nabla^2 d\|_2\le L$, let $p=y+\delta n(y)$ where $y$ is its closest boundary point and $n=g/\|g\|$. Taylor expansion at $p$, $\|n(p)-n(y)\|\le L|\delta|/g_0$ and $1-n(p)\cdot n(y)=\|n(p)-n(y)\|^2/2$ give

$$
 \left|d(p)/\|g(p)\|-\delta\right|
 \le\frac{L\delta^2}{2g_0}+\frac{L^2|\delta|^3}{2g_0^2}.
$$

For the fixed quartic $g_0=1/\sqrt2$. The only nonzero Hessian eigenvalue in a corner is $-z''(b)/2=6(z+b)^2(z-b)^2R^4/S^3\le3/R$. For a concentric quartic $g_0=2^{-1/4}$ and $L\le3/(\sqrt2\,(r-|\delta|))$ by differentiating the norm. With $r\ge16$ px, $|\delta|\le1$ px and either $m=r$ or $m-r\ge3$ px, the larger bound is **.168 px**. These hypotheses exclude the radius blend from the 1 px tube. The numerical edge sweep below includes both endpoint regimes. This estimate concerns screen distance at the edge, with no assertion that it remains exact deep in a bevel.

For coverage use $d_e=d/\max(\|g\|,.5)$, $C=\operatorname{sat}(.5-d_e)$ and $C_o=\operatorname{sat}(.5+w_{\rm hair}-d_e)$. Exterior line weight is $(C_o-C)\alpha_{\rm hair}$. It cannot thicken an already opaque face. The .5 floor bounds gain at a stationary morph neck. The linear ramp approximates pixel integration. It is exact for a straight axis-aligned edge. Reserve $\lceil w_{\rm hair}+.5\rceil$ physical pixels outside the shape in the quad and damage, or choose a .5 px line for a 1 px paint margin.

## Dome and refracted ray

Let $x=\operatorname{sat}(-d/B)$ run from rim to center and $t=1-x$. Let $H_0=\alpha B$ be the dome height, $0\le\alpha\le.8$. Use $B\le\min(r,.9m)$ for panels and $B\le.9\min_i r_i$ for capsules, enforced in `bevelWidth`. A larger radius on one neighbor must not silently drive a tiny droplet's bevel. The width and ratio are physical geometry. Theme absorption path is a separate control.

| Cross-section $h/H_0$ | Positive dimensionless slope towards the interior, before multiplying by $\alpha$ | Consequence |
|---|---|---|
| Circular $\sqrt{1-t^2}$ | $t/\sqrt{1-t^2}$ | Vertical silhouette. Nonzero curvature where it meets the plane. Its sag and a refracted ray displacement are different quantities. |
| Convex squircle $(1-t^4)^{1/4}$ | $t^3/(1-t^4)^{3/4}$ | Flatter inner join, even steeper outer slope. Sampling the endpoint requires a limit or regularization. |
| Chosen $1-t^4$ | $4t^3$ | Two squarings for the height, a bounded edge slope $4\alpha$, three continuous derivatives at the flat join. |
| 1D lookup of resolved shift | Linear interpolation in the profile coordinate | Useful for a fixed index and a unit gradient. A variable $\|g\|$ changes both ray angle and travel. One table cannot solve every corner and saddle exactly. |

The chosen polynomial rounds the shoulder while keeping the outer edge finite. It differs intentionally from Kube's fourth root. A straight-edge scalar table of $D/B$ sampled at both endpoints and uniformly between them gives the following **sampled** interpolation errors for $\alpha=.8$, $n=1.5$ and $B=32$ px. Testing 65,537 positions against the formula below gave .17673, .04564, .01159 and .00292 px for 17, 33, 65 and 129 knots in double precision. Storage quantization would be additional. A lookup requires another dependent texture instruction and a choice for varying gradient magnitude. The analytic ray uses a square root and a reciprocal for its Snell coefficient. There is no lookup in the reference.

### Derivation for a vertical eye ray

The model is a single air-to-glass interface with the backdrop on the flat rear plane. It ignores a gap below the glass, multiple internal reflections and scene depth. [Snell's law and dielectric reflection](https://pbr-book.org/4ed/Reflection_Models/Specular_Reflection_and_Transmission) give the physically motivated part. Lighting interpretation and the profile are design choices.

$$
 h=H_0(1-t^4),\quad v=-\nabla h=4\alpha t^3g,\quad
 P_s=\|v\|,\quad N=(v,1)/\sqrt{1+P_s^2}.
$$

For incidence angle $\theta_i$, $\tan\theta_i=P_s$ and $\sin\theta_t=\sin\theta_i/n$. With $S_n=\sqrt{n^2+(n^2-1)P_s^2}$, $\tan\theta_t=P_s/S_n$. Apply the tangent difference identity and rationalize,

$$
 \tan(\theta_i-\theta_t)=P_s\frac{S_n-1}{S_n+P_s^2}
 = P_s\underbrace{\frac{n^2-1}{n^2+S_n}}_{Q(P_s,n)} .
$$

At $n=1.5$ this is $Q=1.25/(2.25+\sqrt{2.25+1.25P_s^2})$. Define outward displacement $A=hQv$, source point $p_s=p-A$ and relative path $\ell=(1-t^4)\sqrt{1+Q^2 P_s^2}$. The physical path is $H_0\ell$. There is no division by $\|g\|$ and the displacement naturally vanishes at a symmetric neck. In the open bevel $-B<d<0$ with positive height and nonzero gradient,

$$
 (p_s-p)\cdot g=-hQ\,4\alpha t^3\|g\|^2<0.
$$

This is strictly inward in **output-pixel space**. At both endpoints the mapping is the identity. At an exact saddle there is no unique inward direction. Clamping can shorten or stop a ray at the capture boundary. A positive lateral offset on a vertically flipped texture can still be inward. Apply the signed UV transform after choosing the direction in physical space.

**Compression and reversal.** Along a straight edge with inward distance $u$, $u_s=u+D(u)$ and $D=hP_sQ$. The local compression factor of source content is $J_n=1+D'(u)$. Values greater than one require minification filtering. Values below zero mean a folded inverse warp, even if all the samples are individually inward. A pure circular sag offset has an unbounded negative derivative at the outer edge. Its sign alone cannot prevent reversal. With the chosen dome $D(0)=D(B)=0$ and $J_n(0^+)=1+(4\alpha)^2Q(4\alpha,n)$. A 100,000-interval sweep gives the following straight-section results.

| $\alpha$ | Peak $D/B$ | Inward position $u/B$ of peak | Minimum $J_n$ | Limiting rim $J_n$ |
|---|---|---|---|---|
| .60 | .12758 | .2172 | .67055 | 2.352 |
| .80 | .21205 | .2289 | .44493 | 3.088 |
| 1.00, outside policy | .30984 | .2397 | .17910 | 3.870 |
| 1.20, outside policy | .41814 | .2496 | −.11987 | 4.681 |

At $B=12$ the chosen maximum is 2.545 px, large enough to move narrow strokes without echoing a whole glyph. The film and highlights remain visible over uniform backgrounds, where refraction alone is unobservable.

**Conservative capture reach.** Write the folded gradient as a convex combination of $c/R^{P-1}$ and $\nabla s$ with weight $R^{P-1}/S$ on the first and with the second scaled by $w\le1$. Both norms are at most one. The capsule union also preserves this bound. As $Q\le1/3$,

$$
 \|A\|/B\le (4\alpha^2/3)t^3(1-t^4)\le .258285 .
$$

The maximum of the bound occurs at $t^4=3/7$. Budget `ceil(.258285*B + min(.85, .30*.258285*B))` physical pixels for the longest blue ray. At $B=32$ this is 10 px. Add the reconstruction kernel footprint separately. Use the host's more conservative bound if it applies additional effects. For the [two-level design](02-compositor-engine.md) keep the declared filter support and damage guard, and reassess its support before enabling extra anisotropic taps or a wider mip chain.

## Backdrop coordinates, filtering and dispersion

### Capture and texture footprint

Let $P$ be the padded-quad position before subtracting the shape center. Store the source origin $o$ and diagonal scale $s$ in **texels**, with a negative component for a reflected axis. Let $T$ be the source dimensions. Map to

$$
 z=o+s\odot(P-A),\qquad
 uv=\operatorname{clamp}(z,\tfrac12,T-\tfrac12)/T .
$$

For a full-resolution Qt source covering the padded rectangle, `sourceMap=(0,0,1,1)`. For a y-flipped texture of height $T_y$ with the same extent use `(0,Ty,1,-1)`. For a tile beginning at $o_{\rm tile}$ and a quad beginning at $o_{\rm quad}$ in the same monitor space, $o=(o_{\rm quad}-o_{\rm tile})\odot s$ for positive axes. With an unpadded item source subtract the pad from the coordinates before scaling. Keep the **unclipped** shape center on partly offscreen cards. Preorient rotated captures or extend the adapter to a full 2 × 2 transform. A diagonal map cannot express an axis swap.

Compute derivatives of $s\odot(P-A)$ **before** the texture clamp, color branches or any per-pixel exit from `main`. Translation does not affect the derivative. Regular fragment derivatives taken inside nonuniform control flow can be undefined under [GLSL's derivative and texture rules](https://registry.khronos.org/OpenGL/specs/gl/GLSLangSpec.4.60.html). The geometry and ray helpers reconverge before these calls. When both desktop backends are available, `LG_FINE=1` requests `dFdxFine` and `dFdyFine`. This uses the corresponding row and column of the quad even when the framebuffer Y direction changes. Leave it off on GLES. Let $j_x,j_y$ be the two derivative columns in source texels per output pixel and $a=j_x^2$, $b=j_x\cdot j_y$, $c=j_y^2$, where vector squares denote dot products. The exact maximum squared singular value of $J$ is

$$
 \sigma_{\max}^2=\tfrac12(a+c+\sqrt{(a-c)^2+4b^2}).
$$

The cheap upper bound $\max(a,c)+|b|$ is the largest absolute row sum of $J^TJ$. It is exact for orthogonal columns and bounded above by $\sqrt2\,\sigma_{\max}^2$, at most .25 extra mip levels from the row-sum bound alone. The outermost fragment quad can straddle the identity mapping outside the lens. Supply a one-sided guard $r_e=1+Q P_s^2t^8$ that agrees with the straight-edge rim limit and decays rapidly. It is a heuristic away from that limit. With $\rho_0=\max(|s_x|,|s_y|)$,

$$
 \lambda=\min\!\left(L_{\rm last},\tfrac12\log_2\max(1,\max(a,c)+|b|,(\rho_0r_e)^2)\right).
$$

Pass this fractional LOD to `textureLod`. At 1:1 a flat interior gets level 0. A straight rim at .8 height ratio approaches level 1.63. With a half-resolution base the latter approaches .63. At least two complete mip reductions at 1:1 are therefore useful. A half/quarter pyramid packed as a texture with half-resolution **level 0** and quarter-resolution **level 1** uses `sourceMap.zw=(.5,.5)` and `frame.z=1`. The compositor plugin captures every pixel: its fine level is the 1:1 level 0, `sourceMap.zw=(1,1)`, and the half-size level below it starts the mipped chain. Always sample a separate capture.

For the separate textures of [stage F](02-compositor-engine.md), use `LG_PASS=0 LG_PYRAMID=1 LG_LINEAR=1 LG_GRAD=0`. Bind D1 to `backdrop` and D2 to `quarterBackdrop`. Both use bilinear filtering at their own level 0. The D1 size must be exactly twice D2 on both axes. In D1 coordinates clamp D2 to `[1,T−1]` before dividing by $T$. This is a D2 half-texel clamp. Read D1 once and add D2 only if $\lambda>0$, mixing by $\min(1,\lambda)$. The clear reference has zero blur floor. To implement the separate material extension's positive blur floor, raise the weight to `max(profile.blur, weight)` before this test. Budget a second central read in that extension, or prefilter D1. Anisotropic filtering on independent, single-level images cannot interpolate between them automatically.

For `LG_GRAD=1` pass $j_x/T,j_y/T$ to `textureGrad`. The sampler selects the level and directional footprint. Set its **real** maximum level and anisotropy explicitly. The manual `frame.z` ceiling and one-sided scalar guard apply only to the explicit LOD variant. Anisotropic filtering can preserve tangential detail at the cost of additional hardware work. See [PBRT's footprint analysis](https://pbr-book.org/4ed/Textures_and_Materials/Image_Texture) and [Qt texture filtering options](https://doc.qt.io/qt-6/qsgtexture.html). A QML property asking for smooth filtering alone gives no guarantee of anisotropy. With no available mips, `frame.z=0` prevents invalid LODs but cannot remove minification aliasing. Reduce bend or provide a prefiltered source.

Use a dedicated clamp-to-edge texture at every level. Half-texel clamping on level 0 alone cannot isolate an atlas tile in a lower mip. Keep UV phase stable across damage updates. Regenerate affected mips from the same frame, including their filter support. Avoid mip generation from uninitialized gutters. A derivative cannot repair stale frames or undo blur already baked into the source.

### Three rays with a bounded cost

Use a two-term [Cauchy model](https://ov-amrt.vlabs.ac.in/exp/spectrometer-determination-cauchys-constants/theory.html) $n(\lambda)=a+b/\lambda^2$ and [Abbe relation](https://www.rp-photonics.com/abbe_number.html) $V_d=(n_d-1)/(n_F-n_C)$. Choose representative C, d and F wavelengths $(656.30,587.56,486.13)$ nm and model values $n_d=1.5$, $V_d=60$. These are reference wavelengths for an RGB approximation. Green uses the d line as a reference index, independent of display subpixel layout.

$$
 b=\frac{n_d-1}{V_d(\lambda_F^{-2}-\lambda_C^{-2})},\qquad
 n_i-n_d=b(\lambda_i^{-2}-\lambda_d^{-2}).
$$

The red decrement is .301071 and blue increment .698929 of the full spread. Their ratio is .43076036. Linearizing the shift gives a fractional factor $\beta(n_i-n_d)$ with

$$
 \beta=\partial_n\ln Q=
 \frac{2n}{n^2-1}
 -\frac{2n+n(1+P_s^2)/S_n}{n^2+S_n}.
$$

At $P_s=0,1,2,3.2$ this is 1.3333, 1.2829, 1.2295 and 1.2015. Take $\beta\approx1.25$ on the CPU, giving `optical.y = clamp(.00728051 * artisticGain, 0, .30)`. With physical gain 1, $B\le32$ and the reach bound above the split is always under .061 px. Compile it out. The illustrative .26 excess uses a deliberately enhanced gain of about 35.7.

1. Form the green shift $A$. If $\|A\|^2 e^2\le .25$, stop at the **already displaced** green sample, where $e$ is the clamped blue excess. This cheap squared comparison includes the flat center and the rim. No near-zero normalization occurs.
2. Otherwise $\epsilon=\min(e,.85/\|A\|)$. Set $A_R=(1-.43076036\epsilon)A$, $A_G=A$, $A_B=(1+\epsilon)A$. Their signs cannot reverse and each side ray stays within .85 device pixels of green.
3. Clamp all source coordinates. Recompute the greater actual R–G or B–G separation squared $s_2$ by dividing each texel delta by the signed scale before taking its squared norm. Componentwise clamp is nonexpansive, so the first rejection is safe. Only when $s_2>.25$ issue the two side reads. Blend their red and blue channels over the green sample's red and blue by `smoothstep(.25,.64,s2)`. This avoids a color step at .5 px and finishes at .8 px.
4. Side reads use explicit $\min(L_{\rm last},\lambda+\log_2(1+2\epsilon))$ or the shared directional gradients. The small extra scalar bias allows for a changed Jacobian. Shared gradients approximate the two subpixel side footprints. Deriving three new gradients inside a conditional would be invalid.

For $d\le-B$ the slope is zero, and for $d\ge0$ the height is zero. Thus no split is possible outside the open bevel. This check is stronger than a threshold on absolute bend. A minified source can still hide sub-device-pixel information. For a low-resolution capture prefer a small gain or compile out the split.

## Crystal finish and readable foreground

### Transmission, lighting and outline

All sampled color operations below use **straight linear SDR sRGB** and an opaque backdrop. Precompose a translucent source over its real lower scene first. Picking individual channels from unrelated premultiplied colors at different alphas creates dark or bright seams. For encoded Qt textures `LG_LINEAR=0` decodes after the sample and encodes before premultiplication. Mips produced by filtering encoded UNORM values still average in that space. Prefer actual linear filtering and linear mip generation where available. Set `LG_LINEAR=1` only with the matching source and destination contract. Never decode or encode a second time in the compositor.

1. Pass center optical depths $\tau_0=\sigma D_{\rm material}$, in natural logarithmic units. The spatially varying path is $\tau=\min(.06,\tau_0\ell)$ per channel. [Beer–Lambert transmittance](https://www.pbr-book.org/4ed/Volume_Scattering/Transmittance) gives $T=\exp(-\tau)$. The thin-glass approximation $1-\tau(1-\tau/2)$ errs by at most $.06^3/6=.000036$ per channel. Neutral darkening multiplies the lower scene without adding white. The true geometric path here tends to zero at the outer edge.
2. Set $L=(.2126,.7152,.0722)$, $v=C_{\rm raw}\odot T$, $Y=L\cdot v$, and $C_b=\operatorname{sat}[(1-.08Y)(Y+\mathrm{satGain}(v-Y))]$. Use 1.2–1.3, default 1.24, for `satGain` on the clear reference. Before clipping this leaves chroma centered at the gain-scaled luminance. The neutral curve $Y-.08Y^2$ has derivative in [.84,1], preserving highlights without lifting OLED black. Clipping can change luminance, so remeasure after processing.
3. For a unit eye vector along $+z$, $\mu=N_z$. Use the [Schlick approximation](https://www.cs.cornell.edu/courses/cs4620/2019fa/slides/07rt-shading.pdf#page=40) $F_0=((n-1)/(n+1))^2=.04$ and $F=F_0+(1-F_0)(1-\mu)^5$. The reference shades the *excess* reflected energy over the flat baseline. A uniform white .04 layer would lift the entire dark center. The model omits environment maps and treats white reflections as an artistic light source.
4. Let $a=N_{xy}\cdot(-.6,-.8)$ for the top-left key, $b=\max(-a,0)$, $Y_0=L\cdot C_{\rm raw}$ and $u$ be `optical.w`. The view-space half vector has in-plane magnitude .68 and Z component $\sqrt{1-.68^2}$. Use repeated squaring for the power-16 highlight. The internal bounce is a localized opposing lobe, a proxy for focused light.

$$
 K=\max(0,.68a+.73321211\mu)^{16},\qquad
 J=\operatorname{sat}\big\{u(1-.55Y_0)[.62(F-.04)+.46(1-\mu^2)K+.16 b^2\,4t(1-t)]\big\},
$$

$$
 S=\operatorname{sat}\{u(.055+.095Y_0)b\,t\},\qquad
 C_f=(1-J)(1-S)C_b+J\,\mathbf 1 .
$$

On a flat center or a symmetric stationary neck $N_{xy}=0$ and both directional terms vanish. The exterior line has destination-space gray $1-\operatorname{smoothstep}(.08,.65,Y_0)$ and opacity `overlay.w` times the disjoint coverage. This darkens white page edges and brightens charcoal ones. Choose .20–.30 hair alpha. In a zero-tap pass substitute the host's estimated linear $Y_0$ and composite black shade and white shine over a thin neutral film. The overlay can suggest a lens on a blurred base but cannot change its sampling, spectrum or content-dependent saturation.

### Contrast proof and failure modes

[WCAG 2.2 SC 1.4.3](https://www.w3.org/WAI/WCAG22/Understanding/contrast-minimum.html) uses $(Y_{\rm light}+.05)/(Y_{\rm dark}+.05)\ge4.5$ for normal text. Compare without rounding. Decode sRGB $c$ as $c/12.92$ up to .04045 and $((c+.055)/1.055)^{2.4}$ above. The inverse switches at .0031308. Evaluate the actual opaque ink against the final background of the glyph area, after all lens and lighting operations. This verifies one contrast criterion. Application-wide conformance requires additional checks.

For a fixed foreground $Y_f$, dark ink requires $Y_b\ge4.5(Y_f+.05)-.05$. Light ink requires $Y_b\le(Y_f+.05)/4.5-.05$. With `#09090B` dark ink $Y_f=.002776131$, giving a floor of .18749259. White ink gives a ceiling of .18333333. The intervals are disjoint. A fixed near-transparent film cannot serve both ink polarities on arbitrary backdrops. Choose **one polarity per label or card**, with its own bound, independently of its instantaneous texels. Prefer dark ink for a white page and white ink for an OLED-dark surface when the host has reliable scene information. Freeze or hysteretically retarget a label as a unit. The guard remains active during motion.

For binary target gray $T_g$ (1 when lightening the face for dark ink, 0 when darkening for white ink) define $r_Y=Y(C_f)$ for target 0 and $r_Y=1-Y(C_f)$ for target 1. A knee $k$ and positive span $s$ give

$$
 D=\max(r_Y-k,0),\quad
 a_g=\frac{D^2}{\max(10^{-8},r_Y(D+s))},\quad
 C_{\rm safe}=(1-a_g)C_f+a_gT_g .
$$

Below the knee $a_g=0$. Above it, for the settings below the denominator floor is inactive and the new risk is $k+sD/(s+D)<k+s$. This is a continuous first-derivative shoulder, with no clipping plateau. It bounds every sampled pixel even on mixed photographs. It affects only backgrounds that would otherwise approach unsafe contrast.

| Fixed text | `legibility.xyzw` for a sampled face | Certified linear bound | Minimum ideal ratio from that bound |
|---|---|---|---|
| `#09090B` | `(1,.68,.11,0)` | $Y_b\ge.21$ | 4.926 |
| `#FFFFFF` | `(0,.105,.065,0)` | $Y_b\le.17$ | 4.772 |
| Decorative | `(0,1,.03,0)` | No ink guarantee | — |

Use [the palette-specific limits](04-interaction-and-materialyou.md) for other foregrounds and secondary roles. A guard for white ink does not automatically cover translucent gray text. Quantization to nearest encoded sRGB8 has a maximum linear channel change below .0045 by the largest slope of the sRGB decoding curve. The example margins accommodate one such quantization. Validate separately if later transforms or mixed alpha are involved.

For the default sampled Qt test, flat centers produced linear .906944 on white with dark ink and .002733 on `#09090B` with white ink. The ratios are approximately 18.13 and 19.91 respectively. With opposite fixed ink, the shoulder deliberately darkens the white page or lightens the charcoal background. A universal transparency requirement and an absolute contrast floor are incompatible on those mismatched extremes. Keep glyphs on fully covered, fully opaque pixels, with at least a two-device-pixel inset from the outer AA. Draw no further tint or unbounded noise over them. Protect after tone mapping, or use an opaque plate when HDR, opacity animation, a compositor color transform or a stale source prevents a final SDR bound.

**Zero-tap policy.** Prefer a known opaque reading plate for normal-size text when the host lacks a trustworthy per-label bound. For the alternative safety scrim, `legibility.w` mixes the final premultiplied layer toward a fully opaque target gray. Over any background the composed result is exactly $(1-w)C_{\rm before}+wT_g$ in the destination's blend space under full coverage and opacity. In linear blending, $w=.21$ toward white or $.83$ toward black suffices for the example bounds. In encoded sRGB blending, a per-channel worst-case bound needs $w\ge\mathrm{sRGB}(.21)=.49561$ for a white target or $w\ge1-\mathrm{sRGB}(.17)=.55080$ for a black target. Use .50 and .555 respectively. Such strong scrims can look milky. Keep them localized to reading regions or choose the plate. A host-supplied average only directs decorative light and cannot certify arbitrary pixels. For unprotected decoration use a body alpha near 0–.025 and `legibility.w=0`.

## Branchless liquid unions

A pass-3 box with center $c_i$ and positive half extents $h_i$ describes a horizontal or vertical round-ended capsule. Equal extents describe a droplet. Let $r_i=\min h_i$, $e_i=h_i-r_i$ and $v_i=p-c_i-\operatorname{clamp}(p-c_i,-e_i,e_i)$. The exact capsule SDF is $\|v_i\|-r_i$. Its gradient is $v_i/\max(\|v_i\|,10^{-4})$. The axis is safely in the flat region.

Combine two field/gradient pairs as $(M_k(d_a,d_b),w g_a+(1-w)g_b)$, with the cubic and derivative given above. A derivation of the common quadratic alternative appears in [Santos's smooth-min discussion](https://vgracianos.github.io/blog/smin/). Here $k$ is a positive constant for a draw. Making $k$ depend on normals would add $\partial_k M\,\nabla k$ and higher derivatives. A fixed $k$ keeps our vector the actual gradient and permits a branchless implementation. Use stable shape identities and the following grouping.

| Control | Shapes and grouping | Behavior |
|---|---|---|
| GlassSwitch | `M(A,B)` | A thumb and a moving droplet. Set equal half extents for a circle. |
| GlassSegmented | `M(M(A,B),C)` | Old indicator, bridge, new indicator. Draw the selected label once in the foreground. |
| Dock hover | `M(M(A,B),M(C,D))` | Two stable neighbor pairs. Do not sort by instantaneous pointer distance. |

The operation is symmetric in its two inputs and generally nonassociative. Coincident inputs bulge by $k/6$ per merge on a path. A gap $G$ between equal opposing faces first closes at the midpoint when $G/2=k/6$, i.e. $G=k/3$. Choose `mergePx` around three times the gap to bridge. Expand paint by up to $(N-1)k/6$ plus the AA and line margin. When two representations become identical, ease $k$ down before removing the duplicate, or cross the final subpixel difference only while the shapes are apart. Do not use a fake remote capsule with zero radius as a count mask. Compile `LG_COUNT` for the active set.

At a symmetric saddle $w=.5$ and opposite vectors give $g=0$. Normalizing this vector would create an instantaneous direction flip. The unnormalized slope suppresses displacement and directional light there. Smooth union guarantees a smooth scalar through the transition, while the zero contour necessarily has a critical point when topology changes. Tiny necks remain subject to raster coverage limits. Treat a moving union as one padded item. A single sample is intentionally achromatic to keep control flow uniform. Making the number of executed reads variable and requiring branchless one-tap center execution at the same time would require a separate draw or a different specialization.

### A local nonfolding bound for the capsule permutation

This bound is for a fixed set of analytic capsules and a positive constant blend width. It is independent of the numerical panel tests. Write $r_*=\min r_i$. In the open bevel each contributing primitive has $d_i\ge d$ and $\nabla^2d_i\preceq I/(r_*+d)$. The smooth min is concave in its two scalar arguments. Its Hessian adds a negative semidefinite term to the weighted primitive Hessians. By induction $\|g\|\le1$ and $\nabla^2d\preceq I/(r_*+d)$. Use one-sided limits at capsule tangencies.

Put $k_h=4\alpha t^3$, $k_h'=12\alpha t^2/B$ and $v=k_hg$. The derivative $M$ of $Qv$ with respect to $v$ has tangential eigenvalue $Q$ and radial eigenvalue $Q+P_sQ'$. Both are positive and at most $1/3$. The latter follows directly by differentiating the rationalized Snell coefficient. The source Jacobian is

$$
 J=I+Qvv^T-hM(k_h'gg^T+k_h\nabla^2d).
$$

Since $M$ commutes with $vv^T$, conjugation by $M^{1/2}$ makes this a symmetric matrix with the last term sandwiched between two $M^{1/2}$ factors. Its least eigenvalue is at least

$$
 1-\max(0,hk_h'/3-Qk_h^2)-hk_h/[3(r_*+d)] .
$$

Because $B\le r_*$, $r_*+d\ge Bt$. The loss from 1 is bounded by the larger of $\frac43\alpha^2t^2(1-t^4)$ and $\alpha^2t^2[16/3-(16/3+16Q)t^4]$. For $0\le t\le.8$, $P_s\le1.6384$ so $Q>.27$. For $.8\le t\le1$, $Q>.203$. Maximizing those elementary polynomials on the two intervals at $\alpha=.8$ bounds loss by .977 and .745 respectively. Thus the internal achromatic map has positive local determinant. This proves **local** orientation preservation for that permutation. It does not certify a globally bijective shape during topology change, clamped UVs, or a custom dispersive morph.

## ABI and integration

The [GLSL 450 fragment shader](../shaders/optics_reference.glsl) uses location 0 for both the `vec2 qt_TexCoord0` input and `vec4 fragColor` output. Set 0 binding 0 is a **224-byte std140** block named `buf`. Set 0 binding 1 is `sampler2D backdrop` for sampled variants only. Separate levels add `sampler2D quarterBackdrop` at binding 2. The Qt-compatible vertex stage supplies its matrix and upper-left UVs. A native compositor can emit the same UVs from a rectangle vertex shader. It should bind identity for unused matrix data and set opacity to 1.

| Byte | Member | Type | Contract |
|---:|---|---|---|
| 0 | `qt_Matrix` | mat4 | Built-in, column stride 16 |
| 64 | `qt_Opacity` | float | Built-in effective opacity, applied once to premultiplied output |
| 68 | `radiusPx` | float | Single shape in physical pixels, clamped to $[1,m]$. Pass 3 takes each radius from its box |
| 72 | `bevelPx` | float | Requested physical width. Use 1–32 for the shared error contract. No zero-width mode |
| 76 | `mergePx` | float | Constant smooth-min support per draw. Positive, with .001 numerical minimum |
| 80 | `frame` | vec4 | Padded quad width and height in device px, maximum explicit LOD, exterior width in px |
| 96, 112, 128, 144 | `shape0`…`shape3` | vec4 each | Local center XY and half extents ZW, device px. Only active inputs are read |
| 160 | `sourceMap` | vec4 | Texel-edge origin XY, signed nonzero source texels per output pixel ZW. Relative to D1 for separate levels |
| 176 | `optical` | vec4 | $\alpha$ clipped to [0,.8], blue excess clipped to [0,.30], saturation gain, light scale |
| 192 | `legibility` | vec4 | Target 0 or 1, nonnegative knee, positive span, overlay scrim in [0,1] |
| 208 | `overlay` | vec4 | Sampled XYZ are nonnegative center optical depths. Zero-tap XYZ are estimated linear Y, base alpha, base linear gray. W is exterior line opacity in both cases |

Keep inputs finite, extents positive and active half extents at least 1 px. Route sharp zero-radius rectangles, other negotiated powers, unsupported transformations and subpixel-degenerate objects to matching geometry or a solid fallback. A disabled effect should skip this draw. Supply an opaque correctly oriented source without feedback. Use premultiplied source-over, `ONE, ONE_MINUS_SRC_ALPHA`. For an already drawn compositor background, do not render another full rectangular opaque copy outside the antialiased mask.

Qt Quick [binds shader properties, premultiplies colors and handles atlases](https://doc.qt.io/qt-6/qml-qtquick-shadereffect.html). Use `real` and `vector4d` for numeric properties. A `color` property changes vector values by its alpha. Use a dedicated [ShaderEffectSource](https://doc.qt.io/qt-6/qml-qtquick-shadereffectsource.html) with an explicit physical `textureSize`, `smooth: true`, `mipmap: true`, `visible: false` and a separate lower item as `sourceItem`. Keep the glass output and the live native label outside its capture subtree. Disable atlas coordinates. Set `live: false` and explicitly refresh static local sources only on content changes. Reusing an out-of-date interactive track defeats optical correctness. The overlay program needs no source property or offscreen texture.

The following Qt block illustrates the tested 192 × 96 logical item at 1.5×. The supplied `captured` texture covers 288 × 144 physical pixels. In production supply the actual backing size, the appropriate ink tuple and all active shape properties. The local `.qsb` URLs are examples for a build directory, independent of any live shell assets.

```qml
ShaderEffect {
    width: 192
    height: 96
    property real radiusPx: 24
    property real bevelPx: 12
    property real mergePx: 12
    property vector4d frame: Qt.vector4d(288, 144, 5, 1)
    property vector4d shape0: Qt.vector4d(144, 72, 130, 56)
    property vector4d shape1: Qt.vector4d(191, 72, 45, 36)
    property vector4d shape2: Qt.vector4d(96, 72, 39, 26)
    property vector4d shape3: Qt.vector4d(144, 54, 28, 28)
    property vector4d sourceMap: Qt.vector4d(0, 0, 1, 1)
    property vector4d optical: Qt.vector4d(.8, .26, 1.24, 1)
    property vector4d legibility: Qt.vector4d(1, .68, .11, 0)
    property vector4d overlay: Qt.vector4d(.013, .017, .010, .28)
    property variant backdrop: captured
    fragmentShader: "internal.qsb"
}
```

`LG_LINEAR` defaults to 1 for the compositor and 0 for Qt. For GLES use the generated `300 es` source, preserve highp and match the input varying name. `qsb` may translate the uniform block into a **plain named GLSL uniform struct** with a generated instance name on GL. The 224-byte layout describes the original SPIR-V interface. If integrating extracted GLSL directly, query its actual field locations, or use a matching native block when compiling a native adaptation. Uploading the binary block to an unrelated generated uniform struct will not bind its fields. Qt RHI manages this translation for `ShaderEffect`.

### Build and inspect

`qsb` infers the shader stage from the extension. Run this smoke test from the engine root. It works in a fresh temporary directory below that root and leaves both reference files unchanged.

```bash
set -eu
work=$(mktemp -d "$PWD/.optics-check.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
export TMPDIR="$work"
ln -s "$PWD/shaders/optics_reference.glsl" "$work/glass.frag"
cd "$work"
qsb=/usr/lib/qt6/bin/qsb

bake_glass() {
    local name=$1
    shift
    "$qsb" -O --glsl '300 es,330' "$@" -o "$name.qsb" glass.frag
    "$qsb" -x spirv,100 -o "$name.spv" "$name.qsb"
    spirv-val --target-env vulkan1.0 "$name.spv"
    "$qsb" -x reflect -o "$name.json" "$name.qsb"
    "$qsb" -x glsl,300es -o "$name.frag" "$name.qsb"
    glslangValidator -S frag "$name.frag"
    spirv-dis "$name.spv" -o "$name.spvasm"
}
bake_glass compositor -DLG_PASS=0
bake_glass pyramid -DLG_PASS=0 -DLG_PYRAMID=1
bake_glass internal -DLG_PASS=1
bake_glass overlay -DLG_PASS=2
for count in 2 3 4
do
    bake_glass "m$count" -DLG_PASS=3 -DLG_COUNT="$count"
    bake_glass "om$count" -DLG_PASS=3 -DLG_COUNT="$count" -DLG_MORPH_OVERLAY=1
done
glslangValidator -V -S frag -DLG_PASS=0 -o native.spv glass.frag
spirv-val --target-env vulkan1.0 native.spv
grep -c 'OpImageSampleExplicitLod' ./*.spvasm
grep -c 'OpBranchConditional' ./*.spvasm
```

For the validated WCL desktop Qt path, bake separately with `qsb -O --glsl 330 -DLG_FINE=1 -DLG_PASS=1 -o internal.qsb glass.frag`. This pack contains SPIR-V plus a GL variant requiring `GL_ARB_derivative_control`. Mesa accepted and executed the desktop GL shader. The standalone local glslang checker rejected the extension overload at version 330. Check the original GLSL 450 or the generated 450 for syntax and use a driver link test for that GL 330 extension path. Do not combine `LG_FINE=1` with a GLES target in the same bake. A 450-only GL pack linked against Qt's default vertex shader failed because its explicit varying location had no matching vertex output. Use the tested 330 pack on the WCL desktop or supply a matching explicit-location vertex stage. The portable GL/GLES pack above avoids both constraints.

## Validation

Measured here with Qt Shader Baker 6.12.1, glslang 16.7.0, SPIR-V Tools, Mesa 26.3.3-arch3.1 and the Intel WCL render device. The tests ran in private offscreen targets with synthetic inputs. The offscreen runs left the desktop and shell configuration untouched. They establish shader and numerical behavior. Physical OLED luminance, panel motion, color profiles and end-to-end compositor behavior remain unmeasured.

### Compilation, branch and instruction audit

The 258 configurations are the Cartesian products below. Unused switches were held constant. Every variant passed `qsb -O`, original `glslangValidator -V -S frag` and `spirv-val --target-env vulkan1.0` on both the original and baked SPIR-V. Reflection checked every offset and sampler binding. Portable packs also included GLSL ES 300, desktop 330 and 450, HLSL 50 and MSL 12. Extracted portable GLSL was parsed again by glslang. Fine derivatives used desktop 330 and 450, with the 450 reparse and separate Mesa driver checks for 330. HLSL and MSL were translation checks only.

* 192 ordinary sampled variants · passes 0/1 × two linearity settings × two chroma settings × two powers × three contours × two filtering paths × two derivative modes.
* 24 separate-level variants · linear pass 0 with two chroma settings × two powers × three contours × two derivative modes.
* 12 overlays · pass 2 × two linearity settings × two powers × three contours.
* 24 sampled unions · pass 3 × three counts × two linearity settings × two filtering paths × two derivative modes.
* 6 procedural unions · pass 3 × three counts × two linearity settings.

The SPIR-V arithmetic column counts `OpFAdd`, `OpFSub`, `OpFMul`, `OpFDiv`, `OpFNegate`, `OpVectorTimesScalar`, `OpDot`, `OpExtInst` and X/Y derivatives including fine versions, each once per static instruction, regardless of vector width. It omits memory traffic, control flow, selections, constants and comparisons. Branches count `OpBranchConditional`, samples count `OpImageSampleExplicitLod`, including gradient operands. No implicit samples or loops remained. For each native case, Mesa `INTEL_DEBUG=fs` emitted the following static fragment counts for direct GLSL on GL 4.6. SIMD widths, register allocation and instruction costs are driver-specific. The compiler reported zero spills, fills and loops in these programs.

| Variant, defaults unless specified | SPIR-V arithmetic | Branches | Sample sites | WCL SIMD16 / SIMD32 instructions |
|---|---:|---:|---:|---:|
| Compositor | 266 | 9 | 3 | 428 / 430 |
| Compositor, ordinary panel `LG_CONTOUR=1` | 224 | 6 | 3 | 358 / 364 |
| Compositor, full radius `LG_CONTOUR=2` | 196 | 4 | 3 | 327 / 331 |
| Compositor, ordinary panel, `LG_CHROMA=0 LG_GRAD=1` | 176 | 4 | 1 | 281 / 279 |
| Compositor, separate D1/D2 | 281 | 12 | 6 | 479 / 476 |
| Internal Qt | 279 | 9 | 3 | 495 / 499 |
| Qt overlay | 181 | 6 | 0 | 245 / 244 |
| Morph 2 | 201 | 0 | 1 | 317 / 320 |
| Morph 3 | 232 | 0 | 1 | 350 / 356 |
| Morph 4 | 263 | 0 | 1 | 382 / 386 |
| Morph 4, overlay | 199 | 0 | 0 | 226 / 229 |

Reducing overdraw, selecting a known contour, eliminating a physically invisible split and precomputing uniform coefficients avoid more work than rewriting fifth powers in isolation. In the common fixed-radius corner the depth solve uses two square roots, a few products and a shared reciprocal for the gradient. One generic power norm in the installed search has three dynamic powers. A nontrivial corner can need a boundary test, an inner test and eight more norms, then another gradient evaluation. Exact operation counts of the old code depend on the branch and driver. No speedup factor is inferred from that comparison.

### Numerical replication

Use double precision for the oracle. For each $P\in\{2,4\}$ take $r\in\{8,12,16,24,36,48,72,96\}$, $m-r\in\{0,.25,1,2,3,5,8,12,24,48\}$, $H=(m+140,m)$, $B=\min(32,2r/3)$. For $j=0…512$, let $\theta=j\pi/1024$, $v=(\cos\theta,\sin\theta)$ divided by its $P$-norm. For $i=0…128$ use $x=Bi/128$, $R=\min(r,m-x)$ and $p=H-(x+R)+Rv$ with the scalar inset applied to both components. By construction the exact answer is $x$. The following pseudocode defines the comparison independently of the inverse formula.

```text
residual(t) = normP(max(abs(p) - H + t + min(r,m-t), 0)) - min(r,m-t)
if residual(0) >= 0 return 0
if residual(B) <= 0 return B
lo = 0
hi = B
repeat 8 times
    mid = (lo + hi)/2
    if residual(mid) <= 0 then lo = mid else hi = mid
return (lo + hi)/2
```

The omitted inner-box term in this sign test cannot change the sign for positive radius. Compare `clamp(-d,0,B)` against the result. For the Euclidean check, keep $r\ge16$, gaps 0 or at least 3, move the exact boundary point along its unit normal by $-.05i$ for $i=-20…20$ and measure $d/\|g\|$ against that signed offset. Compare analytic gradients to central differences spaced $10^{-5}$ px on every other angle and depth.

| Maximum observed absolute error | Quartic | Circular |
|---|---:|---:|
| Inverse with radius blend disabled, 5,294,160 points per power | $4.98\times10^{-14}$ px | $4.98\times10^{-14}$ px |
| Smoothed inverse vs exact depth | .053035 px | .097632 px |
| Eight-step midpoint vs exact | .062500 px | .062500 px |
| Smoothed inverse vs eight-step | .115531 px | .160132 px |
| Near-edge Euclidean metric, 883,386 points per power | .016007 px | .027695 px |
| Gradient vector error | $3.39\times10^{-9}$ | $9.38\times10^{-7}$ |

A second sweep added gaps .001, .01 and .1 and tested $B=\min(32,.9m,r)$, 6,882,408 depth points per power. For every other depth and angle the central-difference inverse-map test divided the determinant by the largest singular value. A negative result detects local reversal. At $\alpha=.8$ the minima were .4370 and .2901 for green, .2681 and .0772 for the capped blue coordinate at excess .30, quartic then circular. Removing the radius cap gave negatives down to −.9044 for blue. The cap has a measured purpose. The panel sweep covers those inputs. Other aspect ratios and subpixel motions require their own regression tests.

A WCL RGBA32F diagnostic returned depth, both shift components and gradient magnitude from the GLSL functions. The 256 × 144 test used the two powers, all three applicable contour paths, radii 8–48, gaps from 0 to 36, fractional center offsets 0/.375/.499, $B_{\rm requested}=32$ and $\alpha=.8$. Across 4,015,835 active-bevel samples, the largest depth discrepancy from the smoothed double implementation was below .000006 px and displacement-vector error below .000010 px. The largest measured gradient-length error was below .000045. No nonzero ray pointed outward. A linear ramp gave green shifts of +2.5273 and −2.5273 px on symmetric sides at depth 2.5 px with $B=12$, against ±2.5296 px analytically. Clipped inputs with 15 px excess at either texture end did not wrap.

### Readability, moving texture and RHI

**Color and alpha.** Render a 256 × 144 quad to float RGBA, centered half extents (120,64), $B=12$, $r=24,64,57.25$, both Y orientations and both ink guards. Include full white, `#09090B`, exact black, a gradient with mixed colors and a one-pixel checker. For pass 3 use two to four capsules, $B=11$, `mergePx=12` and both overlapping and separated centers. Each of nine programs saw 1,105,920 output pixels per API run, including an opacity .627 case checked only for premultiplication. The direct GL 4.6 and baked GLES 3.2 runs had no nonfinite output, negative channels or RGB above alpha. The lowest sampled ratio on the tested fully covered pixels was **4.87867:1**. The overlay's protected central test region, composited over the worst extreme with the encoded safety scrim, reached at least **4.93814:1**. Those overlay numbers require the scrim. They do not describe the aesthetic transparent preset.

**Motion.** A diagnostic returned the linear `sampleScene` result before artistic color changes, with zero dispersion. Render one-pixel horizontal black/white stripes and a grayscale 16 px Pretendard Medium Korean/Latin text fixture at 1:1. Use $B=12$, $\alpha=.8$, left and top edge 8 px and sample the first two complete output rows across the straight top. For stripes translate the source by 1/8 px through 16 phases. For text use 161 frames at 1/4 px per frame, $x=40…215$, and measure frames 2…160. Rasterize the fixture below at the origin with Pango/Cairo, white on black, 16 physical px high, no wrapping. Upload the grayscale samples as linear RGBA8 and generate five mip reductions. Read rows 8 and 9 with `sourceMap=(0,frameIndex*.25,1,1)`. The spatial reference averages 128 bilinear source evaluations equally spaced within each destination pixel along the curved normal map. Record the RMS of $C_i-2C_{i-1}+C_{i-2}$ as a temporal variation measure. Neither metric is a perceptual score.

```text
한글 0123  Clear Type  빛과 글자
Glass Shader 01234  유리 테스트
표면 굴절과 대비  OLED 120 Hz
이동 1234   가독성 검증  Mixed
가나다 라마바  ABCD 019 789
```

| WCL filtering | Stripe RMS, row 1 | Text spatial RMSE, rows 1 / 2 | Temporal second-difference RMS, rows 1 / 2 |
|---|---:|---:|---:|
| Level 0 only | .28684 | .13147 / .11376 | .03975 / .03717 |
| Explicit trilinear LOD | .00000 | .14519 / .15628 | .01191 / .01198 |
| `textureGrad` with 4× anisotropy | .00016 | .09847 / .09925 | .01774 / .01706 |

The scalar footprint suppressed this high-frequency motion most strongly and also softened the orthogonal direction. The anisotropic option gave smaller text error and about 55% less first-row temporal variation than level 0. The test applies to compressed rim rows. A flat interior intentionally retains normal text motion. For a second diagnostic, D1 was 128 × 72 and D2 its exact 64 × 36 mip. Manual separate-level filtering differed from the matching hardware mip chain by at most .001912 per channel over 110,592 channels. A marker in D2 measured zero central weight and .15665 maximum first-row weight on the chosen raster.

**Real Qt Quick.** `QQuickRenderControl` rendered the internal, overlay, three sampled morphs and three overlay morphs with the Qt default vertex shader through both OpenGL and Vulkan QRhi on WCL. The item was 192 × 96 logical, the RGBA8 render target 288 × 144 at DPR 1.5. Read back after three offscreen frames and account for `QRhi::isYUpInFramebuffer()`. The white fixture matched byte-for-byte. A second source had narrow colored bars on charcoal, a white central plate and asymmetric red and green stripes. Portable derivative selection produced maximum channel differences of 6 codes for the internal lens and 23 codes for the morphs, localized near mip transitions. Forcing a fixed level removed that disagreement. In the `LG_FINE=1` desktop build the largest difference was **one code** on the patterned fixture, with 2 differing bytes for the internal renderer, 1 for each sampled morph and 0 for each overlay. Use fine derivatives where the desktop driver supports them. Do not assume identical quad derivatives across APIs.

### GPU timing envelope

These are **finish-only** GL 4.6 timer-query measurements, in milliseconds per draw, on the actual WCL device. Use RGBA8 source and destination, a prebuilt mip chain, premultiplied blending, $r=24$, $B=12$, active half extents equal to half the viewport minus 2, and a subpixel-changing source origin. A full-output quad here is a stress case. Do not draw the whole output for a small pill. For the four-shape case use four 136 × 106 capsules. After 12 warm-up draws, take 33 `GL_TIME_ELAPSED` batches, 10 draws each for the small card and 2 each for the full output. Repeat three times in mixed order. The table gives the median of the three batch medians.

| Direct GLSL program | 576 × 132 | 1920 × 1200 |
|---|---:|---:|
| Compositor, generic contour, RGB available | .0230 | .6077 |
| Compositor, ordinary, no split, fine derivatives, explicit LOD | .0215 | .5863 |
| Compositor, ordinary, no split, fine derivatives, 4× anisotropic | .0212 | .5802 |
| Internal Qt equations, ordinary contour, fine derivatives | .0284 | .7745 |
| Overlay, ordinary contour | .0102 | .2659 |
| Four sampled capsules, fine derivatives | .0419 | — |

The first small-card batch group after idle was sometimes much slower, e.g. .0519 ms for the anisotropic program. Frequency scaling, concurrent work and cache state matter. The timings exclude capture, building mips, Qt scheduling, plugin integration, presentation, panel power and full-frame latency. No refresh-rate or wattage claim follows. See [the iGPU measurement plan](03-igpu-power-budget.md) for system-level testing. For shipping, first restrict the painted area and dirty updates, then compare the contour and filtering variants with the real background and text. No live Hyprland or QuickShell setting was changed to obtain these results.
