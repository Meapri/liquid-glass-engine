# 02 · lumen-glass compositor design

**Target** — Hyprland 0.57.2 on GLES, Quickshell 0.3.2 on Qt Wayland. This is a specification and a [C++20 interface](/home/naen/Projects/liquid-glass-engine/compositor/DESIGN.hpp). It defines a proposed plugin and Qt bridge. Neither is installed by this document.

**Decision** — Quickshell sends one small, atomic list of analytic cards per surface layout change. A compositor element immediately below the matching native surface samples the already composed lower scene. Two reduced-resolution draws retain independent half and quarter textures. One finish draw reconstructs, refracts, adjusts contrast and blends the glass. Hyprland then draws the original foreground once. Empty space between islands costs no glass fragments.

**Power contract** — With a settled scene, no dirty input and no pending transition, lumen-glass requests **zero frames, timers, wakeups, GPU commands and readbacks**. A clock repaint can still require a cached finish. A video behind the bevel can require a refill on each damaged frame. Display scanout, other compositor effects and client activity remain outside this guarantee. Zero additional battery drain and runtime performance require measurement.

## 1. Evidence from this installation

`pkg-config --modversion hyprland` returned `0.57.2`. The installed packages were `hyprland 0.57.2-6.1`, `quickshell 0.3.2-1.1` and `qt6-wayland 6.12.1-1.1`. [version.h](/usr/include/hyprland/src/version.h) identifies clean commit `11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947`. The [installed executable](/usr/bin/Hyprland) has ELF build ID `19a4666ff2d089ac64d54239eee7fdaa2f64873e`, a GCC 16.2.1 compiler stamp and a dependency on `liblua.so.5.5`. These identify the inspected build. A running session can predate its on-disk replacement.

I inspected the installed declarations, compiled signature checks, checked exported symbols and compared the relevant implementation sources with the [pinned tree](https://github.com/hyprwm/Hyprland/tree/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src). The headers describe the interfaces. The following implementation links explain behavior that declarations alone cannot establish.

| Installed interface | Behavior that constrains the design |
|---|---|
| [OpenGL.hpp](/usr/include/hyprland/src/render/OpenGL.hpp:132), [Context.hpp](/usr/include/hyprland/src/render/Context.hpp:33), [types.hpp](/usr/include/hyprland/src/render/types.hpp:85) | `Render::GL::CHyprOpenGLImpl` owns cached GL state. `ctx.m_data.currentFB` is the current target. `mainFB` and `outFB` have different roles. [begin()](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/OpenGL.cpp#L733-L791) binds and may clear a pooled work buffer. Pixels outside freshly composed coverage are unsafe to sample. |
| [Pass.hpp](/usr/include/hyprland/src/render/pass/Pass.hpp:11), [PassElement.hpp](/usr/include/hyprland/src/render/pass/PassElement.hpp:28), [PreBlurElement.hpp](/usr/include/hyprland/src/render/pass/PreBlurElement.hpp:4) | **No `CBlurPassElement` exists here.** `Render::CRenderPass::add(UP<IPassElement>&&)` appends an element. Its vector and `simplify` are private. `CPreBlurElement` is the native precompute marker. Its [normal-path overrides](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/pass/PreBlurElement.cpp#L5-L23) request full damage, disable simplification and prevent discard. A plugin element uses `EK_CUSTOM` and `draw(Render::CRenderContext&) -> std::vector<UP<IPassElement>>`. |
| [LayerSurface.hpp](/usr/include/hyprland/src/desktop/view/LayerSurface.hpp:37), [SurfacePassElement.hpp](/usr/include/hyprland/src/render/pass/SurfacePassElement.hpp:14), [layer rules](/usr/include/hyprland/src/desktop/rule/layerRule/LayerRuleApplicator.hpp:51) | `Desktop::View::CLayerSurface` exposes mapping, fullscreen visibility, animated geometry, alpha, namespace, rules and weak monitor ownership. [renderLayer](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/Renderer.cpp#L1016-L1114) validates content, mapping, input eligibility, opacity and lock routing, adds dimming, then queues textured surfaces. Popup rendering is a separate traversal. |
| [BackgroundEffect.hpp](/usr/include/hyprland/src/protocols/BackgroundEffect.hpp:13), [WLSurface.hpp](/usr/include/hyprland/src/desktop/view/WLSurface.hpp:86), [protocol XML](/usr/share/wayland-protocols/staging/ext-background-effect/ext-background-effect-v1.xml:104) | `ext_background_effect_v1` copies a surface-local integer `wl_region` into pending state. Use the applied `CWLSurface::m_hasBackgroundEffect` and `m_blurRegion`. The [commit listener](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/protocols/BackgroundEffect.cpp#L26-L65) assigns the region and damages the global surface box when available. |
| [EventBus.hpp](/usr/include/hyprland/src/event/EventBus.hpp:34), [SharedDefs.hpp](/usr/include/hyprland/src/SharedDefs.hpp:19), [Renderer.hpp](/usr/include/hyprland/src/render/Renderer.hpp:158) | `Event::bus()->m_events` has `render.preChecks`, `render.pre`, `render.stage`, `layer.opened/closed/updateRules`, `view.destroy`, monitor and config events. There is no per-layer pre-draw event. `RENDER_PRE` and `RENDER_POST` lack a context. All other supplied context references are borrowed for the synchronous emission only. |
| [PluginAPI.hpp](/usr/include/hyprland/src/plugins/PluginAPI.hpp:9), [HookSystem.hpp](/usr/include/hyprland/src/plugins/HookSystem.hpp:12) | API `0.2` passes C++ objects across the boundary. `registerCallbackDynamic` is obsolete. `findFunctionsByName`, `createFunctionHook`, `CFunctionHook::hook` and `removeFunctionHook` support version-specific interception. None promises a stable C++ ABI. |

### Why acrylic misses the islands

1. [Configuration](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/config/values/ConfigValues.cpp#L239-L290) selects `decoration:blur:variant`. The [provider enum](/usr/include/hyprland/src/render/blur/Provider.hpp:25) assigns acrylic value 8. Defaults include size 8, passes 1, `new_optimizations=true`, `xray=false`, refraction 24 px and bulb 48 px. These are source defaults. No live configuration was read.
2. [Layer blur selection](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/desktop/view/LayerSurface.cpp#L520-L530) first checks global enable. An attached background effect takes precedence over the layer rule, including when the applied region is empty. Otherwise the `blur` rule decides. Popups have a separate `blur_popups` path.
3. Layer render data inherits `rounding=0`, `dontRound=true` and power 2. [drawSurface and drawTex](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/ElementRenderer.cpp#L311-L359) propagate zero rounding. The [live shape](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/ElementRenderer.cpp#L510-L534) is at most one unrotated `SBlurShape` for the texture box. [Acrylic](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/gl/blur/Acrylic.cpp#L50-L96) accepts radius zero for a valid box. Its [lens shader](/usr/include/hyprland/src/render/shaders/acrylicfinish.frag.inc:123) then follows the outer rectangle. A full-screen panel puts the bevel at the panel edges. Clipping the result to three cards cannot create three sets of normals. The explicit [protocol clip](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/OpenGL.cpp#L1884-L1950) is inside the non-shader-blend branch.
4. [Material requirements](/usr/include/hyprland/src/render/gl/blur/Material.hpp:11) are set to `preparedInput=true` and `liveBlur=true`. [shouldUseNewBlurOptimizations](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/Renderer.cpp#L1638-L1661) returns false for the active live provider before checking xray or tiled eligibility. This bypasses reuse across consumers without rewriting the setting. [preRender](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/GLRenderer.cpp#L388-L457) can still mark monitor-wide work. Acrylic inherits a [nonanimated default](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/gl/blur/Material.cpp#L19-L25). Live sampling alone creates no continuous animation.
5. [Kawase](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/gl/blur/Kawase.cpp#L45-L110) clamps `P` to 1…8. Its damage radius is `2 × max(size,1) × (2^P − 1)` plus material reach. Acrylic adds `ceil(clamp(refraction,0,48)+1)` for positive refraction, otherwise zero. Preparation, [P reductions, P expansions and a finish](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/gl/blur/Kawase.cpp#L208-L291) cost `2P+2` stages before surface composition, potentially several draws per damaged region. Setting passes to 3 gives eight stages. The proposed three stages replace this work only for owned glass.

### What the local hyprglass implementation already solves

The comparison is against the read-only v1.3.0 checkout at `11c0dd6a3f8ce7ecfb22471a67931244b24ce367`.

- [Defaults](/home/naen/Projects/hyprglass/src/PluginConfig.cpp:87) enable live resampling at a cap of 30, with force mode off. [The observer](/home/naen/Projects/hyprglass/src/BackgroundDamageObserver.cpp:165) gates on commits, can fall back to whole-surface damage and tests extents against padded boxes. Scattered damage or empty space between cards can create false hits. [One shared deadline timer](/home/naen/Projects/hyprglass/src/BackgroundDamageObserver.cpp:366) flushes owed resamples. It can wake after a burst. The code does **not** establish perpetual 30 Hz idle polling. Zero uncaps the rate.
- [Layer interception](/home/naen/Projects/hyprglass/src/main.cpp:458) already guards snapshots, foreign renders, lock routing, unmapped layers and popup cases. It still has to mirror compositor branches. Its pre/post pair surrounds the original call, temporarily suppresses native blur and redirects the layer into a temporary target. [Cache hits](/home/naen/Projects/hyprglass/src/GlassLayerSurface.cpp:473) avoid refilling the backdrop but retain the redirect and composite. [Blur](/home/naen/Projects/hyprglass/src/GlassRenderer.cpp:406) uses two draws per iteration. Optional [contour construction](/home/naen/Projects/hyprglass/src/Contour.cpp:208) adds a seed, two distance, two smoothing and a resolve stage when rebuilt.
- [Sample padding](/home/naen/Projects/hyprglass/src/GlassRenderer.hpp:21) is **60 px**. [Clipped blits](/home/naen/Projects/hyprglass/src/GlassRenderer.cpp:228) truncate scaled destination edges and clear uncovered padding to transparent. Filtering across that boundary is worth testing. A fixed three-pixel monitor bleed was **not reproduced or established** by this audit. Use a three-pixel sentinel pattern in the edge test below.

## 2. Geometry and commit ownership

| Transport | Information preserved | Cost and limitations |
|---|---|---|
| **Recommended** · private Wayland v1 on Qt's existing connection | Actual `wl_surface`, stable card ID, signed 24.8 box/radius/power, style, paint order and commit binding | O(cards) metadata only on change. Analytic signed distance field (SDF) coverage and normals in the finish. No alpha extraction, contour field, screen capture or per-frame IPC. Requires a small native Qt extension. |
| [Quickshell BackgroundEffect](https://quickshell.org/docs/v0.3.2/types/Quickshell.Wayland/BackgroundEffect/) plus alpha | Integer region union with holes. Alpha reflects text, icons, shadows and the transparent spaces between them. | Good compatibility path for ordinary native blur. Radius, power, subpixel edges, card IDs and overlap order are lost. Recovering normals may require a mask target and a distance transform. Integer clipping alone cannot recover them. |
| Unix socket, JSON, dispatchers | Logical card list, if a binding scheme is added | A separate connection lacks surface commit ordering. Avoid using PID, title or layer namespace as a surface identity. Reserve Lua and IPC for coarse control and on-demand diagnostics. |

### Proposed `lumen_glass_manager_v1`

Publish the global only after host checks and hook installation. Bind `get_surface(new_id, wl_surface)` on the same `wl_client`. Resolve via [CWLSurfaceResource::fromResource](/usr/include/hyprland/src/protocols/core/Compositor.hpp:76), verify the owning client and role, and keep weak surface/layer references plus an allocated 64-bit generation. Accept explicitly opted-in top or overlay roots and separately registered layer-shell popups with a verified parent. A namespace allowlist narrows policy. It cannot authenticate an owner. Never return scene pixels, sampled colors or another client's geometry.

A surface receives `replace(serial_hi, serial_lo, phase, width, height, cards:array)` and `destroy`. Responses are `prepared(serial)`, `active(serial)`, `rejected(serial, reason)` and `revoked(reason)`. The native bridge owns the two serial words. Keep 64-bit values out of JavaScript numbers. `prepare=0`, `activate=1`, `clear=2`. A clear carries an empty array. Every other request contains the complete list for one surface.

| Word | Type | Meaning |
|---|---|---|
| 0 | u32 | Nonzero ID, unique on this surface and stable across movement |
| 1…4 | i32 × 4 | `x,y,w,h` in surface-local logical units times 256. A negative origin is legal. |
| 5…6 | i32 × 2 | Radius and superellipse power times 256. Radius ≤ half the short side, power in [2,8]. |
| 7 | u32 | `0` neutral, `1` light ink, `2` dark ink. Match [EngineSpec.card](/home/naen/Projects/liquid-glass-engine/qml/EngineSpec.qml:48). |

Use little-endian words, exactly 32 bytes per card and at most 64 cards (2 KiB). Check length and alignment-independent decoding before [validate](/home/naen/Projects/liquid-glass-engine/compositor/DESIGN.hpp:64). Reject invalid phases, repeated or decreasing serials, duplicate IDs, invalid ranges, excess memory or unsupported roles atomically. Limit pending states per surface and total live leases per client. Keep the last good **applied** snapshot until its replacement, clear or revocation. Copy data before returning from the Wayland handler.

`style` specifies ink polarity. Select material defaults separately from a pre-agreed surface profile and theme revision. The optional `set_profile(card_id, profile_id, palette_revision)` sideband stages a bounded lookup for the next replacement. Clear Liquid, Balanced Optical and Focused Sheet are the IDs 0, 1 and 2, today three names of one glass. Intern the validated revision string as a server-local token. Reject unknown revisions, duplicate profile bindings and IDs absent from the card list. An omitted profile selects the configured surface default. This preserves the wire record and distinguishes two different quartic materials. A theme-only change can reuse the pyramid when its footprint and filter are unchanged.

### Getting the right Qt frame

1. The bridge obtains the item's actual `QQuickWindow` and maps its bounds to the surface after ancestor transforms. Use [QWaylandApplication::display()](/usr/include/qt6/QtGui/qguiapplication_platform.h:75) and the installed **private** [QWaylandWindow::surface()](/usr/include/qt6/QtGui/6.12.1/QtGui/qpa/qplatformwindow_p.h:152). Rebuild this adapter for Qt private-ABI changes. Rebind on surface creation, destruction or role changes. A [PanelWindow](https://quickshell.org/docs/v0.3.2/types/Quickshell/PanelWindow/) can span the output. Its input `mask` stays independent.
2. Coalesce layout, visibility, material and transform changes at scene synchronization. Submit an immutable list only on a real change. Use the same surface request stream as the pending buffer. A Qt scenegraph signal alone cannot prove `wl_surface.commit` association. Require a verified pre-commit integration on the selected Qt Wayland backend. Never issue a competing commit or call `wl_display_roundtrip` on the draw path. Fall back if another commit can intervene.
3. For a concrete stock-host marker, send one `wl_surface.frame` request immediately before a changed replacement, serialized with that buffer. At `replace` capture a weak reference to the **new** last entry of `m_pending.callbacks`, rejecting missing or reused markers. Associate it with the copied list. Confirm that `stateCommit` contains the marker and the expected buffer update. At `m_events.commit` look for that identity in `m_current.callbacks`, consume the newest matching serial, and drop superseded or expired entries. Check applied size, role, generation and phase again. Null-buffer unmap takes priority. Never send, clear or consume Hyprland's callbacks yourself. The client destroys its one-shot callback on completion and never rearms it. Unchanged frames request none.
4. The marker is needed because [surface commits](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/protocols/core/Compositor.cpp#L165-L219) can queue behind fences, be rejected, or [merge before application](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/protocols/types/SurfaceStateQueue.cpp#L93-L110). The [merge and update routines](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/protocols/types/SurfaceState.cpp#L122-L244) carry frame callback objects forward. This is a proposed association technique specific to this build. Test it with delayed and merged commits before enabling it. A single mutable pending vector can put tomorrow's shape over today's text.
5. In `prepare` the shell still paints the Qt fallback. Validate dimensions, capability, shader readiness and budget, then acknowledge. In `activate` the matching buffer removes the fallback plate and keeps native foreground. Apply the glass **on that commit**. The `active` reply confirms the transition and never triggers a second removal. While active, replace lists directly on changed commits. For a planned exit, clear in the buffer that restores the Qt plate. On abrupt loss, revoke and request one Qt repaint. A crash can leave a transition frame until the client repaints.

## 3. Placing the glass in the real pass

The [protected function](/usr/include/hyprland/src/render/Renderer.hpp:298) is `Render::IHyprRenderer::renderLayer(CRenderContext&, PHLLS, PHLMONITOR, const Time::steady_tp&, bool popups, bool lockscreen, bool workspaceScene)`. Its three flags matter. [RENDER_POST_WINDOWS](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/Renderer.cpp#L1329-L1352) precedes top layers, their fadeouts, overlays and the later popup loop. Drawing everything there puts higher popovers behind the wrong content. `RENDER_PRE_WINDOW` and `RENDER_POST_WINDOW` concern windows. `RENDER_POST_WALLPAPER`, `RENDER_PRE_WINDOWS` and `RENDER_POST_MIRROR` also lack the required ordering.

**Use the actual queued surface.** [addPassElement](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/Renderer.cpp#L586-L598) forwards to `currentPass(ctx).add`. This executable contains direct calls from surface construction paths to `CRenderPass::add`. Use that one insertion hook, with the exact member ABI `void (*)(Render::CRenderPass*, UP<IPassElement>&&)` on this x86-64 build. An exported wrapper may have been inlined. Resolve the complete demangled signature once, reject ambiguity and check that the intended call path actually reaches the hook before acknowledging `prepared`. No private-vector access or `renderLayer` replacement.

- At `RENDER_BEGIN` open a short-lived frame record for the normal main pass. Store its address as an equality token, output generation and a copy of initial damage. Never retain the event's context reference. At `RENDER_LAST_MOMENT` close collection and finalize plans before [endRender invokes the pass](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/GLRenderer.cpp#L113-L139). Reset stale records on aborted frames, next begin and monitor destruction.
- For the matching pass, quickly reject non-`EK_SURFACE` entries. Check the concrete `CSurfacePassElement` type, `m_data.pLS`, monitor, applied resource identity, texture, effective alpha and mapping. A root needs `mainSurface && !popup`. A real popup needs `popup` and its own registered resource. A popover inside a panel is just another card. Reject unsupported below-parent subsurface trees whose first textured surface differs from the registered root. Skip nested passes, unowned children and duplicate offers.
- Preserve normal host eligibility. Require an unlocked session, visible layer, normal output, matching target, no snapshot, capture, mirror, foreign scene, `readOnlyEffects()`, transformed-source redirect or nested backdrop capture. Recheck these in `draw`. Fail closed on an unsupported projection, simultaneous mirror attachment or protected-content route. Never carry a desktop sample into a restricted render. Clear caches across lock, output lifetime, backend loss and privacy transitions.
- Keep native layer blur, popup blur and xray disabled for participating surfaces. Do not attach `BackgroundEffect` to the active panel. At queue time verify the policy, including conflicting plugins. For an accepted owner set the copied `SRenderData::blur=false` before pass analysis, including any owned auxiliary surfaces inheriting the root flag. Leave independent popups and unowned surfaces untouched. If an unowned child would inherit native blur or a second plugin also claims the plane, reject the binding. Do not modify global blur properties, rule objects or protocol state. Ordinary windows can keep Kawase and their normal optimizations.
- Invoke the original `add` trampoline directly to queue per-card fill slots first, then the per-card finish slots in list order, then the original surface **exactly once**. The final plan activates only the dirty fills. Inactive slots claim no blur hint and issue no GL commands. All same-plane fills see the same lower scene. Another layer samples the scene including earlier layers and their native text. A reentrancy guard and immutable generation-checked handles prevent duplicate registration. No GL work occurs in the queue hook.

The custom elements return `EK_CUSTOM` and a stable `passName()`. Their [draw path](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/ElementRenderer.cpp#L849-L854) performs the work and returns an empty vector. `opaqueRegion()` is empty, `needsPrecomputeBlur()`, `requiresFullDamage()` and `undiscardable()` are false. `boundingBox()` returns an outward enclosing **monitor-local logical** box for that single read or paint rectangle. `discard()` leaves an unfilled entry dirty. A discarded finish must never need to restore a redirected framebuffer.

## 4. Damage is a dependency, repair is a redraw

### What 0.57.2 supplies

[damageSurface](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/Renderer.cpp#L2987-L3033) computes surface damage, scales and translates to global logical coordinates, then subtracts the output origin and applies the output scale. [damageBox](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/Renderer.cpp#L3077-L3101) accepts global logical coordinates. In this implementation `skipFrameSchedule=true` skips its damage insertion too. [CMonitor::addDamage](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/output/Monitor.cpp#L1086-L1107) accepts monitor-local scaled pixels, can upgrade to full damage for cursor zoom and schedules a frame on accepted damage.

The [damage ring](/usr/include/hyprland/src/output/DamageRing.hpp:7) is sized to `m_transformedSize`. Its [implementation](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/output/DamageRing.cpp#L67-L136) clips incoming regions. `beginTransaction()` moves out current damage and empties the live ring. Age 1 returns the transaction's current region, ages 2…4 union the previous 1…3 submissions, and nonpositive or larger ages return the whole output. More than eight rectangles collapse to extents only when their bounding area is at most twice their summed area. A successful transaction rotates history. Rollback, including destruction of an unfinished transaction, restores captured damage. **Never start a second transaction to inspect damage.**

[renderMonitor](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/Renderer.cpp#L2321-L2413) can finish via direct scanout before `render.pre`. The latter runs before the no-work check. `RENDER_PRE` precedes acquisition. [beginRender](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/Renderer.cpp#L1931-L1958) obtains buffer-age damage and may add pending mirror damage. `RENDER_BEGIN` sees repair damage, possibly forced full by debug settings, zoom or tracking mode. [RENDER_POST](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/Renderer.cpp#L2473-L2501) precedes presentation submission. It is unsafe to infer success there. [The commit coordinator](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/output/OutputCommitCoordinator.cpp#L145-L179) can complete asynchronously.

[Pass analysis](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/pass/Pass.cpp#L144-L272) caches both blur flags before drawing. A live element **must** provide a bounding box. With ordinary simplification, Hyprland scales the union of live boxes, protects its 2× provider expansion against opaque culling, intersects the boxes with incoming damage, expands that intersection once for `finalDamage`, then expands it again by 1.5× for working damage. [simplify](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/pass/Pass.cpp#L41-L98) walks back to front, discards missed boxes and subtracts opaque regions. `ctx.m_data.damage` at draw is the remaining per-element repaint region. It can exceed the element box or omit occluded pixels. Neither this region nor `finalDamage` identifies the producer of a change.

### Track sources before they are unioned

A mapped [layer commit](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/desktop/view/LayerSurface.cpp#L316-L344) damages its entire geometry and later calls `damageSurface`. A full-screen panel clock can therefore generate full-output damage. Subtracting the panel rectangle from the final union loses simultaneous window changes. Calling `computeDamage` again can also consume or miss buffer damage.

Use a small per-output journal while a binding is visible. The strict stock adapter needs three additional internal interception points. All four hooks are checked together and installed transactionally. The preferred future host API would expose the same producer, transaction and per-plane insertion data directly.

| Hook in the pinned build | What the adapter records |
|---|---|
| `void Desktop::View::CLayerSurface::onCommit()` | A scoped attribution candidate for a mapped, stationary root with unchanged placement, scale, viewport, stacking, opacity and no committed shell changes. Restrict attribution to the verified direct geometry damage and root-surface damage paths. Reentrancy, rearrangement, other effects or uncertain provenance promote the affected records to unknown. |
| `bool Monitor::CDamageRing::damage(const CRegion&)` | Call the original once. For accepted writes copy clipped rectangles into the pending journal under the proven owner or unknown. The inspected binary routes the box overload and `damageEntire` through the region overload. Verify that fact again on rebuild. Keep overlapping records from different producers independently. |
| `Monitor::CDamageRing::CTransaction Monitor::CDamageRing::beginTransaction()` | Seal the journal at the same boundary as the real ring. Compare its union with an age-1 snapshot using the host's coalescing rules. Call the original once and return its move-only transaction intact. Leave new arrivals in the next journal. On mismatch, journal overflow, missed hook or rollback, treat the uncertain area as unknown. Exclude plugin repaint requests only under an explicit scoped tag. |

At assembly time classify provenance against the **actual** queue order on that monitor. A known owner-only commit is repair for its own plate. It can change the backdrop of a later plane. Unknown changes count as below. Track previous and current bounds for movement, unmap, z changes, dimming, workspace transitions and occlusion changes. Include damage propagated through lower native effects using their support, or invalidate the affected lower effect's bounds when support is unknown. Never propagate the plugin's synthetic repair as new source damage. On direct scanout, missed generations or an aborted frame invalidate affected leases on the next normal presentation.

This guarantees exact intersection against recorded regions. Stock Hyprland does not expose a public, perfectly source-labelled scene diff. Two producers can cover the same pixel and host damage may be conservative. If the attribution proof is unavailable, an age-1 snapshot at `RENDER_PRE` with uncertain or late additions treated as unknown is a **degraded** mode. It can reblur on a clock tick. Do not advertise strict background-only behavior in that mode. Use the Qt fallback where strict mode is required.

### Per-card planning

Use `CSurfacePassElement::getTexBox()` and the [same scale and edge rounding as drawSurface](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/ElementRenderer.cpp#L250-L277) for the parent texture. Map the card proportionally from committed logical surface size into that pixel box. This accounts for the animated position, local offset and fractional scale. Preserve the continuous geometry even if the output clips it. Reject unsupported rotations, shear, crop or nonuniform scaling unless an inverse transform is supplied. Avoid multiplying the Qt device-pixel ratio twice.

Let `B` be the outward-rounded card with one physical pixel for AA, clipped to the surface and monitor. Let `d` be the upward-rounded maximum per-axis displacement of **any** RGB ray, including dispersion. On Regular glass that is UiUi's edge bleed, 0.35 of the shorter side, validated at ≤2048 px. For the kernels below the conservative support is `2 × (1 + 2 + 4) = 14` px. Each level permits one input-texel offset plus one for linear filtering. A larger kernel or added tap changes this contract.

```text
T = align_out_to_4(expand(B, d + 14))      virtual tile, may extend offscreen
S = T ∩ [0,W) × [0,H)                      exact clipped source box
D = union of lower and unknown changes     separate per plane, before buffer age
A = original buffer repair region           includes old buffer history

dirty = missing lease OR changed sample key OR prior failed fill OR intersects(D, S)
```

Use canonical disjoint pixman rectangles. `intersects(D,S)` means at least one nonempty rectangle intersection. A bounding extent spanning the gap between two islands is insufficient. [footprint, plan and fill](/home/naen/Projects/liquid-glass-engine/compositor/DESIGN.hpp:153) implement this policy without a host dependency.

1. On new registration, removal, geometry or style change, request one damage event for the union of old and new paint rectangles. Coalesce at surface commit. Empty, hidden, fully covered, fullscreen-suppressed, unmapped and zero-alpha planes have no glass work. Keep a stale bit for reveal, cancel pending markers on unmap, and invalidate old pixels once. Use only proven opaque coverage for full occlusion.
2. During queue assembly reserve a slot per island. At `RENDER_LAST_MOMENT` finalize the slots before analysis. Walk planes bottom to top. A dirty card adds its **whole** `B` to output damage and its **whole** `S` to working demand even when the original change touched only the halo. Propagate changed `B` to higher planes. A new finish parameter only changes `B` if `T`, `S` and the kernel stay valid. Same-plane cards share the incoming `D`.
3. Preserve buffer history without modifying the transaction. For each aged repair, replay the dependency closure bottom to top. Whenever repair intersects a card's `S`, include `B` in possible repaint, including higher dependent cards. Changes in placement or material already seed old/new `B` in the ring. Union this repair closure and all required `S` into `ctx.m_data.damage` before the pass runs. The host derives `finalDamage` during pass analysis. This conservative stock path may also copy the halo. Aged repair alone never sets `dirty`. Recheck final per-element damage at draw, since a higher read demand or native effect can introduce a late cached finish.
4. In the common unobstructed case keep both native blur flags false. If an upper opaque region may cut a dirty read, protect that fill's logical `S` with `needsLiveBlur=true` on a static provider. This is a planner hint only. `EK_CUSTOM` performs no native blur. Avoid the hint with animated providers because the host schedules future damage for **any** flagged element. For uncertain coverage with an animated provider, disable simplification for that affected pass only, measure the cost, or decline the plane. Never force full-monitor damage as a standing policy.
5. Require `S − validBelow = ∅` before sampling. In the normal main pass this requires current-frame lower composition, coverage in element damage and no unresolved clip, redirect or unreadable source. Every same-plane fill must succeed before any finish. On failure keep dirty, draw a safe solid ink plate or restore Qt ownership, and avoid recurring retries. On a hit finish only within `B ∩ elementDamage ∩ clip`. No intersecting repaint means no GL calls. No render demand means the plugin never schedules a frame.

A cache key includes binding generation, card ID, output lifetime/scale/mode/transform, stacking epoch, color description, context generation, kernel revision and `T,S`. A swapchain buffer ID, frame number, unchanged list serial or text content revision would defeat reuse. Use the [power budget](/home/naen/Projects/liquid-glass-engine/docs/03-igpu-power-budget.md) of 48 MiB steady and 128 MiB maximum (96 MiB unless configured) for the entire private pool, including staging allocations. A configured budget may lower this ceiling. Release hidden and unpinned least-recently-used entries first. Eviction sets the lease to zero. Pin entries through draw/discard. Reclaim retired GL names only with the correct context current. Never retain a monitor's borrowed work texture between frames.

## 5. One glass pipeline on GLES

A miss uses **two reduced-resolution Kawase passes plus one optical finish**. This is a Dual-Kawase-style reduction with reconstruction fused into the finish. A full symmetric two-level Dual-Kawase implementation would also materialize two upsample targets. No full-size backdrop copy, native blur call, alpha matte or CPU luminance meter is part of the primary path.

| Stage | Reads → writes | Work |
|---|---|---|
| D1 · capture and reduce | Current work texture → private `T/2` | Bind a different draw FBO first. For each half texel, read its source center with weight 4 and four diagonals at ±1 source texel with weight 1 each. Divide by 8. Clamp **every tap** to valid source texel centers inside `S`. |
| D2 · reduce | Half → private `T/4` | Same normalized five-tap kernel in half-texel units with a one-texel diagonal offset in that level. Preserve both results. |
| F · finish | Half and quarter → restored current work FBO | Evaluate analytic shape, refracted ray, level weights, optional RGB split, material, lighting, contrast and AA. Blend once under the original surface. On a hit only F may run. |

Each level is a dedicated single-level texture with linear filtering, clamp-to-edge, no depth or stencil and no automatic mip generation. Use high precision for coordinates and derivatives. Sample from the already rendered opaque work texture only while another framebuffer is the draw target. Never bind a sampled texture as that draw attachment. Mark a level valid only after a complete overwrite. An untextured, multisampled, externally transformed or incompatible target declines this fast path.

**Coordinates and boundaries.** For reduction scale `k` in {2,4}, output texel `i` represents `T.min + k × (i + 0.5)` in source pixels. Express F's sample position in each level as `(p − T.min)/k`, clamp to `[0.5, levelSize − 0.5]` and divide by level size. Use the host's projection and texture orientation exactly once. The virtual tile preserves the four-pixel sampling phase near monitor edges. D1 extends the nearest **valid pixel**, including at corners. No transparent border, unrelated monitor or stale pool texel enters the filter. Never clamp to a normalized constant such as .001. Its physical width grows with the texture.

**Optics.** Port the [optical reference](/home/naen/Projects/liquid-glass-engine/shaders/optics_reference.glsl) to GLES highp with two samplers. Its Qt/Vulkan layout and single mipmapped sampler need an adapter. Preserve the geometry and ray math. Use the power-2 rounded rectangle or capsule, the reference quartic for power 4, and a matched generalized superellipse for negotiated other powers. For a generic outer contour with local center-relative `p`, half extent `h` and radius `r`, use `q = abs(p) − h + r` and `F = length_power(max(q,0)) + min(max(q.x,q.y),0) − r`. The zero set is exact. For power other than two its magnitude approximates Euclidean distance. Normalize by gradient length near the edge, handle the zero-gradient interior explicitly, and use a rectangular branch for zero radius. Coverage is `clamp(0.5 − F/max(fwidth(F),ε),0,1)`. Preserve the full unclipped shape under a monitor clip.

Use a bounded inward displacement that vanishes at the outer rim and flat interior. Derive the ray footprint **before** any divergent early return. With `u` the displaced coordinate in half-level texels, use the larger derivative length, a one-sided rim bound and a floor of one for `ρ`. Set `quarterWeight = max(profile.blur, clamp(log2(ρ),0,1))`. Bilinear reconstruction mixes half and quarter. For a compressed footprint the quarter texture also filters the bevel. Reject or reduce a lens whose footprint still aliases beyond the supported range. Do not silently add a third blur chain. Keep the green sample for the flat body. Fade in extra red/blue samples only when clamped separation exceeds half a physical pixel. Cap the strongest offset to the profile limit and include it in `d`.

**Adaptive contrast.** Use a validated linear SDR work path. Decode once, apply transmission, saturation, film and light, then protect the complete face under native ink. Follow the [material and contrast contract](/home/naen/Projects/liquid-glass-engine/docs/04-interaction-and-materialyou.md). Let `Y = dot(rgb, (.2126,.7152,.0722))`. Choose `g=0` for light ink and `g=1` for dark ink. With validated knee `K` and positive shoulder `s`, compute `risk = mix(Y,1−Y,g)`, `a = max(risk−K,0)`, `w = a²/max(ε,risk×(a+s))` and `rgb = mix(rgb,vec3(g),w)`. Neutral skips the guard. Keep polarity fixed across an island. Encode once for the destination, premultiply by coverage and effective plane opacity, then source-over with `GL_ONE, GL_ONE_MINUS_SRC_ALPHA`. Keep glyphs within fully covered areas. Use a solid reading plate if composited opacity, HDR conversion or final color processing prevents verified contrast. Never claim that a wallpaper average protects text over video.

**State isolation.** Scope GPU work to the render thread and current EGL context. Use [saveDrawState](/usr/include/hyprland/src/render/Context.hpp:51) and [CFramebufferBindingGuard](/usr/include/hyprland/src/render/OpenGL.hpp:59) with `g_pHyprRenderer->glBackend()`. The latter only restores read/draw FBO bindings and viewport. Use the backend's `bindFramebuffer`, `setViewport`, `setCapStatus`, `blend`, `blendFunc`, `setActiveTexture`, `bindArrayBuffer` and `scissor(ctx,rect,ctx.m_data.transformDamage)` for cached state. Use a private VAO and sampler objects. Restore program, VAO, sampler/texture bindings, active unit, blend state, scissor box and enable, stencil, color masks and any touched buffer bindings on **all** exits. A raw program bind must restore the exact previous GL program before any host shader operation, since [useShader caches its ID](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/render/OpenGL.cpp#L2418-L2426). Do not mutate the host texture's filtering state. Disable inherited scissor and stencil for full private-level fills, restore target clipping for F. Report private framebuffer deletion through `onFramebufferDeleted` if bound through the backend. Avoid `glFinish`, synchronous readback and allocating on hits.

**Budget example.** For `B=[8,328)×[8,52)` and `d=13`, `T=[−20,356)×[−20,80)`. D1 writes 188×50 and D2 writes 94×25. Both RGBA8 levels use 47,000 bytes before driver overhead. F covers at most 14,080 pixels. The two levels together occupy `5/16` of the virtual tile's texels. RGBA16F doubles storage and requires renderable/filterable format support. Test FBO completeness, maximum texture dimensions, safe byte arithmetic and pool capacity before activation. These are area and storage estimates, never power measurements.

### One glass

Every card has the same glass. The three profiles stay in the protocol and in Lua, and all of them select it. It is UiUi's Regular, number by number: geometry, blur radii, tone, bleed, shadows and light, which `uiuiParity()` and `iprParity()` check. How it is made is its own in two ways, and neither is a matter of taste:

1. **Every pixel.** The backdrop is captured at its full size, where UiUi takes half of it or less.
2. **Blur without a seam.** The narrow and the wide blur show one picture, both bent by the lens, and at the outline both are 1.4 points wide (of a large sheet; a small card has less). Inwards the wide one grows along a smootherstep until it has UiUi's 8 points, 44 points deep. UiUi bends only the narrow one and has the wide one at 8 points everywhere, which puts a frame where the lens ends. There is no dispersion.

One number says how dense all of it is, `configure({ glass_tint = 0.5 })`, from 0 to 1. It is UiUi's tint amount and moves every value in two straight lines:

| | 0, clear | 0.5, as Apple has it | 1, tinted |
| --- | --- | --- | --- |
| wide blur, narrow blur, both at the outline (points) | 3.5, 2.8, 1.0 | 8, 5, 1.4 | 8, 5, 1.4 |
| lighten (light glass), darken (dark) | 0.2, 0.15 | 0.9, 0.9 | 0.9, 0.9 |
| wide blur, mixed in as it is | 0.5 | 0.5 | 1 |
| black level of light glass | 0.125 | 0.4 | 0.4 |
| fill of light glass, white | 0 | 0.2 | 0.5 |
| fill of dark glass, of a gray of 0.125 | 0 | 0 | 0.5 |
| brightest that dark glass gets (small, large) | 0.72, 0.72 | 0.6, 0.35 | 0.6, 0.35 |

From 0.5 up this is UiUi's own recipe, below it ours is clearer. The two points above hold for every value, and the lens, the light and the shadow do not change. A call with `glass_tint` and nothing else changes nothing else, so a slider can send it while it is dragged: only the finish is drawn again, and no backdrop is captured or measured but that of glass over other glass. Any other call sets everything, and then a missing `glass_tint` is 0.5. `stats().glass_tint` is the one in use. Clear glass is harder to read on: where the tone turns, black ink has 4.5 : 1 instead of 6.7, and white ink 3.2 : 1 instead of 6.1.

`interiorRect()` begins where the ramp has ended, so that the slim interior shader needs one width only and gives what the whole one does to the bit (`seamless()`).

### Adaptive tone

Glass follows the brightness of what is behind it, for clients that bind version 2 of the protocol and unless Lua says `adaptive = false`. A version 1 client cannot hear `backdrop_tone`, so its glass stays with its committed ink.

1. **Measure.** Only a rebuilt D2 is measured. One draw averages the coarse level (half the size of the capture) and its mips under the card into 4 × 4 texels of a shared atlas. Each texel counts as bright as the eye takes it, `sqrt(0.2126 r² + 0.7152 g² + 0.0722 b²)` of its display values: a gray is itself, a pure red 0.46 and a pure blue 0.27. The cards of one surface leave together, through one pixel pack buffer behind one fence. Later frames poll the fence with a timeout of zero. Without a later frame, a one-shot timer polls every 20 ms until the fence has passed, and is then disarmed. Nothing waits for the GPU.
2. **Decide.** All visible cards of a surface share one tone, from the mean of their luminances weighted by area. Above 0.55 it is light glass with black ink, below 0.48 dark glass with white ink. In between it stays what it was, and a first look there gives a panel white ink. At the ends of that band white ink has at least 3.6 : 1, not counting the shadow that the shell gives it, and 70 % black ink 6.3 : 1. The first measurement decides at once. Later ones need a second in a row, or 100 ms without one that disagrees. The glass in the bar of an application is judged by the color of that bar, which goes with ink that the shell cannot change: light above 0.55, dark below 0.48, and in between as the theme.
3. **Fade.** `finishBlock(…, darkMix)` moves recipe and rim from light (0) to dark (1) over 220 ms. Each frame asks for the next until the end is drawn. The pyramids stay, and both ends are the static glass to the bit.

Surfaces that belong together keep one tone, too: `tone_follows = { ["os-tray-menu"] = "os-bar" }` names, by layer namespace, whose tone a surface takes for its home (at most 16). It turns in the same frame as the one it follows. Only where its own backdrop would make that ink hard to read does it decide for itself: black ink below 0.38, until 0.5, and white ink above 0.76, until 0.72.

`stats()` counts `luma_reads`, `adaptive_flips` and `wakeups`, and shows in `timers` whether the timer is armed. At rest the counts stand still and `timers` is 0.

### Wallpaper shade

White ink and glass need a ground that is not too bright. The engine lays black over the whole wallpaper, as deep as that wallpaper asks for, unless Lua says `wallpaper_shade = false`. The depth is one number for each monitor. Panels, windows and menus never change it. Only another wallpaper does.

1. **Measure.** The wallpaper is the topmost mapped surface of the background layer. When it commits, its own texture is averaged into 4 × 4 parts, like the backdrop of a card, so that windows in front do not matter. The second brightest part is its brightness: one lamp in a dark picture does not count. This is the one readback that waits, about 1 ms, so that a new wallpaper has its shade in its first frame. A wallpaper that plays is measured at most once a second, and a change of less than 0.02 is none.
2. **Decide.** `shade = 1 − 0.654 / brightness`, from 0 to 0.35. The bright parts of every wallpaper come down to 0.654, and a darker one stays as it is.
3. **Draw.** One black rectangle in the render pass after `RENDER_POST_WALLPAPER`, below everything else. The glass above it samples the shaded wallpaper.

A lock screen paints its own wallpaper, where the engine draws nothing. It takes the number from `stats().wallpaper_shade` (`"DP-1=140 HDMI-A-1=0"`, thousandths). `wallpaper_shades` counts the changes.

On the way into a lock the windows and the bar go out of focus and the wallpaper does not. For those frames they are drawn on a work buffer with an alpha of its own (`ARGB8888`, or half floats on a deeper screen), since a ten-bit screen has only two bits of it. `stats().defocus_frames` counts the frames blurred that way, about ten for a lock with windows at 60 Hz, and `defocus_unblurred` those that should have been and were not. It stays 0.

## 6. ABI guard, Lua and rebuilds

Keep [DESIGN.hpp](/home/naen/Projects/liquid-glass-engine/compositor/DESIGN.hpp) C++20. Compile every translation unit that includes Hyprland headers as **C++23** with matching GCC, libstdc++ and dependency flags. C++20 fails on this installation's `std::expected` and `std::print`. The [pkg-config file](/usr/share/pkgconfig/hyprland.pc) supplies headers and dependencies. It does not provide a stable `libhyprland`. Use `pkg-config lua` only after confirming that its major/minor matches the host's Lua 5.5.

### Loader sequence

1. Build a versioned artifact against the current executable and headers. A session launcher or build selector may export `LUMEN_GLASS_PLUGIN` as an absolute path only for an exact matching executable build ID, header hash, API version, dependencies and compiler ABI. Otherwise leave it unset. Never overwrite a mapped shared object. A same-version distro rebuild can require a new adapter.
2. Export `APICALL EXPORT std::string PLUGIN_API_VERSION()` returning `HYPRLAND_API_VERSION`. At the start of `APICALL EXPORT PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE h)` compare the **strings** returned by `__hyprland_api_get_hash()` and `__hyprland_api_get_client_hash()`. Check the running ELF build ID as well. [The hash helper](/usr/include/hyprland/src/plugins/PluginAPI.hpp:394) includes the commit and strips dependency patch versions. It cannot catch every binary difference. Reject mismatches before touching renderer objects. Keep static constructors inert.
3. Validate the four exact signatures, GLES capabilities, plugin conflicts and schema version. Roll back partial initialization before throwing `std::runtime_error` on failure. [The loader](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/plugins/PluginSystem.cpp#L67-L184) catches initialization exceptions and can eject without calling `PLUGIN_EXIT`. Do no blocking compositor IPC or compilation during init.
4. Register `configure`, `ready` and `stats` using [HyprlandAPI::addLuaFunction](/usr/include/hyprland/src/plugins/PluginAPI.hpp:359) under `lumen_glass`. The [namespace validator](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/config/lua/ConfigManager.cpp#L1253-L1278) accepts underscores. Callbacks are `int(lua_State*)`. Parse raw primitive fields, validate budget and option sizes before replacing any state, make repeated configuration idempotent and return `false, reason` on errors. Catch C++ exceptions locally. Avoid Lua long jumps across live C++ RAII objects. Never cache a `lua_State*` across reload. The size/version-checked `ControlV1` table carries fixed-width values and function pointers. Keep C++ containers and virtual interfaces inside one build.
5. On normal `PLUGIN_EXIT` stop new work, remove the global, revoke leases, damage old bounds once, reset listeners, clear queued custom elements at a safe pass boundary, remove hooks, unregister functions and release GL resources with the correct context. Existing Wayland resources can outlive global removal. Keep interface descriptors and inert request handlers in a tiny resident protocol shim until client destruction. Detach all plugin callbacks first. Never unload code with a live vtable, callback or GL cleanup closure still in use. Treat unexpected native faults as process-level risks. Lua cannot contain a compositor crash.

### Guarded configuration example

For a future integration only. [hl.version](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/config/lua/bindings/LuaBindingsToplevel.cpp#L265-L268) returns a version string. [hl.plugin.load](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/config/lua/bindings/LuaBindingsConfigRules.cpp#L547-L564) records a path, and [plugin loading](https://github.com/hyprwm/Hyprland/blob/11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947/src/config/lua/ConfigManager.cpp#L820-L824) occurs later. `pcall` protects Lua lookups and calls. It provides no native ABI or load-success guarantee.

```lua
local ok, requested = pcall(function()
    if hl.version():gsub("^v", "") ~= "0.57.2" then return false end
    local path = os.getenv("LUMEN_GLASS_PLUGIN")
    if not path or path:sub(1, 1) ~= "/" then return false end
    local file = io.open(path, "rb")
    if not file then return false end
    file:close()
    hl.plugin.load(path)
    return true
end)

local function configureGlass()
    local called, ready = pcall(function()
        local api = hl.plugin.lumen_glass
        if not api then return false end
        if api.configure({enabled = true, budgetMiB = 96}) ~= true then return false end
        return api.ready() == true
    end)
    return called and ready
end

if ok and requested then
    pcall(function()
        hl.on("config.reloaded", function() configureGlass() end)
    end)
    configureGlass()
end
```

When dedicating a layer namespace to this engine, scope a future `hl.layer_rule({match={namespace="^lumen-panel$"}, blur=false, blur_popups=false, xray=false})` to that namespace only. Confirm the final applied rules. Avoid loading two glass plugins for the same surface. Never toggle the global blur variant per frame.

**Qt fallback.** Keep the proposed Qt 6 `LiquidGlassSurface` available from startup. Set the shell’s ownership flag from the applied protocol handshake alone. A configuration failure withdraws readiness and revokes outstanding ownership. A missing global, rejected request, disabled configuration, reload, version mismatch or revoked generation selects the Qt overlay with a readable plate. A local Qt lens may refract a real sibling texture. Qt cannot infer other clients' pixels from a transparent window. Use a solid material for reduced transparency, failed shader creation or an unverified contrast path. Disable the Qt glass effect when the matching compositor-owned buffer is submitted. Keep foreground items, input regions and focus unchanged. Registry add/remove and explicit responses drive switching. No polling, shell restarts or permanent capture loop.

### Glass on the bars of other apps

`set_window_rules` puts glass on strips of windows that know nothing of this engine: tab bars and sidebars, never whole windows. A call replaces all rules, an empty table removes them and their hook, and a bad rule returns `false, reason` and changes nothing.

```lua
hl.plugin.lumen_glass.set_window_rules({
    { match = "^(google-chrome|chromium|brave-browser|vivaldi-stable)$", exclude_fullscreen = true,
      regions = { { edge = "top", size = 84, inset = 0, radius = 12, profile = "balanced_optical",
                    mode = "chroma_key", tolerance = 0.085, strength = 0.88 } } },
})
```

`chroma_key` finds the color of the bar in the app's own pixels and exchanges it for glass over the finished window. Text keeps its color, so the glass keeps to a luminance at which that text is readable. `alpha` is for apps that leave their bar transparent themselves, such as Firefox with a `userChrome.css`. Its glass lies below the window: the compositor draws the glass, then the whole window over it, once and untouched, with its native blur off. `tolerance` and `strength` mean nothing there. What the app paints opaque in that strip hides the glass. Sizes are logical pixels and must fit the app: a strip wider than a sidebar also covers the start of the toolbar next to it. Strips on windows too small for them, on surfaces with transformed or external buffers and beyond the budget of the texture pool are left as the app drew them.

### Glass that an application asks for

`lumen_glass_v1` works on the `wl_surface` of an `xdg_toplevel` and of an `xdg_popup` that belongs to one, in either version and with the same requests as on a layer surface. The application leaves its cards transparent and paints everything else opaque. The glass lies below all of the window's surfaces.

```
glass = manager.get_surface(wl_surface)          # the toplevel's or the popup's own, never a subsurface
glass.set_profile(card_id, profile, "")          # optional, for each card, before every replace
glass.replace(serial_hi, serial_lo, phase=1, width, height, cards)
wl_surface.attach / damage / commit              # the buffer that is transparent in those cards
```

| | Behavior on windows and their popups |
|---|---|
| Coordinates | Surface-local, 24.8 fixed point, eight 32-bit words for a card: `id, x, y, w, h, radius, power, style`. `width` and `height` are the size of the surface as committed. Shadow margins that the client draws itself count as surface. |
| When | On the frame that shows the commit. `prepare` is optional. `replace(activate)` before the first buffer is fine, so a window can open with its glass. |
| No glass | `phase=2` with an empty array, for a collapsed sidebar. `activate` without cards is `invalid`. |
| Tone | Bits 0..7 of `style`: `0` follows the palette of the system, `1` (light ink) is dark glass, `2` (dark ink) is light glass. It never flips with the backdrop and `backdrop_tone` is never sent. |
| Edges | A window's glass ends at its rounded corners and has no shadow. Cards may lie flush with radius 0: a corner that such a card has in common with the window gets the radius and the power of the window (`followWindow()`), so that the light on the rim goes around it, and its other corners stay square. Popups are not cut and keep the shadow of their cards. |
| Fullscreen or hidden | No glass and no memory, for the window and its popups. The binding stays active and nothing is sent, so **the client has to paint opaque while its toplevel is fullscreen**. Maximized windows keep their glass. |
| Memory | The shell comes first, then applications, then window rules. A request beyond what the shell leaves is `rejected(over_budget)` and has to be sent again by the client, for example with its next resize. The cards it had before stay. On `rejected` and `revoked` the client repaints its cards opaque. If the shell needs the room later, the cards become opaque plates in their tone until there is room again. No event is sent for that. |
| End | Unmapping, destroying the role or the surface releases everything at once, with `revoked(revoked_surface)` if the object still exists. Then `replace` works again after the next map. |
| Window rules | A window whose toplevel has shown glass this way gets none from `set_window_rules`, not even while its sidebar is collapsed, until it destroys its glass object. |
| Not eligible | X11 windows and subsurfaces: `rejected(unavailable)`. |

`stats()` counts them as `window_surfaces`, and those with plates for want of memory as `window_denied`.

### Rebuild budget

Run this **current header check** from the project root. It needs no generated files.

```sh
printf '#include "compositor/DESIGN.hpp"\n' |
    g++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -x c++ -fsyntax-only -
```

For the future implementation, use this split build pattern. `host.cpp` and `core.cpp` are planned translation units. Cache the host object only while its dependency file, compiler flags, shared interface and host signature match. Put frequently edited kernel and shader data in the core. Keep host-facing code out of that edit cycle.

```sh
pkg-config --exact-version=0.57.2 hyprland || exit 1
mkdir -p build
# Cold host step, repeated on ABI, dependency or shared-interface changes
g++ -std=c++23 -O1 -g0 -fPIC -fvisibility=hidden -fno-gnu-unique -pipe \
    -MD -MF build/host.d $(pkg-config --cflags hyprland lua) \
    -c compositor/host.cpp -o build/host.o

# Warm core edit and relink
g++ -std=c++20 -O2 -g0 -fPIC -fvisibility=hidden -pipe \
    -c compositor/core.cpp -o build/core.o
g++ -shared -Wl,-z,now build/host.o build/core.o \
    $(pkg-config --libs hyprland lua) -o build/lumen-glass.next.so
```

**Measured here** using a temporary compile/link probe with the installed headers, hook type assertions, a Lua callback and the portable decision functions. Two runs of five core-only builds plus relinks measured **0.31–0.80 s** overall, with medians **0.65 s** and **0.40 s**. The separate host object took **7.23 s** and **4.47 s** cold. A monolithic probe with a precompiled header still took **4.90 s** median warm. The under-three-second target is credible for incremental edits with the pinned adapter cached. A full plugin, cold ABI rebuild, shader compilation and reload were not timed. Invalidate stale artifacts on every host change and stay in Qt until a matching build passes verification.

## 7. Acceptance tests before enabling the plugin

Expose per-output counters for native blur conflicts, incoming rectangles, source hits, uncertain damage, D1/D2 draws and pixels, cached finishes, invalid coverage, fallback reasons, live bytes, evictions, scheduled frames and timer arms. Snapshot counters on demand through `stats()`. Debug GPU queries must be asynchronous and read only on subsequent naturally occurring frames. Never schedule a frame to collect telemetry.

| Test | Pass condition |
|---|---|
| Static desktop after settling, then hidden/unmapped for 60 s each | No new engine timers, frame requests, D1/D2 or F draws. No clock/network animation in the static fixture. No dead lease remains after destruction. |
| Foreground clock alone, then a window commits under the same pixel | First case gives zero refills on the verified attribution path. Second case refreshes that island. The clock remains sharp and is drawn once. |
| Two disjoint dirty rectangles straddle the card, one-pixel edit in the gap, then a one-pixel halo hit | Zero refills for misses. Exactly one D1/D2 pair for the touched island on a hit. The same frame repairs its full optical output. |
| Buffer ages 0…5, >8 scattered rectangles, forced full repair, dropped output commit and next successful frame | Compare with a fresh full-scene reference. No stale halos, self-feedback or lost damage across rollback. Age-only repair does not refill a valid cache. |
| Three islands on a full-screen panel, overlapping popover, separate xdg popup, reorder and dim-around | Empty gaps remain pixel-identical, no doubled native blur, no same-plane sampling feedback. Higher planes see lower content. |
| Three-pixel alternating edge stripes on each monitor, odd output sizes, mixed 1×/1.25×/1.5×/2× scaling, rotated and flipped outputs | No foreign edge color, black fringe, clipped corner, integer drift or stale texels. Inspect corners and 1–3 px from every boundary against a clamp-to-edge reference. |
| Delayed fence, merged states, null attach, recreated surface ID, invalid packet, lost shader, out-of-budget allocation, plugin unload and ABI mismatch | No premature ownership, use-after-free or partial publication. The Qt fallback retains legibility, focus and input. |
| Fullscreen suppression, session lock, direct scanout, captures, monitor removal and context loss | Zero draws for excluded routes. No cached protected pixels reused. One clean refill on eligible reveal. |
| A native window and its popup with cards, a rule in `alpha` mode (`tests/e2e/xdg-protocol.sh`, `xdg-protocol-more.sh`) | No pixel differs outside the cards or beyond the corners. A dragged sidebar and its glass agree in every frame. Nothing is left after fullscreen, collapse, dismissal or a killed client. The shell always gets its memory. |
| A client killed before, between and after its requests, a monitor that comes and goes, a lock that dies, the plugin unloaded while windows come back (`tests/e2e/unload.sh`, `lifecycle.sh`, `replay.sh`) | No binding, lease or byte of the pool is left once no glass is, with and without window rules. A panel that changed its cards right before it was gone fades out as glass, not as a plate. |
| Moving background versus native blur and plugin-off baselines | Compare the same scene, brightness, refresh rate, thermal state and AC/battery conditions. Report median and p95 render/GPU time, idle wakeups and power separately. [The passive sampler](/home/naen/Projects/liquid-glass-engine/bench/measure_power.sh) accepts offline `present_ns,glass_gpu_ns,render_ns` data. |

The standalone contract passed GCC and Clang C++20 syntax checks. A C++23 probe checked the four hook types and Lua callbacks against the installed headers. A Lua 5.5 mock exercised 15 guard scenarios. The C++ tests covered fake GPU leases, sparse regions, failed fills and 25,480 size, edge and displacement cases under AddressSanitizer and UBSan. A separate CPU check compared the padded tile against an infinitely edge-extended one-dimensional reference at 76,950 sample positions across both levels. The compositor, Qt handoff, optical output and power tests above require an implementation and a separate test session. No plugin was loaded and no live configuration was changed.
