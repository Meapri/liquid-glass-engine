// Hyprland 0.57.2 adapter. Everything that touches the host lives here.
//
// Zero idle: no polling, and no frame of our own. The only frames this file
// asks for follow an applied card list, a palette, a revocation, a pointer that
// really turned the light on a visible card, glass on its way between light and
// dark, or the half second in which open windows come out of the lock screen.
// It waits for the GPU only in prepare, before a panel's first frame, and for
// the brightness of a new wallpaper. One timer exists. It is armed only while a
// measured backdrop is on its way from the GPU, a new tone waits to be
// confirmed, or a wallpaper changed right after the last look at it.
#include "gl.hpp"
#include "lua_config.hpp"
#include "protocol_shim.h"
#include "reveal.hpp"

// The host's inline globals (g_pHyprRenderer, ...) must resolve to its own
// objects. Under -fvisibility=hidden they would become private null copies.
#pragma GCC visibility push(default)
#include <hyprland/src/Compositor.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/desktop/view/LayerSurface.hpp>
#include <hyprland/src/desktop/view/Popup.hpp>
#include <hyprland/src/desktop/view/WLSurface.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/WindowEffectsController.hpp>
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/layout/LayoutManager.hpp>
#include <hyprland/src/layout/supplementary/DragController.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/managers/eventLoop/EventLoopManager.hpp>
#include <hyprland/src/managers/SessionLockManager.hpp>
#include <hyprland/src/state/MonitorState.hpp>
#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/protocols/LayerShell.hpp>
#include <hyprland/src/protocols/core/Compositor.hpp>
#include <hyprland/src/protocols/core/Subcompositor.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/render/ElementRenderer.hpp>
#include <hyprland/src/render/OpenGL.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/render/gl/GLFramebuffer.hpp>
#include <hyprland/src/render/pass/RectPassElement.hpp>
#include <hyprland/src/render/pass/SurfacePassElement.hpp>
#include <hyprland/src/render/transformer/TransformerList.hpp>
#pragma GCC visibility pop

#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <ranges>
#include <stdexcept>

extern "C" {
extern const unsigned char lumenShimStart[];
extern const unsigned char lumenShimEnd[];
}

namespace lumen::glass {
namespace {

using Render::GL::g_pHyprOpenGL;

HANDLE pluginHandle = nullptr;
const lumen_glass_shim_api* shim = nullptr;

constexpr u64 unknown = 0; // damage producer
// Repaints for a turned light. They change one-pixel highlights only, so no
// glass takes them as new input, not even glass that lies above the card.
constexpr u64 lightOnly = ~u64{0};
// Owner of a readback nobody is mapped for yet, see Host::lookAhead.
constexpr u64 ahead = ~u64{0}, paper = ahead - 1;
// The shim counts its bindings from 1. A window accent has an id beyond all of them, and the content
// of a surface is a producer by its address: where it stands in the pass tells what it can change.
constexpr u64 accentBit = u64{1} << 62, contentBit = u64{1} << 63;
u64 contentOf(const CWLSurfaceResource* surface) { return reinterpret_cast<std::uintptr_t>(surface) | contentBit; }

// ---- conversions ---------------------------------------------------------

void fillRects(const CRegion& region, std::vector<Rect>& out) {
    out.clear();
    region.forEachRect([&](const auto& r) { out.push_back({r.x1, r.y1, r.x2, r.y2}); });
}
CBox box(const Rect& r) {
    return {double(r.x0), double(r.y0), double(r.x1 - r.x0), double(r.y1 - r.y0)};
}
CRegion rim(const FinishBlock& block, const Rect& paint) {
    CRegion out;
    for (const auto& r : rimRegion(block, paint))
        if (!r.empty())
            out.add(box(r));
    return out;
}
Rect outward(const CBox& b) {
    constexpr double limit = maxExtent * 2.0;
    const auto i = [limit](double v) { return static_cast<i32>(std::clamp(v, -limit, limit)); };
    return {i(std::floor(b.x)), i(std::floor(b.y)), i(std::ceil(b.x + b.w)), i(std::ceil(b.y + b.h))};
}
Rect monitorRect(const PHLMONITOR& m) {
    return {0, 0, static_cast<i32>(m->m_transformedSize.x), static_cast<i32>(m->m_transformedSize.y)};
}
double milliseconds() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
u64 mix(u64 h, u64 v) { return (h ^ (v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2))) * 0xff51afd7ed558ccdULL; }

// ---- state ---------------------------------------------------------------

struct Scene { // immutable once applied, queued draws share it
    std::vector<Card> cards;
    std::vector<Profile> profiles;
    u64 palette{}, serial{};
    i32 width{}, height{};
};

struct BlockKey {
    Lens lens;
    Rect paint, tile;
    View view;
    std::optional<float> darkMix;
    bool paletteLight{true};
    std::optional<WindowShape> shape;
    bool valid{};
    bool operator==(const BlockKey&) const = default;
};

struct CardState {
    CacheEntry entry;
    FinishBlock shown;
    BlockKey blockKey;
    Rect paint;
    Lens lens;   // as last planned
    u64 frame{}; // last frame it was planned in
    std::optional<Direction> light; // none until it is first planned
    bool turning{};                 // its repaint for a new light is on the way
    std::optional<float> luma;      // of the backdrop its pyramid holds
    bool visible{};                 // in the last frame
    bool refused{};                 // it had no room there: a plate stands for it
};

struct Binding {
    u64 id{};
    u32 version{}; // of the client's object
    WP<CWLSurfaceResource> surface;
    std::vector<CHyprSignalListener> listeners;
    // set_profile sideband of the next replace
    std::vector<ProfileBinding> profiles;
    std::optional<std::string> revision;
    bool badSideband{};
    // Replacement written by the client, waiting for wl_surface.commit.
    struct Staged {
        u64 marker{}, serial{};
        Phase phase{};
    };
    std::optional<Staged> pending;
    // Every queued surface state in order, with the replacement it carries.
    struct Queued {
        WP<SSurfaceState> state;
        std::optional<Staged> staged;
    };
    std::deque<Queued> queue;
    std::shared_ptr<const Scene> scene;
    std::map<std::pair<MONITORID, u32>, CardState> cards;
    AdaptiveTone tone; // active together with the scene, if it adapts at all
    std::optional<AdaptiveTone::Known> told; // without a scene: what the client believes of the next one
    u64 claim{}; // bytes its cards were promised, see Host::budget. Only the shell gets a promise
    // It showed glass in a window or a popup of one: a guest. Its application chooses light or dark by the ink of its
    // cards, the shell comes before it, and no window rule touches the window again.
    bool guest{};
    CHyprSignalListener orphaned; // the window or popup is gone and the wl_surface is not
    u64 elsewhere{}; // last frame that drew its window through a transformer, which plans nothing
    [[nodiscard]] bool denied() const { return std::ranges::any_of(cards, [](const auto& kv) { return kv.second.refused; }); }
};

// Glass on parts of a window whose application knows nothing of it. Its glass is kept finished in textures
// of their own, so whatever the window draws on it costs one pass and no optics.
struct Accent {
    enum class Stale : unsigned char { none, rim, all };
    struct Glass {
        AccentGlass texture;
        Stale stale{Stale::all};
        bool ready{};
    };
    Binding b; // with its cards, its tone and its damage, but no client behind it
    PHLWINDOWREF window;
    const WindowRule* rule{}; // one of Host::rules
    std::map<std::pair<MONITORID, u32>, Glass> glass;
    bool probe{true};  // the color of the bar has to be measured (again)
    bool blind{};      // and cannot be
    bool denied{};     // no room for it in the last frame
};

struct Output {
    PHLMONITORREF monitor;
    const Monitor::CDamageRing* ring{};
    u64 epoch{};
    Vector2D size;
    float scale{};
    int transform{};
    using Journal = std::vector<std::pair<u64, CRegion>>;
    Journal current, sealed; // since the last transaction, and not yet consumed
    std::deque<CRegion> extras;    // repaints we added, for older swapchain buffers
    std::deque<CRegion> snapshots; // degraded mode: what the last frames explained
    void record(u64 producer, const CRegion& region) { add(current, producer, region); }
    static void add(Journal& j, u64 producer, const CRegion& region) {
        const auto it = std::ranges::find(j, producer, &Journal::value_type::first);
        if (it == j.end())
            j.emplace_back(producer, region);
        else
            it->second.add(region);
    }
    void seal() {
        for (auto& [producer, region] : current)
            add(sealed, producer, region);
        current.clear();
    }
};

struct Item { // one queued pass element
    const void* id{};
    Rect bounds;
    CRegion opaque;
    float alpha{1.0F};
    bool blur{};
};

struct Plane {
    u64 binding{}, frame{};
    std::size_t order{}; // elements queued below it
    std::shared_ptr<const Scene> scene;
    std::vector<Island> islands;
    std::vector<FinishBlock> blocks;
    std::vector<BlockKey> blockKeys;
    std::vector<View> views;
    MONITORID monitor{};
    bool plate{};    // colors the optics cannot handle
    bool exposed{};  // a fill needs pixels that something above would cull
    std::optional<float> darkMix; // none: static glass, by the committed ink
    bool fading{};   // drawn between light and dark, or short of where it is going
    // Of a window accent: what is queued below the glass, which lies over the surface that carries the bar.
    std::size_t above{};
    const Render::CRenderPass* pass{};
    const CWLSurfaceResource* bar{};
    std::optional<CSurfacePassElement::SRenderData> carrier; // as that surface was queued
    std::vector<WindowRegion> regions;
    // Of a window or a popup of one.
    enum class Grant : unsigned char { unseen, granted, refused };
    bool window{};
    std::vector<Grant> grants;        // for each of its cards, see Host::grant
    std::optional<WindowShape> shape; // glass below a window ends at its corners
    CBox clip;                        // the host cuts the picture of the window here, empty: nowhere
    CSurfacePassElement* muted{}; // had its native blur taken away. It lives until the pass has drawn

    // Only a chroma-keyed accent lies on its window.
    [[nodiscard]] bool below(std::size_t i) const { return regions.empty() || regions[i].mode == AccentMode::alpha; }
};

// Draws one window with its border, shadow and corners as a single picture,
// smaller and nearer to the middle of the screen. The window itself keeps its
// place and size: Hyprland would crop a smaller one, not shrink it, and its
// application hears nothing of this.
class Growing final : public Render::IWindowTransformer {
  public:
    double scale{reveal::smallest};
    Vector2D towards; // from its center to the middle of the screen
    std::size_t before{}; // windows in front of it
    bool done{};

    // Boxes come relative to a monitor or to the layout, so only their own center counts.
    [[nodiscard]] CBox apply(const CBox& b) const {
        const Vector2D center = b.middle() + towards * (1.0 - scale), size = b.size() * scale;
        return {center - size / 2.0, size};
    }
    bool active() const override { return !done; }
    CBox transformedExtents(const CBox& current) const override { return apply(current); }
    Render::SWindowTransformBuffer transform(Render::CRenderContext&, const Render::SWindowTransformBuffer&,
                                             const Render::SWindowTransformContext&) override;
};

// One monitor on its way out of the lock, or into it. Its windows fade as one
// picture, never one by one: a window that is half there would show the window
// behind it.
struct Reveal {
    struct Backdrop {
        SP<Render::IFramebuffer> picture; // the screen before its first window, for the time of one frame
        double over{};                    // how much of it still lies over the windows
        bool layered{};                   // what comes on top goes out of focus: until Defocus it is drawn on a layer, and `picture` is the screen itself
        bool first{true};                 // no other such pass of this frame below it, as for a special workspace
    };
    PHLMONITORREF monitor;
    bool leaving{};                // into the lock
    PHLLSREF curtain;              // os-lock's picture above everything, if it left one
    CHyprSignalListener lifting;   // until its first commit after the lock, which begins to clear it
    bool lifted{};
    bool rehearsed{};
    bool resting{}; // the first frame draws the windows where they will end up
    std::optional<Time::steady_tp> began;
    std::vector<PHLWINDOWREF> windows;
    double out{}; // how far the outermost of them reaches
    reveal::Pose pose{reveal::pose(0.0, 0.0)};
    bool stacking{}; // Hyprland is queueing this monitor's windows
    std::shared_ptr<Backdrop> backdrop;
    std::shared_ptr<Backdrop> behind; // the first of this frame, on a way into the lock: what stays in focus
    // The first frame is still behind the curtain. All of it is drawn, so that its buffers are there when it counts.
    [[nodiscard]] bool drawn() const { return pose.alpha > 0.0 || !rehearsed; }
    [[nodiscard]] bool moving() const { return began && (!leaving || pose.alpha > 0.0); }
};

// What lies behind everything on one monitor, and the shade over it. It is looked at when it is new, not all the time.
struct Wallpaper {
    static constexpr double pause = 1000; // at least that long from one look to the next, ms
    PHLLSREF layer;
    PHLMONITORREF monitor;
    CHyprSignalListener drawn;
    bool stale{true};
    double seen{-1e300}; // when it was looked at, ms
    std::optional<float> brightness;
    float shade{};
};
constexpr char curtainName[] = "os-lock-curtain";

struct Counts {
    u64 frames{}, framesRequested{}, hits{}, misses{}, unknownDamage{}, ownDamage{}, frameMarkers{}, plainCommits{},
        coverageFailures{}, fillFailures{}, lightEvents{}, lightTurns{}, blurSuppressed{}, replays{}, prepared{}, activated{}, rejected{}, revoked{},
        adaptiveFlips{}, wakeups{}, lookedAhead{}, shades{}, defocused{}, undefocused{};
};

class Host {
  public:
    PaletteBook palettes;
    GlesPipeline gl{palettes, [](u32 fbo) noexcept {
                        if (g_pHyprOpenGL)
                            g_pHyprOpenGL->onFramebufferDeleted(fbo);
                    }};
    Registry registry;
    std::unordered_map<u64, std::unique_ptr<Binding>> bindings;
    std::unordered_map<const CWLSurfaceResource*, Binding*> bySurface; // active scenes only
    std::vector<std::unique_ptr<Output>> outputs;
    std::vector<CHyprSignalListener> listeners;
    CHyprSignalListener pointer;     // connected while a card is active
    std::optional<Vector2D> cursor;  // global, since it first moved over glass
    std::vector<std::unique_ptr<Reveal>> reveals; // empty but for the moment around a lock
    bool locking{}; // somebody locks an open session, and the lock does not cover it yet
    bool relocking{}; // the session was locked before, and the new lock does not cover it yet
    bool bare{};      // the frame of a relock has nothing below it yet
    Counts counts;
    bool enabled{}, strict{}, attribution{true}, adaptive{true}, shading{true};
    double tint{standardTint}; // of all glass, see resolveGlass()
    std::vector<std::unique_ptr<Wallpaper>> wallpapers;
    std::vector<LumaRead::Cell> paperCells; // the parts of the one looked at last
    bool veiling{}; // the shade is being queued
    SP<CEventLoopTimer> timer; // made with the first readback

    struct {
        bool open{};
        u64 id{};
        PHLMONITORREF monitor;
        std::vector<Item> items;
        std::vector<std::shared_ptr<Plane>> planes;
    } frame;

    // Reused per-frame scratch buffers to avoid heap allocations on hot paths.
    struct {
        std::vector<Rect> belowRects;
        std::vector<Rect> repairRects;
        std::vector<Rect> hiddenRects;
        std::vector<Rect> damageRects;
        std::vector<Rect> clippedRects;
        std::vector<std::pair<std::size_t, CRegion>> changedGlass;
        std::vector<Rect> coverRects;
    } scratch;

    // Window accents. All of this is empty without rules.
    WindowRules rules;
    bool accenting{}; // there are rules, and the glass is on
    std::unordered_map<const Desktop::View::CWindow*, std::unique_ptr<Accent>> accents;
    std::unordered_map<const Desktop::View::CWindow*, std::pair<PHLWINDOWREF, const WindowRule*>> verdicts;
    std::shared_ptr<Plane> laying; // waits for the surface that carries its bar

    // While it lives, damage goes to it instead of a journal, until it is known whose that is. It names the rings and not
    // the outputs: what runs meanwhile may take the last glass away, and the outputs with it.
    class Recording {
      public:
        explicit Recording(Host& host) : host_(host), outer_(std::exchange(host.recording, this)) {}
        ~Recording() { host_.recording = outer_; }
        Recording(const Recording&) = delete;
        Recording& operator=(const Recording&) = delete;
        void push(const Monitor::CDamageRing* ring, const CRegion& region) {
            if (count_ < few_.size())
                few_[count_++] = {ring, region};
            else
                more_.emplace_back(ring, region);
        }
        void attribute(u64 producer) const {
            const auto record = [&](const auto& taken) {
                if (auto* const output = host_.find(taken.first))
                    output->record(producer, taken.second);
            };
            std::ranges::for_each(few_ | std::views::take(count_), record);
            std::ranges::for_each(more_, record);
        }

      private:
        using Taken = std::pair<const Monitor::CDamageRing*, CRegion>;
        Host& host_;
        Recording* outer_;
        std::array<Taken, 2> few_; // no allocation for these
        std::size_t count_{};
        std::vector<Taken> more_;
    };
    Recording* recording{};

    [[nodiscard]] bool journaling() const { return !bySurface.empty() || accenting; }
    // Any glass at all. Rules alone are none, as long as no window matches one.
    [[nodiscard]] bool glazed() const { return !bySurface.empty() || !accents.empty(); }
    void trim(); // with the last glass
    Binding* find(u64 id) const;
    Accent* accentOf(u64 id) const;
    template <class Fn>
    void each(Fn&& fn) { // everything that shows glass
        for (const auto& [surface, b] : bySurface)
            fn(*b);
        for (const auto& [window, a] : accents)
            fn(a->b);
    }
    Output& output(const PHLMONITOR&);
    Output* find(const Monitor::CDamageRing*);
    void refresh(Output&);

    // protocol
    void created(u64, wl_resource*, u32 version);
    void destroyed(u64);
    void setProfile(u64, u32 card, u32 profile, const char* palette);
    void replace(u64, u64 serial, u32 phase, i32 width, i32 height, const void* cards, std::size_t bytes);
    void reject(const Binding&, u64 serial, Result);

    // surface state
    void queued(Binding&, WP<SSurfaceState>);
    void committed(Binding&);
    void apply(Binding&, const Binding::Staged&);
    void clear(Binding&, std::optional<u32> revokeReason);
    PHLLS layerOf(const Binding&) const;
    // Where a surface with glass stands. Neither layer nor window: it has no role that could show any.
    struct Place {
        PHLLS layer;
        PHLWINDOW window; // its own, or the one its popup belongs to
        SP<Desktop::View::CPopup> popup;
        PHLMONITOR monitor;
    };
    Place placeOf(const Binding&) const;
    bool eligible(const Binding&) const;
    Result budget(Binding&, const std::vector<Card>&, const std::vector<ProfileBinding>&);

    // glass of applications
    Binding* guestOf(const CSurfacePassElement::SRenderData&) const;
    bool speaks(const PHLWINDOW&) const; // the application places its glass itself
    static bool concealed(const PHLWINDOW&);
    void conceal(const PHLWINDOW&);
    static u64 held(const Binding&, std::optional<MONITORID> except = {}); // bytes of its pyramids
    void followContent();

    // damage and frames
    void damage(const PHLMONITOR&, u64 producer, const CRegion&);
    void damageCards(Binding&);
    void pointerMoved(const Vector2D&);
    void followPointer(); // or stop, with the last card
    Direction lightFor(const PHLMONITOR&, const Lens&, Direction last) const;

    // backdrop tone
    void adapt(Binding&); // follows the scene, or stops
    ToneSets sets;
    const Binding* leaderOf(const Binding&) const;
    ToneHome homeOf(const Binding&) const; // where its backdrop does not decide
    void setToneSets(ToneSets&&);
    ClearLayers clearLayers;
    void setClearLayers(ClearLayers&&);
    double tintFor(const Binding&) const noexcept;
    void setGlassTint(double);
    void changed(Binding&, AdaptiveTone::Change);
    void collect(u64 patience = 0);
    std::optional<float> lookAhead(const Binding&, const std::vector<Card>&, const std::vector<ProfileBinding>&);
    std::vector<LumaRead::Cell> aheadCells; // its answer
    std::vector<MONITORID> furnished; // monitors whose last picture had a wallpaper, all of it, or a window
    void rearm();
    void wake();
    void setAdaptive(bool);

    // the shade over the wallpaper
    void setShading(bool);
    void look(Wallpaper&);
    void shade(const Event::SRenderStageEvent&);

    void stage(const Event::SRenderStageEvent&);
    void begin(Render::CRenderContext&, const PHLMONITOR&);
    void lastMoment(Render::CRenderContext&);
    std::shared_ptr<Plane> plane(Binding&, CSurfacePassElement&, bool live);
    void draw(Render::CRenderContext&, Plane&);

    // window accents
    Result setWindowRules(WindowRules&&);
    bool followRules();
    const WindowRule* ruleFor(const PHLWINDOW&);
    std::shared_ptr<Plane> accentPlane(CSurfacePassElement& first, const Render::CRenderPass*, bool live);
    void overlay(Render::CRenderContext&, Plane&);
    u64 accentBytes() const;
    void grant(MONITORID);
    void release(Accent&, std::optional<MONITORID> only = {}); // the context is current
    void drop(const Desktop::View::CWindow*);
    void dropAccents();

    // windows after an unlock
    void locked();
    void unlocked();
    void leave(const PHLMONITOR&);
    void gather(const PHLMONITOR&, bool leaving);
    bool harmless(IPassElement&) const;
    Reveal* revealOn(const PHLMONITOR&) const;
    void advance(Reveal&, const PHLMONITOR&);
    void grow(Reveal&);
    bool unblurred(const PHLWINDOW&) const;
    void settle(Reveal&);
    void settleAll();
    void stack(const Event::SRenderStageEvent&);
    bool seen(IPassElement&) const;
    UP<IPassElement> defocus(IPassElement&) const;
    void refocus(const Event::SRenderStageEvent&) const;

    // control
    Result configure(const OptionsV1&);
    Result setPalette(Palette&&);
    void stats(Stats&);
    void forget(const PHLMONITOR&); // it is gone, or off
    void forgetClosed();            // windows
    void shutdown();
};

std::unique_ptr<Host> host;

// ---- pass element --------------------------------------------------------

constexpr char underlayName[] = "LumenGlassUnderlay";
constexpr char overlayName[] = "LumenGlassWindowAccent";
constexpr char fadeName[] = "LumenGlassFade";
constexpr char defocusName[] = "LumenGlassDefocus";

// Fills and finishes one plane right before its foreground surface draws.
class Underlay final : public IPassElement {
  public:
    explicit Underlay(std::shared_ptr<Plane> plane) : plane_(std::move(plane)) {}
    std::vector<UP<IPassElement>> draw(Render::CRenderContext& ctx) override {
        if (host)
            host->draw(ctx, *plane_);
        return {};
    }
    bool needsLiveBlur(Render::CRenderContext&) override { return false; }
    bool needsPrecomputeBlur(Render::CRenderContext&) override { return false; }
    const char* passName() override { return underlayName; }
    ePassElementType type() override { return EK_CUSTOM; }
    bool disableSimplification(Render::CRenderContext&) override { return plane_->exposed; }

  private:
    std::shared_ptr<Plane> plane_;
};

// Lays the glass of a window accent over the bar right after the window has drawn it, and nowhere else.
class WindowAccentOverlay final : public IPassElement {
  public:
    WindowAccentOverlay(std::shared_ptr<Plane> plane, double scale) : plane_(std::move(plane)) {
        CRegion all;
        for (const auto& island : plane_->islands)
            all.add(box(island.paint));
        bounds_ = all.getExtents().scale(1.0 / scale);
    }
    std::vector<UP<IPassElement>> draw(Render::CRenderContext& ctx) override {
        if (host)
            host->overlay(ctx, *plane_);
        return {};
    }
    bool needsLiveBlur(Render::CRenderContext&) override { return false; }
    bool needsPrecomputeBlur(Render::CRenderContext&) override { return false; }
    const char* passName() override { return overlayName; }
    ePassElementType type() override { return EK_CUSTOM; }
    std::optional<CBox> boundingBox(Render::CRenderContext&) override { return bounds_; }

  private:
    std::shared_ptr<Plane> plane_;
    CBox bounds_;
};

// What is being drawn to, for our own GL. All of it that is drawn in this frame.
struct Drawn : Target {
    std::vector<Rect> rects;
};
std::unique_ptr<Drawn> targetOf(Render::CRenderContext& ctx) {
    auto* const fb = ctx.m_data.currentFB ? dynamic_cast<Render::GL::CGLFramebuffer*>(ctx.m_data.currentFB.get()) : nullptr;
    const auto texture = fb ? fb->getTexture() : nullptr;
    if (!texture || ctx.m_data.damage.empty())
        return nullptr;
    auto out = std::make_unique<Drawn>();
    fillRects(ctx.m_data.damage, out->rects);
    static_cast<Target&>(*out) = {fb->getFBID(), texture->m_texID, static_cast<i32>(fb->m_size.x), static_cast<i32>(fb->m_size.y), out->rects, out->rects};
    return out;
}

// From here on everything is drawn on a picture of the screen with an alpha of its own, until backOn(). The screen's may
// have two bits, or none. Hyprland draws to m_data.currentFB and to nothing else before the end of the frame.
bool ontoLayer(Render::CRenderContext& ctx) {
    const auto screen = ctx.m_data.currentFB;
    const auto m = ctx.m_data.pMonitor.lock();
    if (!host || !m)
        return false;
    const auto format = screen->m_drmFormat;
    const bool eight = format == DRM_FORMAT_XRGB8888 || format == DRM_FORMAT_XBGR8888 || format == DRM_FORMAT_ARGB8888 || format == DRM_FORMAT_ABGR8888;
    const auto layer = m->resources()->getUnusedWorkBuffer(eight ? DRM_FORMAT_ARGB8888 : DRM_FORMAT_ABGR16161616F, screen->imageDescription());
    if (!layer || !layer->getTexture() || layer->m_size != screen->m_size)
        return false;
    g_pHyprRenderer->bindFB(ctx, layer);
    if (const auto target = targetOf(ctx)) {
        StateGuard guard;
        if (host->gl.layer(*target, screen->getTexture()->m_texID) == Result::ok)
            return true;
    }
    g_pHyprRenderer->bindFB(ctx, screen);
    return false;
}

// Ends it. Whatever comes of the rest, the screen is what is drawn to again.
void backOn(Render::CRenderContext& ctx, const SP<Render::IFramebuffer>& screen, float sigma) {
    const auto layer = ctx.m_data.currentFB;
    g_pHyprRenderer->bindFB(ctx, screen);
    const auto target = targetOf(ctx);
    if (!host || !target || !layer || !layer->getTexture())
        return;
    StateGuard guard;
    const bool done = host->gl.defocus(*target, layer->getTexture()->m_texID, sigma) == Result::ok;
    ++(done && sigma > 0.0F ? host->counts.defocused : host->counts.undefocused);
    host->counts.fillFailures += !done;
}

// Stands below and above all windows of a monitor. Below, it keeps the screen as
// it is. Above, it lays that over the windows, which are drawn as they will stay:
// together a cross-fade from the bare screen to the finished one, in which
// nothing shines through that will not do so in the end.
class Fade final : public IPassElement {
  public:
    Fade(std::shared_ptr<Reveal::Backdrop> backdrop, bool above) : backdrop_(std::move(backdrop)), above_(above) {}
    std::vector<UP<IPassElement>> draw(Render::CRenderContext& ctx) override {
        above_ ? lay(ctx) : keep(ctx);
        return {};
    }
    bool needsLiveBlur(Render::CRenderContext&) override { return false; }
    bool needsPrecomputeBlur(Render::CRenderContext&) override { return false; }
    const char* passName() override { return fadeName; }
    ePassElementType type() override { return EK_CUSTOM; }
    bool undiscardable(Render::CRenderContext&) override { return true; }
    bool disableSimplification(Render::CRenderContext&) override { return true; } // what a window covers is needed too

  private:
    std::shared_ptr<Reveal::Backdrop> backdrop_;
    bool above_;

    void keep(Render::CRenderContext& ctx) const {
        const auto from = ctx.m_data.currentFB;
        if (!from || !from->getTexture() || ctx.m_data.damage.empty())
            return;
        if (backdrop_->layered && backdrop_->first) {
            if (ontoLayer(ctx)) {
                backdrop_->picture = from;
                return;
            }
            backdrop_->layered = false; // they only fade
            if (host)
                ++host->counts.undefocused;
        }
        const auto picture = g_pHyprRenderer->getWorkBuffer(ctx);
        if (!picture)
            return; // then the windows are simply there
        const bool blended = g_pHyprOpenGL->blendEnabled();
        {
            Render::GL::CFramebufferBindingGuard bindings{g_pHyprRenderer->glBackend()};
            const auto state = ctx.saveDrawState();
            g_pHyprRenderer->bindFB(ctx, picture);
            ctx.m_data.renderModif = {};
            ctx.m_data.clipBox = {};
            ctx.m_data.useNearestNeighbor = true;
            g_pHyprOpenGL->blend(false);
            g_pHyprOpenGL->renderOffToMain(ctx, from);
        }
        g_pHyprOpenGL->blend(blended);
        backdrop_->picture = picture;
    }

    void lay(Render::CRenderContext& ctx) const {
        const auto picture = backdrop_->picture;
        if (!backdrop_->layered || !backdrop_->first)
            backdrop_->picture = nullptr;
        if (!picture || ctx.m_data.damage.empty())
            return;
        if (backdrop_->layered)
            if (const auto target = targetOf(ctx)) {
                StateGuard guard;
                if (host && host->gl.fade(*target, picture->getTexture()->m_texID, static_cast<float>(backdrop_->over), backdrop_->first) == Result::ok)
                    return;
            }
        const auto state = ctx.saveDrawState();
        ctx.m_data.renderModif = {};
        ctx.m_data.clipBox = {};
        ctx.m_data.useNearestNeighbor = true;
        ctx.m_data.currentWindow.reset();
        ctx.m_data.surface.reset();
        Render::GL::CHyprOpenGLImpl::STextureRenderData how;
        how.damage = &ctx.m_data.damage;
        how.a = static_cast<float>(backdrop_->over);
        how.allowDim = false;
        g_pHyprOpenGL->renderTexture(ctx, picture->getTexture(), CBox{{}, ctx.m_data.pMonitor->m_transformedSize}, how);
    }
};

// Right below os-lock's cover, or at the end of a frame that has none: the windows and the bar out of focus on their way
// back. The wallpaper stays as it is. It is the lock screen's, too, and going out of focus and back again it would only waver.
class Defocus final : public IPassElement {
  public:
    Defocus(std::shared_ptr<Reveal::Backdrop> behind, float sigma) : behind_(std::move(behind)), sigma_(sigma) {}
    std::vector<UP<IPassElement>> draw(Render::CRenderContext& ctx) override {
        if (const auto screen = std::exchange(behind_->picture, nullptr); screen && behind_->layered)
            backOn(ctx, screen, sigma_);
        return {};
    }
    bool needsLiveBlur(Render::CRenderContext&) override { return false; }
    bool needsPrecomputeBlur(Render::CRenderContext&) override { return false; }
    const char* passName() override { return defocusName; }
    ePassElementType type() override { return EK_CUSTOM; }
    bool undiscardable(Render::CRenderContext&) override { return true; }
    bool disableSimplification(Render::CRenderContext&) override { return true; }

  private:
    std::shared_ptr<Reveal::Backdrop> behind_;
    float sigma_;
};

bool lockSettled();

// ---- hooks ---------------------------------------------------------------

namespace hooks {

using AddFn = void (*)(Render::CRenderPass*, UP<IPassElement>&&);
using CommitFn = void (*)(Desktop::View::CLayerSurface*);
using DamageFn = bool (*)(Monitor::CDamageRing*, const CRegion&);
using BeginFn = Monitor::CDamageRing::CTransaction (*)(Monitor::CDamageRing*);
using ContentFn = void (*)(Render::IHyprRenderer*, SP<CWLSurfaceResource>, double, double, double);

struct Hook {
    const char* symbol;
    CFunctionHook* hook{};
    void* address{};
    template <class F>
    [[nodiscard]] F original() const { return reinterpret_cast<F>(hook->m_original); }
};
Hook add{"_ZN6Render11CRenderPass3addEON9Hyprutils6Memory14CUniquePointerI12IPassElementEE"};
Hook commit{"_ZN7Desktop4View13CLayerSurface8onCommitEv"};
Hook damage{"_ZN7Monitor11CDamageRing6damageERKN9Hyprutils4Math7CRegionE"};
Hook transaction{"_ZN7Monitor11CDamageRing16beginTransactionEv"};
Hook content{"_ZN6Render13IHyprRenderer13damageSurfaceEN9Hyprutils6Memory14CSharedPointerI18CWLSurfaceResourceEEddd"}; // only with glass on windows
u64 selfTest = 0;

void hkAdd(Render::CRenderPass* pass, UP<IPassElement>&& element) {
    const auto original = add.original<AddFn>();
    ++selfTest;
    if (host && host->relocking && element && pass == &g_pHyprRenderer->context().m_pass) {
        if (std::exchange(host->bare, false)) {
            CRectPassElement::SRectData black;
            black.box = {{}, g_pHyprRenderer->context().m_data.pMonitor->m_transformedSize};
            black.color = CHyprColor(0, 0, 0, 1);
            UP<IPassElement> ground = makeUnique<CRectPassElement>(black);
            original(pass, std::move(ground));
        }
        if (!host->harmless(*element))
            return;
    }
    if (host && !host->reveals.empty() && element && pass == &g_pHyprRenderer->context().m_pass) {
        if (!host->seen(*element))
            return;
        if (UP<IPassElement> lens = host->defocus(*element))
            original(pass, std::move(lens));
    }
    if (!host || !host->journaling() || !element) {
        original(pass, std::move(element));
        return;
    }
    auto& ctx = g_pHyprRenderer->context();
    const bool live = host->frame.open && pass == &ctx.m_pass;
    if (element->type() == EK_RECT && !std::strcmp(element->passName(), "CRectPassElement")) { // blur for a window whose picture is too small, as while it grows
        auto& rect = static_cast<CRectPassElement*>(element.get())->m_data;
        const auto w = rect.blur ? rect.blurOwner.lock() : nullptr;
        CSurfacePassElement::SRenderData owner;
        owner.pWindow = w;
        if (w && !Host::concealed(w) && host->guestOf(owner))
            rect.blur = false;
    }
    auto* surface = element->type() == EK_SURFACE && !std::strcmp(element->passName(), "CSurfacePassElement")
        ? static_cast<CSurfacePassElement*>(element.get())
        : nullptr;
    if (surface && surface->m_data.pLS) {
        auto& data = surface->m_data;
        // Root and subsurfaces share the owner's switch, popups have their own.
        const auto root = data.popup ? data.surface : data.pLS->wlSurface()->resource();
        const auto it = root ? host->bySurface.find(root.get()) : host->bySurface.end();
        if (it != host->bySurface.end() && it->second->scene) {
            host->counts.blurSuppressed += data.blur;
            data.blur = false; // only this element, not the layer or its rules
            data.discardMode &= static_cast<uint8_t>(~DISCARD_ALPHA);
            data.discardOpacity = 0.F;
            if (data.surface == root)
                if (auto plane = host->plane(*it->second, *surface, live)) {
                    UP<IPassElement> underlay = makeUnique<Underlay>(plane);
                    original(pass, std::move(underlay));
                    if (live)
                        host->frame.planes.push_back(std::move(plane));
                }
        }
    }
    if (surface && !surface->m_data.pLS)
        if (auto* const guest = host->guestOf(surface->m_data)) {
            auto& data = surface->m_data;
            const auto w = host->placeOf(*guest).window;
            if (w && !Host::concealed(w)) {
                host->counts.blurSuppressed += data.blur;
                data.blur = false;
                data.discardMode &= static_cast<uint8_t>(~DISCARD_ALPHA);
                data.discardOpacity = 0.F;
                std::shared_ptr<Plane> plane;
                if (data.popup)
                    plane = data.surface == guest->surface ? host->plane(*guest, *surface, live) : nullptr;
                else if (data.surfaceCounter == 0) { // below whatever the window lays under its own surface
                    auto root = data;
                    root.surface = guest->surface.lock();
                    root.texture = root.surface->m_current.texture;
                    root.localPos = {};
                    root.mainSurface = true;
                    CSurfacePassElement main{root};
                    plane = host->plane(*guest, main, live);
                }
                if (plane) {
                    UP<IPassElement> underlay = makeUnique<Underlay>(plane);
                    original(pass, std::move(underlay));
                    if (live)
                        host->frame.planes.push_back(std::move(plane));
                }
            }
        }
    std::shared_ptr<Plane> over; // the glass that belongs right on top of this element
    if (surface && host->accenting && surface->m_data.pWindow && !surface->m_data.popup) {
        auto& data = surface->m_data;
        if (data.surfaceCounter == 0) {
            host->laying = host->accentPlane(*surface, pass, live);
            if (const auto& p = host->laying) {
                const bool below = std::ranges::contains(p->regions, AccentMode::alpha, &WindowRegion::mode);
                if (below && data.blur) { // it would cover the glass
                    ++host->counts.blurSuppressed;
                    data.blur = false;
                    p->muted = live ? surface : nullptr;
                }
                if (live || below) {
                    UP<IPassElement> underlay = makeUnique<Underlay>(p);
                    original(pass, std::move(underlay));
                }
                if (live)
                    host->frame.planes.push_back(p);
                if (!p->bar)
                    host->laying.reset();
            }
        }
        if (host->laying && host->laying->pass == pass && host->laying->bar == data.surface.get()) {
            over = std::exchange(host->laying, nullptr);
            over->carrier = data;
        }
    }
    const double pixels = over ? over->carrier->pMonitor->m_scale : 1.0;
    if (live) {
        Item item;
        if (surface) {
            item.id = surface->m_data.surface.get();
            item.alpha = surface->m_data.alpha * surface->m_data.fadeAlpha;
        }
        const auto monitor = host->frame.monitor.lock();
        const float scale = monitor->m_scale;
        const auto bounds = element->boundingBox(ctx);
        item.bounds = bounds ? outward(bounds->copy().scale(scale)) : monitorRect(monitor);
        item.blur = element->needsLiveBlur(ctx) || element->needsPrecomputeBlur(ctx);
        if (!host->frame.planes.empty()) // matters only above a plane
            element->opaqueRegion(ctx).forEachRect([&](const auto& r) {
                item.opaque.add(CBox(r.x1, r.y1, r.x2 - r.x1, r.y2 - r.y1).scale(scale).round());
            });
        host->frame.items.push_back(std::move(item));
        if (over)
            over->above = host->frame.items.size();
    }
    original(pass, std::move(element));
    if (over) {
        UP<IPassElement> overlay = makeUnique<WindowAccentOverlay>(std::move(over), pixels);
        original(pass, std::move(overlay));
    }
}

// A layer commit damages its whole box. That is the owner's own text, not new
// input for its glass, unless the commit also moved or restacked the layer.
void hkCommit(Desktop::View::CLayerSurface* layer) {
    const auto original = commit.original<CommitFn>();
    const auto shell = host && host->journaling() && !host->recording && layer ? layer->m_layerSurface.lock() : nullptr;
    const auto surface = shell && layer->mapped() ? shell->m_surface.lock() : nullptr;
    const auto it = surface ? host->bySurface.find(surface.get()) : decltype(host->bySurface.end()){};
    if (!surface || it == host->bySurface.end()) {
        original(layer);
        return;
    }
    const u64 owner = it->second->id;
    const auto before = std::tuple{layer->m_geometry.x, layer->m_geometry.y, layer->m_geometry.w, layer->m_geometry.h, layer->m_layer};
    bool stationary = shell->m_current.committed == 0;
    Host::Recording taken{*host};
    original(layer);
    stationary = stationary &&
        before == std::tuple{layer->m_geometry.x, layer->m_geometry.y, layer->m_geometry.w, layer->m_geometry.h, layer->m_layer};
    taken.attribute(stationary ? owner : unknown);
}

bool hkDamage(Monitor::CDamageRing* ring, const CRegion& region) {
    if (host && host->journaling())
        if (auto* output = host->find(ring)) {
            if (host->recording)
                host->recording->push(ring, region);
            else
                output->record(unknown, region);
        }
    return damage.original<DamageFn>()(ring, region);
}

// What a window draws is no news for glass below it, and none for the glass on its own bar.
void hkContent(Render::IHyprRenderer* renderer, SP<CWLSurfaceResource> surface, double x, double y, double scale) {
    const auto original = content.original<ContentFn>();
    if (!host || !host->journaling() || host->recording || !surface) {
        original(renderer, surface, x, y, scale);
        return;
    }
    const u64 producer = contentOf(surface.get());
    Host::Recording taken{*host};
    original(renderer, surface, x, y, scale);
    taken.attribute(producer);
}

Monitor::CDamageRing::CTransaction hkTransaction(Monitor::CDamageRing* ring) {
    if (host)
        if (auto* output = host->find(ring))
            output->seal();
    return transaction.original<BeginFn>()(ring);
}

void remove(Hook& h) {
    if (h.hook)
        HyprlandAPI::removeFunctionHook(pluginHandle, h.hook);
    h.hook = nullptr;
}

// Exact mangled overloads that live in the running Hyprland image itself.
bool install(Hook& h, void* destination) {
    Dl_info executable{}, found{};
    h.address = dlsym(RTLD_DEFAULT, h.symbol);
    if (!h.address || !dladdr(reinterpret_cast<void*>(&HyprlandAPI::createFunctionHook), &executable) ||
        !dladdr(h.address, &found) || executable.dli_fbase != found.dli_fbase)
        return false;
    h.hook = HyprlandAPI::createFunctionHook(pluginHandle, h.address, destination);
    if (h.hook && h.hook->hook() && h.hook->m_original)
        return true;
    remove(h);
    return false;
}

// All three or none: a partial journal would call foreign damage our own.
bool installAttribution() {
    if (install(commit, reinterpret_cast<void*>(&hkCommit)) && install(damage, reinterpret_cast<void*>(&hkDamage)) &&
        install(transaction, reinterpret_cast<void*>(&hkTransaction)))
        return true;
    for (auto* h : {&commit, &damage, &transaction})
        remove(*h);
    return false;
}

void removeAll() {
    for (auto* h : {&add, &commit, &damage, &transaction, &content})
        remove(*h);
}

// Calls the public address, as the host does, and expects both our entry and
// the element to arrive.
bool verifyAdd() {
    Render::CRenderPass pass;
    const u64 before = selfTest;
    UP<IPassElement> probe = makeUnique<Underlay>(std::make_shared<Plane>());
    reinterpret_cast<AddFn>(add.address)(&pass, std::move(probe));
    return selfTest == before + 1 && pass.single();
}

} // namespace hooks

// ---- outputs and damage --------------------------------------------------

Output* Host::find(const Monitor::CDamageRing* ring) {
    for (auto& o : outputs)
        if (o->ring == ring)
            return o.get();
    return nullptr;
}

void Host::refresh(Output& o) {
    static u64 epochs = 0;
    const auto m = o.monitor.lock();
    if (!m || (o.epoch && o.size == m->m_transformedSize && o.scale == m->m_scale && o.transform == m->m_transform))
        return;
    o.size = m->m_transformedSize;
    o.scale = m->m_scale;
    o.transform = m->m_transform;
    o.epoch = ++epochs;
    o.extras.clear();
}

Output& Host::output(const PHLMONITOR& m) {
    if (auto* found = find(&m->m_damage)) {
        refresh(*found);
        return *found;
    }
    auto& o = *outputs.emplace_back(std::make_unique<Output>());
    o.monitor = m;
    o.ring = &m->m_damage;
    refresh(o);
    return o;
}

void Host::damage(const PHLMONITOR& m, u64 producer, const CRegion& region) {
    if (!m || region.empty())
        return;
    // Attributed to its owner: our repaints are never input for our own glass.
    Recording own{*this};
    ++counts.framesRequested;
    m->addDamage(region);
    own.attribute(producer);
}

void Host::damageCards(Binding& b) {
    std::map<MONITORID, CRegion> regions;
    for (const auto& [key, state] : b.cards)
        if (!state.paint.empty())
            regions[key.first].add(box(state.paint));
    for (const auto& [id, region] : regions)
        for (const auto& o : outputs)
            if (const auto m = o->monitor.lock(); m && m->m_id == id)
                damage(m, b.id, region);
}

// ---- light ---------------------------------------------------------------

Direction Host::lightFor(const PHLMONITOR& m, const Lens& l, Direction last) const {
    if (!cursor)
        return last;
    const double s = m->m_scale;
    const Vector2D at = *cursor - m->m_position;
    return pointerLight(at.x, at.y, (l.x + 0.5 * l.w) / s, (l.y + 0.5 * l.h) / s, l.w / s, l.h / s, last);
}

// Turns the light of the visible cards on the pointer's monitor. Never dirties a
// pyramid: the changed finish block alone repaints the rim, once per frame.
void Host::pointerMoved(const Vector2D& position) {
    cursor = position;
    ++counts.lightEvents;
    if (!strict) // cannot tell our own repaint from new input
        return;
    for (const auto& o : outputs) {
        const auto m = o->monitor.lock();
        if (!m || !m->logicalBox().containsPoint(position))
            continue;
        CRegion turnedCards;
        each([&](Binding& b) {
            for (auto& [key, state] : b.cards) {
                if (key.first != m->m_id || !state.light || state.entry.dirty || state.paint.empty() || state.lens.opacity <= 0)
                    continue;
                const auto next = lightFor(m, state.lens, *state.light);
                if (!turned(*state.light, next))
                    continue;
                state.light = next;
                ++counts.lightTurns;
                if (!std::exchange(state.turning, true))
                    turnedCards.add(rim(state.shown, state.paint));
            }
        });
        damage(m, lightOnly, turnedCards);
    }
}

void Host::followPointer() {
    if (!glazed())
        pointer.reset();
    else if (!pointer)
        pointer = Event::bus()->m_events.input.mouse.move.listen([](const Vector2D& position, Event::SCallbackInfo&) {
            if (host)
                host->pointerMoved(position);
        });
}

// ---- backdrop tone -------------------------------------------------------

// A client that cannot hear backdrop_tone keeps its ink, and so its glass: white text on glass that
// turned light under it could not be read. The ink of an application follows its own theme, so its glass does, too.
void Host::adapt(Binding& b) {
    if (!b.scene || !adaptive || b.version < 2 || b.guest) {
        b.tone.reset();
        gl.forgetLuma(b.id);
        return;
    }
    const auto home = homeOf(b);
    if (b.tone.active())
        changed(b, b.tone.follow(home, milliseconds()));
    else
        b.tone.activate(home, std::exchange(b.told, std::nullopt));
}

void Host::changed(Binding& b, AdaptiveTone::Change change) {
    if (change == AdaptiveTone::Change::none)
        return;
    const bool accent = b.id & accentBit; // shows nothing before its first tone
    counts.adaptiveFlips += change == AdaptiveTone::Change::flipped;
    if (change == AdaptiveTone::Change::flipped || accent)
        damageCards(b); // the first frame of the fade, each one asks for the next
    if (accent)
        return;
    shim->backdrop_tone(b.id, b.tone.light() ? 0 : 1, b.tone.lumaFixed());
    if (!sets.empty())
        for (const auto& [surface, other] : bySurface) // in the same frame
            if (other != &b && other->tone.active() && leaderOf(*other) == &b)
                changed(*other, other->tone.follow({b.tone.light(), true}, milliseconds()));
}

const Binding* Host::leaderOf(const Binding& b) const {
    const auto layer = sets.empty() ? nullptr : layerOf(b);
    const auto rule = layer ? sets.find(layer->m_namespace) : sets.end();
    if (rule == sets.end())
        return nullptr;
    for (const auto& [surface, other] : bySurface)
        if (const auto l = other != &b && other->tone.resolved() ? layerOf(*other) : nullptr; l && l->m_namespace == rule->second && l->m_monitor == layer->m_monitor)
            return other;
    return nullptr;
}

ToneHome Host::homeOf(const Binding& b) const {
    const auto* const leader = leaderOf(b);
    return {leader && leader->tone.light(), leader != nullptr};
}

void Host::setToneSets(ToneSets&& next) {
    if (sets == next)
        return;
    sets = std::move(next);
    for (const auto& [surface, b] : bySurface)
        adapt(*b);
    rearm();
}

// Takes what the GPU has finished. The context is current.
void Host::collect(u64 patience) {
    auto reads = gl.collectLuma(patience);
    if (reads.empty())
        return;
    const double now = milliseconds();
    for (auto& read : reads) {
        if (read.owner == ahead)
            aheadCells = std::move(read.cells);
        else if (read.owner == paper)
            paperCells = std::move(read.cells);
        auto* const owner = find(read.owner);
        if (!owner || !owner->tone.active())
            continue;
        auto& b = *owner;
        for (const auto& cell : read.cells)
            if (const auto state = b.cards.find({read.output, cell.card}); state != b.cards.end())
                state->second.luma = cell.luma;
        std::vector<LumaPart> parts;
        for (const auto& [key, state] : b.cards)
            if (state.luma && state.visible)
                parts.push_back({*state.luma, state.paint.area()});
        if (const auto luma = surfaceLuma(parts))
            changed(b, b.tone.sample(*luma, now));
    }
}

// The backdrop of a surface that is not mapped yet, from the picture the monitor shows. That one is complete,
// a work buffer is only where it was damaged. Its client draws nothing before the answer, so this waits for
// the GPU: about 2 ms, the first time 50. None: the first frame of the glass will tell.
std::optional<float> Host::lookAhead(const Binding& b, const std::vector<Card>& cards, const std::vector<ProfileBinding>& profiles) {
    constexpr u64 patience = 20'000'000;
    const auto surface = b.surface.lock();
    const auto layer = layerOf(b);
    const auto m = layer ? layer->m_monitor.lock() : nullptr;
    if (!surface || surface->m_current.texture || !m || !m->m_output || !m->m_output->swapchain || !m->m_imageDescription)
        return std::nullopt; // what is mapped would look at itself
    if (!std::ranges::contains(furnished, m->m_id))
        return std::nullopt; // a session starts: the wallpaper is about to come, and says something else
    const auto shown = m->m_output->state->state().buffer;
    const auto tf = m->m_imageDescription->value().transferFunction;
    if (!shown || shown->size != m->m_pixelSize || !m->m_output->swapchain->contains(shown) ||
        (tf != NColorManagement::CM_TRANSFER_FUNCTION_SRGB && tf != NColorManagement::CM_TRANSFER_FUNCTION_GAMMA22))
        return std::nullopt;
    const auto popup = Desktop::View::CPopup::fromView(surface->m_hlSurface->view());
    const Vector2D origin = ((popup ? popup->coordsGlobal() : Vector2D{layer->m_geometry.x, layer->m_geometry.y}) - m->m_position) * m->m_scale;
    const Rect screen{0, 0, static_cast<i32>(m->m_pixelSize.x), static_cast<i32>(m->m_pixelSize.y)};
    const auto turned = Math::wlTransformToHyprutils(Math::invertTransform(m->m_transform));

    g_pHyprOpenGL->makeEGLCurrent();
    StateGuard guard;
    const auto picture = g_pHyprRenderer->createTexture(shown->dmabuf());
    if (!picture || !picture->m_texID)
        return std::nullopt;
    const Target target{0, picture->m_texID, screen.x1, screen.y1, std::span{&screen, 1}, {}};
    std::vector<std::pair<u32, u64>> areas;
    for (const auto& card : cards) {
        const auto p = std::ranges::find(profiles, card.id, &ProfileBinding::id);
        auto lens = makeLens(card, p == profiles.end() ? Profile::balancedOptical : p->profile, 0, {origin.x, origin.y, m->m_scale, m->m_scale}, 1.0F);
        CBox area{lens.x, lens.y, lens.w, lens.h}; // as the panel's buffer lies in memory
        area.transform(turned, m->m_transformedSize.x, m->m_transformedSize.y);
        lens.x = static_cast<float>(area.x);
        lens.y = static_cast<float>(area.y);
        lens.w = static_cast<float>(area.w);
        lens.h = static_cast<float>(area.h);
        const Rect paint = cardBox(lens, screen);
        if (paint.empty())
            continue;
        const auto f = lensFootprint(paint, screen.x1, screen.y1, lens);
        const SampleKey key{{b.id}, card.id, 0, 0, 0, 2, f.tile, f.read};
        CacheEntry entry; // the pool keeps its textures for the frame that follows
        if (fill(gl, entry, key, target) == Result::ok && gl.sampleLuma(key, paint, entry.levels.coarse))
            areas.emplace_back(card.id, paint.area());
        gl.release(entry.levels);
    }
    aheadCells.clear();
    if (!gl.submitLuma(ahead, m->m_id))
        return std::nullopt;
    collect(patience);
    gl.forgetLuma(ahead); // too late is as good as never
    rearm();
    std::vector<LumaPart> parts;
    for (const auto& cell : aheadCells)
        if (const auto it = std::ranges::find(areas, cell.card, &std::pair<u32, u64>::first); it != areas.end())
            parts.push_back({cell.luma, it->second});
    counts.lookedAhead += !parts.empty();
    return surfaceLuma(parts);
}

// The next moment something has to be looked at without a frame, or never.
void Host::rearm() {
    constexpr double readback = 20;
    const double now = milliseconds();
    std::optional<double> at;
    if (gl.lumaPending())
        at = now + readback;
    each([&](Binding& b) {
        if (const auto due = b.tone.deadline())
            at = std::min(at.value_or(*due), *due);
    });
    if (enabled && shading)
        for (const auto& w : wallpapers)
            if (w->stale && w->brightness)
                at = std::min(at.value_or(w->seen + Wallpaper::pause), w->seen + Wallpaper::pause);
    if (!at) {
        if (timer && timer->armed())
            timer->updateTimeout(std::nullopt);
        return;
    }
    if (!timer) {
        timer = makeShared<CEventLoopTimer>(std::nullopt, [](SP<CEventLoopTimer>, void*) {
            if (host)
                host->wake();
        }, nullptr);
        g_pEventLoopManager->addTimer(timer);
    }
    timer->updateTimeout(std::chrono::duration_cast<Time::steady_dur>(std::chrono::duration<double, std::milli>(std::max(*at - now, 0.5))));
}

void Host::wake() {
    ++counts.wakeups;
    timer->updateTimeout(std::nullopt);
    if (gl.lumaPending()) {
        g_pHyprOpenGL->makeEGLCurrent();
        collect();
    }
    const double now = milliseconds();
    each([&](Binding& b) { changed(b, b.tone.settle(now)); });
    if (enabled && shading && std::ranges::any_of(wallpapers, &Wallpaper::stale)) {
        g_pHyprOpenGL->makeEGLCurrent();
        for (const auto& w : wallpapers)
            look(*w);
    }
    rearm();
}

void Host::setAdaptive(bool on) {
    if (std::exchange(adaptive, on) == on)
        return;
    for (auto& [id, b] : bindings) {
        adapt(*b);
        for (auto& [key, state] : b->cards)
            state.entry.dirty = true; // only a new pyramid is measured
        damageCards(*b);
    }
    rearm();
}

void Host::setClearLayers(ClearLayers&& next) {
    if (clearLayers == next)
        return;
    clearLayers = std::move(next);
    for (auto& [id, b] : bindings)
        damageCards(*b);
}

double Host::tintFor(const Binding& b) const noexcept {
    if (clearLayers.empty())
        return tint;
    if (const auto layer = layerOf(b); layer && std::ranges::find(clearLayers, layer->m_namespace) != clearLayers.end())
        return clearLayerTint(tint);
    return tint;
}

// The finish alone: what is behind the glass has not changed, so nothing is captured or measured again.
void Host::setGlassTint(double next) {
    if (!validTint(next) || std::exchange(tint, next) == next)
        return;
    for (auto& [id, b] : bindings)
        damageCards(*b);
    for (auto& [window, a] : accents)
        damageCards(a->b);
}

// ---- protocol ------------------------------------------------------------

void Host::created(u64 id, wl_resource* resource, u32 version) {
    const auto surface = CWLSurfaceResource::fromResource(resource);
    if (!surface)
        return;
    auto binding = std::make_unique<Binding>();
    auto* b = binding.get();
    b->id = id;
    b->version = version;
    b->surface = surface;
    b->listeners.push_back(surface->m_events.stateCommit.listen([this, b](WP<SSurfaceState> state) { queued(*b, state); }));
    b->listeners.push_back(surface->m_events.commit.listen([this, b] { committed(*b); }));
    b->listeners.push_back(surface->m_events.unmap.listen([this, b] {
        clear(*b, b->scene ? std::optional<u32>{6} : std::nullopt);
    }));
    registry.add({id});
    bindings.emplace(id, std::move(binding));
}

void Host::destroyed(u64 id) {
    const auto it = bindings.find(id);
    if (it == bindings.end())
        return;
    auto& b = *it->second;
    const auto w = b.guest && accenting ? placeOf(b).window : nullptr;
    clear(b, std::nullopt);
    registry.destroy({id});
    const bool guest = b.guest;
    bindings.erase(it);
    if (!glazed() && gl.pool.bytes() && g_pHyprOpenGL) { // it looked ahead and never showed its glass
        g_pHyprOpenGL->makeEGLCurrent();
        trim();
    }
    if (guest)
        followContent();
    if (w && w->mapped()) // a rule may take over
        g_pHyprRenderer->damageWindow(w);
}

void Host::setProfile(u64 id, u32 card, u32 profile, const char* palette) {
    const auto it = bindings.find(id);
    if (it == bindings.end())
        return;
    auto& b = *it->second;
    if (b.profiles.size() >= maxCards || std::strlen(palette) > 64) {
        b.badSideband = true;
        return;
    }
    b.profiles.push_back({card, static_cast<Profile>(profile)}); // range checked by validate()
    if (b.revision && *b.revision != palette)
        b.badSideband = true; // one list, one palette
    b.revision = palette;
}

void Host::reject(const Binding& b, u64 serial, Result result) {
    ++counts.rejected;
    shim->rejected(b.id, serial, static_cast<u32>(result));
}

PHLLS Host::layerOf(const Binding& b) const {
    const auto surface = b.surface.lock();
    const auto view = surface && surface->m_hlSurface ? surface->m_hlSurface->view() : nullptr;
    if (!view)
        return nullptr;
    if (const auto popup = Desktop::View::CPopup::fromView(view))
        return popup->layerOwner();
    return Desktop::View::CLayerSurface::fromView(view);
}

Host::Place Host::placeOf(const Binding& b) const {
    const auto surface = b.surface.lock();
    const auto view = surface && surface->m_hlSurface ? surface->m_hlSurface->view() : nullptr;
    if (!view)
        return {};
    Place at;
    at.popup = Desktop::View::CPopup::fromView(view);
    at.layer = at.popup ? at.popup->layerOwner() : Desktop::View::CLayerSurface::fromView(view);
    if (at.layer)
        at.monitor = at.layer->m_monitor.lock();
    else if ((at.window = at.popup ? at.popup->windowOwner() : Desktop::View::CWindow::fromView(view)))
        at.monitor = at.window->m_monitor.lock(); // none before it is mapped
    return at;
}

// ---- glass of applications -----------------------------------------------

// The guest whose picture this is a part of, if it shows glass.
Binding* Host::guestOf(const CSurfacePassElement::SRenderData& data) const {
    auto root = data.popup || !data.pWindow ? data.surface : data.pWindow->wlSurface()->resource();
    while (root && root->m_role && root->m_role->role() == SURFACE_ROLE_SUBSURFACE) { // of a popup
        const auto sub = static_cast<CSubsurfaceRole*>(root->m_role.get())->m_subsurface.lock();
        root = sub ? sub->m_parent.lock() : nullptr;
    }
    const auto it = root ? bySurface.find(root.get()) : bySurface.end();
    return it != bySurface.end() && it->second->guest && it->second->scene ? it->second : nullptr;
}

bool Host::speaks(const PHLWINDOW& w) const {
    const auto root = w->wlSurface()->resource();
    return root && std::ranges::any_of(bindings, [&](const auto& kv) { return kv.second->guest && kv.second->surface == root; });
}

// There is nothing behind a fullscreen window that anybody could see, and a hidden one is not seen itself.
bool Host::concealed(const PHLWINDOW& w) {
    if (w->isHidden())
        return true;
    const auto modes = Fullscreen::controller()->getFullscreenModes(w);
    return modes.internal == Fullscreen::FSMODE_FULLSCREEN || modes.client == Fullscreen::FSMODE_FULLSCREEN;
}

// Its glass keeps no memory meanwhile. A fullscreen window may go to the screen without a frame that would see to it.
void Host::conceal(const PHLWINDOW& w) {
    if (!w || !concealed(w))
        return;
    for (const auto& [surface, b] : bySurface)
        if (b->guest && placeOf(*b).window == w) {
            g_pHyprOpenGL->makeEGLCurrent();
            for (auto& [key, state] : b->cards) {
                gl.release(state.entry.levels);
                state.entry.dirty = true;
                state.visible = state.refused = false;
            }
        }
}

u64 Host::held(const Binding& b, std::optional<MONITORID> except) {
    u64 bytes = 0;
    for (const auto& [key, state] : b.cards)
        if (key.first != except)
            bytes += Pool::cost(state.entry.levels.fine.width, state.entry.levels.fine.height);
    return bytes;
}

// What a window draws has to be told from what changes behind it, or every letter would rebuild its glass.
void Host::followContent() {
    const bool wanted = strict && enabled && (accenting || std::ranges::any_of(bindings, [](const auto& kv) { return kv.second->guest; }));
    if (wanted && !hooks::content.hook)
        (void)hooks::install(hooks::content, reinterpret_cast<void*>(&hooks::hkContent)); // without it a window rebuilds its glass itself
    else if (!wanted && hooks::content.hook)
        hooks::remove(hooks::content);
}

// Top and overlay layers and their popups. The layers below feed the host's
// precomputed blur, where glass would sample itself.
// And windows with their popups. Not those of X11, whose surfaces belong to Xwayland.
bool Host::eligible(const Binding& b) const {
    const auto layer = layerOf(b);
    if (!layer) {
        const auto w = placeOf(b).window;
        return w && !w->backend().isX11();
    }
    const auto surface = b.surface.lock();
    const bool popup = layer->wlSurface()->resource() != surface;
    return popup || layer->m_layer >= ZWLR_LAYER_SHELL_V1_LAYER_TOP;
}

Result Host::budget(Binding& b, const std::vector<Card>& cards, const std::vector<ProfileBinding>& profiles) {
    const auto at = placeOf(b);
    const bool shell = at.layer != nullptr;
    const auto m = at.monitor || shell ? at.monitor : Desktop::focusState()->monitor(); // where a new window will most likely open
    if (!m)
        return Result::unavailable;
    const Rect everywhere{-maxExtent, -maxExtent, maxExtent, maxExtent};
    u64 bytes = 0, swap = 0; // a rebuild fills a second set before it drops the first
    for (const auto& c : cards) {
        const auto p = std::ranges::find(profiles, c.id, &ProfileBinding::id);
        const auto lens = makeLens(c, p == profiles.end() ? Profile::balancedOptical : p->profile, 0,
                                   {0, 0, m->m_scale, m->m_scale}, 1.0F);
        const bool cut = at.window && !at.popup;
        if (!gl.prepared(variantFor(lens)) || (cut && !gl.preparedCut(variantFor(lens)))) { // an animated card list arrives every frame
            g_pHyprOpenGL->makeEGLCurrent();
            StateGuard guard;
            if (!(cut ? gl.prepareCut(variantFor(lens)) : gl.prepare(variantFor(lens))))
                return Result::unavailable;
        }
        const Rect paint = cardBox(lens, everywhere);
        const i32 pad = 2 * (displacement(lens) + filterSupport) + 2 * tileGrid;
        const auto side = [&](i32 card, i32 screen) { // as lensFootprint() cuts it, wherever the card moves
            return static_cast<u64>(std::min(std::min(card, screen) + pad, screen + 2 * (offscreen + tileGrid)) & ~(tileGrid - 1));
        };
        const u64 cost = Pool::cost(side(paint.x1 - paint.x0, monitorRect(m).x1), side(paint.y1 - paint.y0, monitorRect(m).y1));
        bytes += cost;
        swap = std::max(swap, cost);
    }
    const u64 claim = bytes + swap;
    Holdings holdings{gl.pool.limit(), 0, 0, accentBytes()};
    for (const auto& [id, other] : bindings)
        if (id != b.id) // a window respects what the shell was promised, the shell only what is in use
            (other->guest ? holdings.windows : holdings.shell) += shell ? held(*other) : std::max(held(*other), other->claim);
    const auto admission = admit(claim, shell, holdings);
    if (!admission.fits)
        return Result::overBudget;
    b.claim = shell ? claim : 0;
    if (admission.dropAccents || admission.dropWindows)
        g_pHyprOpenGL->makeEGLCurrent();
    if (admission.dropAccents)
        for (auto& [window, a] : accents) {
            damageCards(a->b);
            release(*a);
        }
    if (admission.dropWindows) // the next frame shares out what is left, see grant()
        for (auto& [surface, other] : bySurface)
            if (other->guest) {
                damageCards(*other);
                for (auto& [key, state] : other->cards)
                    gl.release(state.entry.levels);
            }
    return Result::ok;
}

void Host::replace(u64 id, u64 serial, u32 phase, i32 width, i32 height, const void* data, std::size_t bytes) {
    const auto it = bindings.find(id);
    if (it == bindings.end())
        return;
    auto& b = *it->second;
    const auto profiles = std::exchange(b.profiles, {});
    const auto revision = std::exchange(b.revision, std::nullopt);
    const bool bad = std::exchange(b.badSideband, false);

    std::vector<Card> cards;
    if (bad || phase > 2 || !decodeCards(data, bytes, cards))
        return reject(b, serial, Result::invalid);
    const auto kind = static_cast<Phase>(phase);
    Replacement msg{{id}, serial, kind, width, height, cards, profiles, 0};
    if (const auto result = registry.check(msg); result != Result::ok)
        return reject(b, serial, result);
    if (kind != Phase::clear) {
        if (!enabled || !eligible(b))
            return reject(b, serial, Result::unavailable);
        if (revision && !revision->empty() && !(msg.paletteRevision = palettes.find(*revision)))
            return reject(b, serial, Result::unavailable);
        if (const auto result = budget(b, cards, profiles); result != Result::ok)
            return reject(b, serial, result);
    }
    if (kind == Phase::prepare) {
        registry.accept({id}, serial);
        ++counts.prepared;
        b.told.reset();
        if (adaptive && b.version >= 2 && !b.scene) {
            if (const auto luma = lookAhead(b, cards, profiles)) {
                b.told = AdaptiveTone::first(*luma, homeOf(b));
                shim->backdrop_tone(id, b.told->light ? 0 : 1, AdaptiveTone::fixed(b.told->luma));
            }
        }
        shim->prepared(id, serial);
        return;
    }
    static u64 markers = 0;
    if (b.pending) // replaced before its commit
        registry.drop({id}, b.pending->marker);
    b.pending.reset();
    const u64 marker = ++markers;
    if (const auto result = registry.stage(msg, marker); result != Result::ok)
        return reject(b, serial, result);
    b.pending = Binding::Staged{marker, serial, kind};
}

// ---- commit synchronization ----------------------------------------------

// The request travels with the exact wl_surface state it was written before,
// through fences and merges. A wl_surface.frame marker is not needed for that,
// clients may send one anyway.
void Host::queued(Binding& b, WP<SSurfaceState> state) {
    if (b.pending && state) {
        ++(state->callbacks.empty() ? counts.plainCommits : counts.frameMarkers);
        // An otherwise empty commit of a mapped surface is dropped without an
        // event. Flag its (empty) damage so that the replacement is applied.
        if (!state->updated.all)
            state->updated.bits.damage = true;
    }
    // Hyprland drops a commit of nothing without a word, and committed() would never come for it.
    std::erase_if(b.queue, [](const auto& q) { return !q.staged && q.state.expired(); });
    b.queue.push_back({state, std::exchange(b.pending, std::nullopt)});
}

void Host::committed(Binding& b) {
    const auto surface = b.surface.lock();
    if (!surface)
        return;
    if (!surface->m_current.texture) { // unmapped, or not mapped yet
        const bool cleared = b.pending && b.pending->phase == Phase::clear;
        clear(b, b.scene && !cleared ? std::optional<u32>{6} : std::nullopt);
        return;
    }
    // Expired states before the first live one were dropped by the host. The
    // live one is being applied. Expired ones after it were merged into it.
    const auto live = std::ranges::find_if(b.queue, [](const auto& q) { return !q.state.expired(); });
    for (auto it = b.queue.begin(); it != live; ++it)
        if (it->staged)
            registry.drop({b.id}, it->staged->marker);
    auto end = live;
    std::optional<Binding::Staged> staged;
    for (; end != b.queue.end() && (end == live || end->state.expired()); ++end)
        if (end->staged)
            staged = end->staged;
    b.queue.erase(b.queue.begin(), end);
    if (staged)
        apply(b, *staged);
}

void Host::apply(Binding& b, const Binding::Staged& staged) {
    const auto surface = b.surface.lock();
    const auto size = surface->m_current.size;
    auto result = registry.apply({b.id}, staged.marker, static_cast<i32>(std::lround(size.x)), static_cast<i32>(std::lround(size.y)));
    if (staged.phase == Phase::clear) { // still mapped: it may bring cards back without asking again
        const auto known = b.tone.known();
        clear(b, std::nullopt);
        b.told = known;
        return;
    }
    const auto at = placeOf(b);
    const auto& m = at.monitor;
    if (result == Result::ok && (!enabled || !eligible(b) || (!m && !(at.window && !at.window->mapped()))))
        result = Result::unavailable;
    if (result != Result::ok)
        return reject(b, staged.serial, result);

    const auto active = registry.active({b.id});
    auto next = std::make_shared<Scene>();
    next->cards.assign(active.cards.begin(), active.cards.end());
    for (const auto& c : next->cards) {
        const auto p = std::ranges::find(active.profiles, c.id, &ProfileBinding::id);
        next->profiles.push_back(p == active.profiles.end() ? Profile::balancedOptical : p->profile);
    }
    next->palette = active.paletteRevision;
    next->serial = active.serial;
    next->width = active.surfaceWidth;
    next->height = active.surfaceHeight;

    // Old and new bounds of every card that changed. A window may stand on several monitors.
    std::vector<std::pair<PHLMONITOR, CRegion>> changed;
    if (at.layer)
        changed.emplace_back(m, CRegion{});
    else
        for (const auto& each : State::monitorState()->monitors())
            changed.emplace_back(each, CRegion{});
    const auto place = at.layer ? (at.popup ? at.popup->coordsGlobal() : Vector2D{at.layer->m_geometry.x, at.layer->m_geometry.y})
        : at.popup ? at.popup->coordsGlobal() - at.window->backend().geometry().box.pos()
                   : at.window->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
    const auto unchanged = [&](std::size_t i, const Scene& in) {
        const auto j = static_cast<std::size_t>(std::ranges::find(in.cards, next->cards[i]) - in.cards.begin());
        return j < in.cards.size() && in.profiles[j] == next->profiles[i] && in.palette == next->palette;
    };
    for (auto& [on, region] : changed) {
        const Vector2D origin = (place - on->m_position) * on->m_scale;
        for (std::size_t i = 0; i < next->cards.size(); ++i) {
            if (b.scene && unchanged(i, *b.scene))
                continue;
            const auto& c = next->cards[i];
            const auto lens = makeLens(c, next->profiles[i], 0, {origin.x, origin.y, on->m_scale, on->m_scale}, 1.0F);
            region.add(box(paintBox(lens, {-maxExtent, -maxExtent, maxExtent, maxExtent})).expand(2));
            if (const auto old = b.cards.find({on->m_id, c.id}); old != b.cards.end())
                region.add(box(old->second.paint));
        }
        for (const auto& [key, state] : b.cards)
            if (key.first == on->m_id && std::ranges::find(next->cards, key.second, &Card::id) == next->cards.end())
                region.add(box(state.paint));
        if (!at.layer)
            region.intersect(box(monitorRect(on)));
    }
    std::vector<CardState*> gone;
    for (auto& [key, state] : b.cards)
        if (std::ranges::find(next->cards, key.second, &Card::id) == next->cards.end())
            gone.push_back(&state);
    if (!gone.empty()) {
        g_pHyprOpenGL->makeEGLCurrent();
        for (auto* state : gone)
            gl.release(state->entry.levels);
        std::erase_if(b.cards, [&](const auto& kv) { return std::ranges::find(next->cards, kv.first.second, &Card::id) == next->cards.end(); });
    }

    b.scene = std::move(next);
    bySurface[surface.get()] = &b;
    if (at.window && !std::exchange(b.guest, true)) {
        followContent();
        b.orphaned = surface->m_hlSurface->m_events.destroy.listen([this, &b] {
            clear(b, b.scene ? std::optional<u32>{6} : std::nullopt);
            b.guest = false; // the surface may get another role
            followContent();
        });
        if (!at.popup) // what a rule laid on it goes
            drop(at.window.get());
    }
    followPointer();
    for (const auto& [on, region] : changed) {
        (void)output(on);
        damage(on, b.id, region);
    }
    adapt(b);
    ++counts.activated;
    shim->active(b.id, staged.serial);
}

// Idle textures wait for the next rebuild and age by frames. Without glass there is neither, and they would stay for good.
// The context is current.
void Host::trim() {
    if (!glazed())
        gl.pool.trim();
}

// Drops ownership and every staged list. Idempotent.
void Host::clear(Binding& b, std::optional<u32> revokeReason) {
    b.pending.reset();
    b.queue.clear();
    registry.unmap({b.id});
    if (std::exchange(b.claim, 0) || (b.guest && b.scene)) { // now there may be room
        for (auto& [window, a] : accents)
            if (const auto w = a->denied ? a->window.lock() : nullptr)
                g_pHyprRenderer->damageWindow(w);
        for (const auto& [surface, other] : bySurface)
            if (other != &b && other->denied())
                damageCards(*other);
    }
    if (b.scene) {
        damageCards(b);
        std::erase_if(bySurface, [&](const auto& kv) { return kv.second == &b; });
        b.scene.reset();
        b.told.reset();
        adapt(b);
    }
    if (!b.cards.empty()) {
        if (g_pHyprOpenGL)
            g_pHyprOpenGL->makeEGLCurrent();
        for (auto& [key, state] : b.cards)
            gl.release(state.entry.levels);
        b.cards.clear();
        trim();
    }
    if (!journaling())
        outputs.clear();
    followPointer();
    if (revokeReason) {
        ++counts.revoked;
        shim->revoked(b.id, *revokeReason);
    }
}

// ---- wallpaper shade -----------------------------------------------------

void Host::setShading(bool on) {
    if (std::exchange(shading, on) == on)
        return;
    for (const auto& w : wallpapers)
        if (const auto m = w->monitor.lock())
            g_pHyprRenderer->damageMonitor(m);
}

// Straight from its own picture, since windows hide it on the screen. This waits for the GPU, about 1 ms, so that a new wallpaper
// has its shade from its first frame on and never changes it before one's eyes. One that plays is looked at once a second.
void Host::look(Wallpaper& w) {
    constexpr u64 patience = 20'000'000;
    constexpr u32 side = 4;
    const auto layer = w.layer.lock();
    const auto m = w.monitor.lock();
    const auto surface = layer && layer->wlSurface() ? layer->wlSurface()->resource() : nullptr;
    const double now = milliseconds();
    if (!w.stale)
        return;
    if (w.brightness && now - w.seen < Wallpaper::pause) { // later, by the timer if nothing is drawn
        rearm();
        return;
    }
    const auto texture = m && surface ? surface->m_current.texture : nullptr;
    if (!texture || !texture->m_texID || texture->m_type == Render::TEXTURE_EXTERNAL) { // until it draws again
        w.stale = false;
        return;
    }
    w.seen = now;
    {
        StateGuard guard;
        paperCells.clear();
        if (gl.samplePicture(texture->m_texID, side) && gl.submitLuma(paper, m->m_id))
            collect(patience);
        gl.forgetLuma(paper);
    }
    rearm();
    if (paperCells.size() != side * side)
        return;
    w.stale = false;
    std::array<float, side * side> parts{};
    std::ranges::transform(paperCells, parts.begin(), &LumaRead::Cell::luma);
    const float brightness = wallpaperBrightness(parts);
    if (w.brightness && std::abs(*w.brightness - brightness) < sameWallpaper)
        return;
    w.brightness = brightness;
    if (std::exchange(w.shade, wallpaperShade(brightness)) == w.shade)
        return;
    ++counts.shades;
    if (shading)
        g_pHyprRenderer->damageMonitor(m);
}

// Right above the wallpaper, and below all that lies on it.
void Host::shade(const Event::SRenderStageEvent& event) {
    auto& ctx = g_pHyprRenderer->context();
    const auto m = event.monitor;
    if (!enabled || !shading || !m || !event.context || &event.context->get() != &ctx)
        return;
    std::erase_if(wallpapers, [](const auto& w) { return !w->layer || !w->monitor; });
    PHLLS top;
    for (const auto& layer : m->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND])
        if (layer && layer->mapped() && layer->wlSurface() && layer->wlSurface()->resource())
            top = layer.lock();
    if (!top)
        return;
    auto it = std::ranges::find_if(wallpapers, [&](const auto& w) { return w->layer == top; });
    if (it == wallpapers.end()) {
        auto w = std::make_unique<Wallpaper>();
        w->layer = top;
        w->monitor = m;
        w->drawn = top->wlSurface()->resource()->m_events.commit.listen([this, w = w.get()] {
            w->stale = true;
            if (!enabled || !shading || !g_pHyprOpenGL) // the lock may ask while nothing of it is drawn
                return;
            g_pHyprOpenGL->makeEGLCurrent();
            look(*w);
        });
        it = wallpapers.insert(wallpapers.end(), std::move(w));
    }
    look(**it);
    if ((*it)->shade <= 0)
        return;
    CRectPassElement::SRectData veil;
    veil.box = {{}, m->m_transformedSize};
    veil.color = CHyprColor(0, 0, 0, (*it)->shade);
    veiling = true;
    ctx.m_pass.add(makeUnique<CRectPassElement>(veil));
    veiling = false;
}

// ---- frame ---------------------------------------------------------------

bool isFurnished(const PHLMONITOR& m) {
    for (const auto level : {ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM})
        for (const auto& layer : m->m_layerSurfaceLayers[level])
            if (layer && layer->mapped() && layer->alpha().get(Desktop::View::LS_ALPHA_FADE)->value() > 0.99F) // the host fades it in
                return true;
    return std::ranges::any_of(Desktop::windowState()->windows(), [&](const auto& w) {
        return w && w->mapped() && !w->isHidden() && w->m_monitor == m;
    });
}

void Host::stage(const Event::SRenderStageEvent& event) {
    switch (event.stage) {
        case RENDER_PRE: {
            bare = relocking = relocking && !lockSettled();
            if (locking && event.monitor)
                leave(event.monitor);
            if (auto* const reveal = revealOn(event.monitor))
                advance(*reveal, event.monitor); // its damage belongs to this frame
            frame.open = false;
            if (accenting && event.monitor)
                if (const auto alone = event.monitor->m_solitaryClient.lock())
                    if (const auto* const rule = ruleFor(alone); rule && !rule->excludeFullscreen && !speaks(alone))
                        event.monitor->m_solitaryClient.reset(); // else its buffer goes to the screen as it is
            if (!strict && journaling() && event.monitor) {
                auto& o = output(event.monitor);
                const auto now = event.monitor->m_damage.getBufferDamage(1);
                Output::add(o.sealed, unknown, now);
                o.snapshots.push_front(now);
                if (o.snapshots.size() > Monitor::DAMAGE_RING_PREVIOUS_LEN + 1)
                    o.snapshots.pop_back();
            }
            break;
        }
        case RENDER_BEGIN:
            frame.open = false;
            if (journaling() && event.monitor && event.context)
                begin(event.context->get(), event.monitor);
            break;
        case RENDER_POST_WALLPAPER: shade(event); break;
        case RENDER_PRE_WINDOWS: // once more for every special workspace
        case RENDER_POST_WINDOWS: stack(event); break;
        case RENDER_LAST_MOMENT:
            refocus(event);
            if (frame.open && event.context)
                lastMoment(event.context->get());
            frame.open = false;
            break;
        case RENDER_POST:
            frame.open = false;
            if (event.monitor) {
                std::erase(furnished, event.monitor->m_id);
                if (isFurnished(event.monitor))
                    furnished.push_back(event.monitor->m_id);
            }
            for (const auto& p : frame.planes)
                if (p->fading)
                    if (auto* const b = find(p->binding))
                        damageCards(*b);
            frame.items.clear();
            frame.planes.clear();
            laying.reset();
            if (auto* const reveal = revealOn(event.monitor)) {
                reveal->rehearsed = true;
                if (std::exchange(reveal->resting, false))
                    grow(*reveal);
                if (reveal->moving()) {
                    ++counts.framesRequested;
                    event.monitor->scheduleFrame(Aquamarine::IOutput::AQ_SCHEDULE_ANIMATION);
                }
            }
            break;
        default: break;
    }
}

void Host::begin(Render::CRenderContext& ctx, const PHLMONITOR& m) {
    auto& o = output(m);
    // Nothing gets drawn, so nothing is consumed either.
    if (ctx.m_data.damage.empty())
        return;
    if (!strict) {
        // Later damage, forced repaints and buffers older than our snapshots.
        CRegion rest = ctx.m_data.damage.copy();
        for (const auto& s : o.snapshots)
            rest.subtract(s);
        rest.intersect(box(monitorRect(m)));
        if (!rest.empty())
            Output::add(o.sealed, unknown, rest);
    }
    frame.open = true;
    ++frame.id;
    frame.monitor = m;
    frame.items.clear();
    frame.planes.clear();
    gl.pool.beginFrame();
    if (gl.lumaPending()) {
        collect();
        rearm();
    }
}

std::array<float, 4> sourceBox(Render::CRenderContext&, CSurfacePassElement&, const CBox& target);

// Where the surface of a window lies on the screen. While the window changes its size its picture is stretched, cut
// or continued, not simply fitted into the box.
Mapping mappingOf(CSurfacePassElement& element, const CBox& target) {
    const auto& data = element.m_data;
    const auto& now = data.surface->m_current;
    const Mapping fitted{target.x, target.y, target.w / now.size.x, target.h / now.size.y};
    if (!data.pWindow || !data.mainSurface || now.bufferSize.x < 1 || now.bufferSize.y < 1 || (now.viewport.hasSource && now.transform != WL_OUTPUT_TRANSFORM_NORMAL))
        return fitted;
    const auto uv = sourceBox(g_pHyprRenderer->context(), element, target);
    CBox all{0, 0, 1, 1}; // of the buffer, what the surface is
    if (now.viewport.hasSource)
        all = now.viewport.source.copy().scale(now.scale).scale(Vector2D{1, 1} / now.bufferSize);
    const Vector2D shown{double{uv[2]} - uv[0], double{uv[3]} - uv[1]};
    if (shown.x < 1e-5 || shown.y < 1e-5 || all.w < 1e-5 || all.h < 1e-5)
        return fitted;
    return {target.x + (all.x - uv[0]) / shown.x * target.w, target.y + (all.y - uv[1]) / shown.y * target.h,
            target.w / shown.x * all.w / now.size.x, target.h / shown.y * all.h / now.size.y};
}

// What drawSurface() leaves of a window.
WindowShape shapeOf(const CSurfacePassElement::SRenderData& data, const CBox& target) {
    const auto& look = data.pWindow->presentation();
    const float dimmed = look.notRespondingTint() > 0 ? look.notRespondingTint() : look.dimPercent();
    return {outward(target), data.dontRound ? 0.0F : static_cast<float>(std::max(data.rounding - 1, 0)), data.dontRound ? 2.0F : data.roundingPower, 1.0F - dimmed};
}

float opacityOf(const CSurfacePassElement::SRenderData& data) {
    const auto view = Desktop::View::CWLSurface::fromResource(data.surface);
    return data.alpha * data.fadeAlpha * (view ? view->m_alphaModifier * view->m_overallOpacity : 1.0F);
}

std::shared_ptr<Plane> Host::plane(Binding& b, CSurfacePassElement& element, bool live) {
    const auto& data = element.m_data;
    const auto m = data.pMonitor.lock();
    if (!m || !data.surface)
        return nullptr;
    const auto size = data.surface->m_current.size;
    // Same rounding as the foreground texture, so both share one pixel grid.
    const auto target = element.getTexBox().scale(m->m_scale).round();
    if (size.x < 1 || size.y < 1 || target.w <= 1 || target.h <= 1)
        return nullptr;
    const Mapping map = b.guest ? mappingOf(element, target) : Mapping{target.x, target.y, target.w / size.x, target.h / size.y};
    const float opacity = opacityOf(data);

    auto& o = output(m);
    auto p = std::make_shared<Plane>();
    p->binding = b.id;
    p->frame = live ? frame.id : 0;
    p->order = p->above = frame.items.size();
    p->scene = b.scene;
    if (b.guest) {
        p->window = true;
        p->clip = data.clipBox;
        if (data.pWindow && !data.popup)
            p->shape = shapeOf(data, target);
        if (!live && frame.open)
            b.elsewhere = frame.id;
    }
    p->monitor = m->m_id;
    const auto screen = monitorRect(m);
    const std::size_t cardCount = b.scene->cards.size();
    if (b.tone.active()) {
        p->darkMix = b.tone.darkMix(milliseconds());
        p->fading = live && *p->darkMix != b.tone.target();
    }
    p->views.reserve(cardCount);
    p->blocks.reserve(cardCount);
    p->blockKeys.reserve(cardCount);
    p->islands.reserve(cardCount);
    for (std::size_t i = 0; i < cardCount; ++i) {
        const auto& card = b.scene->cards[i];
        Island island;
        island.lens = makeLens(card, b.scene->profiles[i], b.scene->palette, map, opacity);
        if (p->shape) // the shadow would fall on the rest of the window
            island.lens.shadowPx = island.lens.shadowDropPx = 0, followWindow(island.lens, *p->shape);
        island.paint = paintBox(island.lens, screen);
        if (p->shape)
            island.paint = island.paint.clip(p->shape->box);
        const auto f = lensFootprint(island.paint, screen.x1, screen.y1, island.lens);
        island.key = {{b.id}, card.id, o.epoch, 0, 0, 2, f.tile, f.read};
        View view{.scale = map.scale(), .tint = tintFor(b)};
        const auto state = b.cards.find({p->monitor, card.id});
        if (state != b.cards.end() && state->second.light)
            view.light = *state->second.light;
        else if (strict)
            view.light = lightFor(m, island.lens, restingLight);
        const auto& palette = palettes.get(island.lens.paletteRevision);
        const BlockKey bk{island.lens, island.paint, f.tile, view, p->darkMix, palette.isLight, p->shape, true};
        p->views.push_back(view);
        p->blockKeys.push_back(bk);
        if (state != b.cards.end() && state->second.blockKey.valid && state->second.blockKey == bk) {
            p->blocks.push_back(state->second.shown);
        } else {
            p->blocks.push_back(p->darkMix ? finishBlock(island.lens, island.paint, f.tile, view, *p->darkMix)
                                           : finishBlock(island.lens, palette, island.paint, f.tile, view));
            if (p->shape)
                p->blocks.back() = cutTo(p->blocks.back(), island.paint, *p->shape);
        }
        p->islands.push_back(island);
    }
    return p;
}

bool opticalFormat(const SP<Render::IFramebuffer>& fb, u64& epoch) {
    const auto description = fb->imageDescription();
    if (!description)
        return false;
    epoch = mix(description->id() + 1, fb->m_drmFormat);
    const auto tf = description->value().transferFunction;
    return tf == NColorManagement::CM_TRANSFER_FUNCTION_SRGB || tf == NColorManagement::CM_TRANSFER_FUNCTION_GAMMA22;
}

// How far the picture goes when it is drawn somewhere else at its own size, as a window is for a transformer. None: at another size.
std::optional<Vector2D> shiftOf(Render::CRenderContext& ctx) {
    CBox moved{0, 0, 1024, 1024};
    ctx.m_data.renderModif.applyToBox(moved);
    if (std::abs(moved.w - 1024) > 0.5 || std::abs(moved.h - 1024) > 0.5)
        return std::nullopt;
    return moved.pos().round();
}

// Every element is queued and none has drawn: the one place where a plane can
// still ask for a freshly composed backdrop in the same frame.
void Host::lastMoment(Render::CRenderContext& ctx) {
    const auto m = frame.monitor.lock();
    if (!m)
        return;
    auto& o = output(m);
    const auto screen = box(monitorRect(m));
    u64 format = 0;
    const bool optical = ctx.m_data.currentFB && opticalFormat(ctx.m_data.currentFB, format);

    CRegion base = ctx.m_data.damage.copy().intersect(screen);
    bool hadExtras = false;
    for (const auto& extra : o.extras)
        if (!extra.empty()) {
            base.add(extra);
            hadExtras = true;
        }
    CRegion added;
    scratch.changedGlass.clear();
    counts.frames += !frame.planes.empty();
    grant(m->m_id);
    for (const auto& p : frame.planes) // no glass, then its window keeps the blur it had
        if (p->muted && std::ranges::none_of(std::views::iota(std::size_t{0}, p->islands.size()),
                                             [&](std::size_t i) { return p->below(i) && p->grants[i] == Plane::Grant::granted && optical; }))
            p->muted->m_data.blur = frame.items[p->order].blur = true;

    for (std::size_t index = 0; index < frame.planes.size(); ++index) {
        auto& p = *frame.planes[index];
        auto* const b = find(p.binding);
        auto* const accent = accentOf(p.binding);
        if (!b)
            continue;
        p.plate = !optical;

        CRegion below, own; // own: what an accented window drew itself
        for (const auto& [producer, region] : o.sealed) {
            if (producer == lightOnly)
                continue;
            if (producer & contentBit) {
                const auto item = std::ranges::find(frame.items, producer, [](const auto& i) { return contentOf(static_cast<const CWLSurfaceResource*>(i.id)); });
                const auto at = static_cast<std::size_t>(item - frame.items.begin());
                if (item == frame.items.end() || at < p.order)
                    below.add(region); // or it is gone
                else if (accent && at < p.above)
                    own.add(region);
                continue;
            }
            const auto owner = std::ranges::find(frame.planes, producer, [](const auto& x) { return x->binding; });
            const auto at = static_cast<std::size_t>(owner - frame.planes.begin());
            if (producer == unknown || at < index || owner == frame.planes.end())
                below.add(region);
        }
        for (const auto& [at, region] : scratch.changedGlass)
            below.add(region);
        below.intersect(screen);
        // Native blur under this plane spreads a change inside its own box.
        for (std::size_t i = 0; i < p.order; ++i)
            if (frame.items[i].blur) {
                CRegion spread = below.copy().intersect(box(frame.items[i].bounds));
                if (spread.empty())
                    continue;
                g_pHyprRenderer->expandBlurDamage(spread);
                below.add(spread.intersect(box(frame.items[i].bounds)).intersect(screen));
            }

        fillRects(below, scratch.belowRects);
        fillRects(base, scratch.repairRects);
        CRegion hidden;
        for (std::size_t j = p.order; j < frame.items.size(); ++j)
            if (!frame.items[j].opaque.empty())
                hidden.add(frame.items[j].opaque);
        if (hidden.empty())
            scratch.hiddenRects.clear();
        else
            fillRects(hidden, scratch.hiddenRects);
        for (std::size_t i = 0; i < p.islands.size(); ++i) {
            auto& island = p.islands[i];
            auto& state = b->cards[{p.monitor, island.key.card}];
            state.frame = frame.id;
            island.entry = &state.entry;
            if (!gl.pool.valid(state.entry.levels.lease))
                state.entry.levels = {}; // evicted
            u64 scene = 1;
            for (std::size_t j = 0; j < p.order; ++j)
                if (!frame.items[j].bounds.clip(island.key.read).empty())
                    scene = mix(mix(scene, reinterpret_cast<std::uintptr_t>(frame.items[j].id)), std::bit_cast<u32>(frame.items[j].alpha));
            island.key.planeEpoch = scene;
            island.key.formatEpoch = format;

            const bool visible = optical && (p.window ? p.grants[i] == Plane::Grant::granted : !covers(scratch.hiddenRects, island.paint));
            const bool refused = p.window && p.grants[i] == Plane::Grant::refused, turnedAway = refused && !state.refused;
            state.refused = refused;
            state.visible = visible && !island.paint.empty(); // also at opacity 0, where an opening panel starts
            const bool changed = p.blocks[i] != state.shown || island.paint != state.paint;
            const bool relit = changed && island.paint == state.paint && sameButLight(p.blocks[i], state.shown);
            island.scheduled = plan(state.entry, island.key, island.paint, {scratch.belowRects, scratch.repairRects}, visible, changed);
            if (island.scheduled.work == Work::rebuildAndFinish) {
                ++counts.misses;
                base.add(box(island.scheduled.requireBelow));
                p.exposed = p.exposed || touches(scratch.hiddenRects, island.scheduled.requireBelow);
            } else if (island.scheduled.work == Work::finish) {
                ++counts.hits;
                gl.pool.pin(state.entry.levels.lease);
            } else
                gl.pool.pin(state.entry.levels.lease);
            if (!island.scheduled.invalidate.empty()) {
                const bool rimOnly = relit && island.scheduled.work == Work::finish;
                CRegion touched = rimOnly ? rim(p.blocks[i], island.paint) : CRegion{box(island.scheduled.invalidate)};
                if (!rimOnly && !state.paint.empty())
                    touched.add(box(state.paint));
                base.add(touched);
                added.add(touched);
                if (!rimOnly)
                    scratch.changedGlass.emplace_back(index, CRegion{box(island.scheduled.invalidate)});
            }
            if (!accent && refused && (turnedAway || changed)) { // a plate from now on, or another one
                CRegion touched{box(island.paint)};
                if (!state.paint.empty())
                    touched.add(box(state.paint));
                base.add(touched);
                added.add(touched);
                scratch.changedGlass.emplace_back(index, CRegion{box(island.paint)});
            }
            if (accent && visible && !p.below(i)) {
                auto& glass = accent->glass[{p.monitor, island.key.card}];
                if (island.scheduled.work == Work::rebuildAndFinish || (changed && !relit))
                    glass.stale = Accent::Stale::all;
                else if (changed)
                    glass.stale = std::max(glass.stale, Accent::Stale::rim);
                CRegion drawn = own.copy().intersect(box(island.paint));
                accent->probe = accent->probe || !glass.ready || !drawn.empty();
                if (!drawn.empty()) { // the flat color it is measured by may be another one, for all of the bar
                    base.add(box(island.paint));
                    added.add(box(island.paint));
                    scratch.changedGlass.emplace_back(index, CRegion{box(island.paint)});
                }
            }
            state.shown = p.blocks[i];
            state.blockKey = p.blockKeys[i];
            state.paint = island.paint;
            state.lens = island.lens;
            state.light = p.views[i].light;
            state.turning = false;
        }
    }

    // A card this frame did not show missed the damage we are about to forget.
    for (auto& [id, b] : bindings)
        for (auto& [key, state] : b->cards) {
            if (key.first != m->m_id)
                continue;
            if (state.frame != frame.id) {
                state.entry.dirty = true;
                state.refused = false;
            }
            // Glass of a window nobody sees keeps no memory. It is back within the first frame that shows it. Behind a
            // lock it stays: the windows come back through a transformer, which only shows what is there.
            if (b->guest && b->elsewhere != frame.id && (state.frame != frame.id || !state.visible) && !g_pSessionLockManager->clientLocked()) {
                gl.release(state.entry.levels);
                state.visible = false;
            }
        }
    for (auto& [window, a] : accents) {
        for (auto& [key, state] : a->b.cards)
            if (key.first == m->m_id && state.frame != frame.id)
                state.entry.dirty = true;
        if (a->b.elsewhere != frame.id)
            release(*a, m->m_id);
    }
    for (const auto& [producer, region] : o.sealed)
        ++(producer == unknown ? counts.unknownDamage : counts.ownDamage);
    o.sealed.clear();

    o.extras.push_front(added);
    if (o.extras.size() > Monitor::DAMAGE_RING_PREVIOUS_LEN)
        o.extras.pop_back();

    if (!added.empty() || hadExtras) {
        base.intersect(screen);
        ctx.m_data.damage.add(base);
        ctx.m_data.finalDamage.add(base);
    }
}

void Host::draw(Render::CRenderContext& ctx, Plane& p) {
    auto* const owner = find(p.binding);
    auto* const fb = ctx.m_data.currentFB ? dynamic_cast<Render::GL::CGLFramebuffer*>(ctx.m_data.currentFB.get()) : nullptr;
    const auto texture = fb ? fb->getTexture() : nullptr;
    if (!owner || !texture || ctx.m_data.damage.empty())
        return;
    auto& b = *owner;
    const bool accent = b.id & accentBit;
    const bool still = ctx.m_data.renderModif.modifs.empty() || !ctx.m_data.renderModif.enabled;
    const bool live = p.frame && p.frame == frame.id && still;
    u64 format = 0;
    const auto shift = p.window && !still ? shiftOf(ctx) : std::nullopt;
    if (!live) // a window has glass there only where the optics could make it
        p.plate = !p.window && (!still || !opticalFormat(ctx.m_data.currentFB, format));

    fillRects(ctx.m_data.damage, scratch.damageRects);
    counts.replays += !live;
    if (still) {
        bool anyWork = false;
        for (std::size_t i = 0; i < p.islands.size(); ++i) {
            const auto& island = p.islands[i];
            if ((live && !p.plate && island.scheduled.work == Work::rebuildAndFinish && island.entry) ||
                (p.below(i) && !(live && p.window && p.grants[i] == Plane::Grant::unseen) && touches(scratch.damageRects, island.paint))) {
                anyWork = true;
                break;
            }
        }
        if (!anyWork)
            return;
    }

    const Target target{fb->getFBID(), texture->m_texID, static_cast<i32>(fb->m_size.x), static_cast<i32>(fb->m_size.y),
                        scratch.damageRects, scratch.damageRects};
    StateGuard guard;
    if (live && !p.plate) {
        bool measured = false;
        for (auto& island : p.islands) {
            if (island.scheduled.work != Work::rebuildAndFinish || !island.entry)
                continue;
            island.scheduled.work = Work::finish; // once
            const auto result = fill(gl, *island.entry, island.key, target);
            if (result == Result::ok) {
                gl.pool.pin(island.entry->levels.lease);
                if (b.tone.active() && !accent) // here and nowhere else: no new pyramid, no measurement
                    measured = gl.sampleLuma(island.key, cardBox(island.lens, {0, 0, target.width, target.height}), island.entry->levels.coarse) || measured;
            } else
                ++(result == Result::unavailable ? counts.coverageFailures : counts.fillFailures);
        }
        if (measured && gl.submitLuma(b.id, p.monitor))
            rearm();
    }
    auto to = target;
    if (p.clip.w > 0 && p.clip.h > 0 && !ctx.m_data.renderingTransformedSource) {
        fillRects(ctx.m_data.damage.copy().intersect(p.clip), scratch.clippedRects);
        to.repaint = scratch.clippedRects;
    }
    for (std::size_t i = 0; i < p.islands.size(); ++i) {
        if (!p.below(i)) // waits for the window, see overlay()
            continue;
        if (live && p.window && p.grants[i] == Plane::Grant::unseen)
            continue;
        auto island = p.islands[i];
        gl.view = p.views[i];
        auto block = p.blocks[i];
        Rect tile = island.key.tile;
        Pyramid levels; // none: an opaque, readable plate
        if (!p.plate) {
            // Snapshots and captures reuse the last live backdrop and never fill.
            const CacheEntry* entry = nullptr;
            if (live && island.entry)
                entry = island.entry;
            else if (const auto state = b.cards.find({p.monitor, island.key.card}); state != b.cards.end())
                entry = &state->second.entry;
            // A card may have moved since the last frame, and its layer be gone before the next one. Its last picture then
            // shows what was captured, as long as that reaches under all of it: a plate would flash up in the fade.
            const auto under = cardBox(island.lens, island.paint); // its shadow samples nothing
            const bool reaches = entry && (entry->key.tile == tile || (!live && entry->key.outputEpoch == island.key.outputEpoch && under.clip(entry->key.tile) == under));
            if (reaches && gl.pool.valid(entry->levels.lease) && (!live || !entry->dirty)) {
                levels = entry->levels;
                tile = entry->key.tile;
                block = sampledFrom(block, island.paint, tile);
            }
        }
        if (accent && !levels.lease) // it did not ask for glass, so it does not get a plate either
            continue;
        if (shift) {
            const auto dx = static_cast<i32>(shift->x), dy = static_cast<i32>(shift->y);
            island.paint = {island.paint.x0 + dx, island.paint.y0 + dy, island.paint.x1 + dx, island.paint.y1 + dy};
            block.v[FinishBlock::frame][0] += static_cast<float>(dx);
            block.v[FinishBlock::frame][1] += static_cast<float>(dy);
            (void)gl.finishWithBlock(to, island, levels, block);
        } else if (!still) {
            CBox area{island.lens.x, island.lens.y, island.lens.w, island.lens.h};
            const float before = island.lens.w;
            ctx.m_data.renderModif.applyToBox(area);
            const float scale = before > 0 ? static_cast<float>(area.w) / before : 1.0F;
            island.lens.x = static_cast<float>(area.x);
            island.lens.y = static_cast<float>(area.y);
            island.lens.w = static_cast<float>(area.w);
            island.lens.h = static_cast<float>(area.h);
            island.lens.radius = std::min(island.lens.radius * scale, 0.5F * std::min(island.lens.w, island.lens.h));
            for (float* px : {&island.lens.bevelPx, &island.lens.refractionPx, &island.lens.dispersionPx, &island.lens.shadowPx, &island.lens.shadowDropPx, &gl.view.scale})
                *px *= scale;
            island.paint = paintBox(island.lens, {0, 0, target.width, target.height});
            const auto& lens = island.lens;
            auto shape = p.shape;
            if (shape) {
                CBox window = box(shape->box);
                ctx.m_data.renderModif.applyToBox(window);
                shape->box = outward(window.round());
                shape->radius *= scale;
                island.paint = island.paint.clip(shape->box);
            }
            block = p.darkMix ? finishBlock(lens, island.paint, tile, gl.view, *p.darkMix)
                              : finishBlock(lens, palettes.get(lens.paletteRevision), island.paint, tile, gl.view);
            (void)gl.finishWithBlock(to, island, levels, shape ? cutTo(block, island.paint, *shape) : block);
        } else {
            (void)gl.finishWithBlock(to, island, levels, block);
        }
    }
}

// ---- window accents ------------------------------------------------------

Binding* Host::find(u64 id) const {
    if (auto* const a = accentOf(id))
        return &a->b;
    const auto it = bindings.find(id);
    return it == bindings.end() ? nullptr : it->second.get();
}

Accent* Host::accentOf(u64 id) const {
    if (!(id & accentBit))
        return nullptr;
    const auto it = std::ranges::find_if(accents, [&](const auto& kv) { return kv.second->b.id == id; });
    return it == accents.end() ? nullptr : it->second.get();
}

u64 Host::accentBytes() const {
    u64 bytes = 0;
    for (const auto& [window, a] : accents) {
        bytes += held(a->b);
        for (const auto& [key, glass] : a->glass)
            bytes += glass.texture.bytes();
    }
    return bytes;
}

// Shares out the room for one frame, never what the shell was promised: first to the windows that ask for glass, then to
// those a rule names, which get half of the pool at most. The topmost comes first. Decided by sizes alone and not by what
// is allocated already, so the same windows get the same answer every frame.
void Host::grant(MONITORID monitor) {
    if (std::ranges::none_of(frame.planes, &Plane::window))
        return;
    u64 shell = 0, windows = 0, accented = 0, swap = 0;
    for (const auto& [id, b] : bindings) {
        shell += b->claim;
        if (b->guest)
            windows += held(*b, monitor); // on the other monitors
    }
    for (const auto& [window, a] : accents) {
        accented += held(a->b, monitor);
        for (const auto& [key, glass] : a->glass)
            if (key.first != monitor)
                accented += glass.texture.bytes();
    }
    const u64 limit = gl.pool.limit(), room = limit - std::min(limit, shell);
    const auto share = [&](bool guests) {
        CRegion cover;
        std::size_t j = frame.items.size();
        for (const auto& plane : std::views::reverse(frame.planes)) {
            auto& p = *plane;
            auto* const a = accentOf(p.binding);
            if (!p.window || guests != !a)
                continue;
            p.grants.assign(p.islands.size(), Plane::Grant::unseen);
            if (a)
                a->denied = false;
            const auto decide = [&](std::size_t from, bool below) { // what lies on a window is not covered by it
                while (j > from)
                    cover.add(frame.items[--j].opaque);
                fillRects(cover, scratch.coverRects);
                for (std::size_t i = 0; i < p.islands.size(); ++i) {
                    const auto &t = p.islands[i].key.tile, &r = p.islands[i].paint;
                    if (p.below(i) != below || r.empty() || covers(scratch.coverRects, r))
                        continue;
                    const u64 pyramid = Pool::cost(static_cast<u64>(t.x1 - t.x0), static_cast<u64>(t.y1 - t.y0)),
                              cost = pyramid + (below ? 0 : AccentGlass::cost(r.x1 - r.x0 + 63, r.y1 - r.y0 + 63));
                    // Glass that changes its size needs the new one before it lets go of the old one, as in budget().
                    if (guests ? windows + cost + std::max(swap, pyramid) > room : accented + cost > limit / 2 || windows + accented + cost > room) {
                        p.grants[i] = Plane::Grant::refused;
                        if (a)
                            a->denied = true;
                        continue;
                    }
                    (guests ? windows : accented) += cost;
                    if (guests)
                        swap = std::max(swap, pyramid);
                    p.grants[i] = Plane::Grant::granted;
                }
            };
            if (a)
                decide(p.above, false);
            decide(p.order, true);
        }
    };
    share(true);
    share(false);
}

// Everything, or what the frame that is being planned does not show on one monitor.
void Host::release(Accent& a, std::optional<MONITORID> only) {
    std::erase_if(a.b.cards, [&](auto& kv) {
        if (only && (kv.first.first != *only || (kv.second.frame == frame.id && kv.second.visible)))
            return false;
        gl.release(kv.second.entry.levels);
        if (const auto it = a.glass.find(kv.first); it != a.glass.end()) {
            gl.release(it->second.texture);
            a.glass.erase(it);
        }
        return true;
    });
}

void Host::drop(const Desktop::View::CWindow* window) {
    const auto it = accents.find(window);
    if (it == accents.end())
        return;
    damageCards(it->second->b);
    if (g_pHyprOpenGL)
        g_pHyprOpenGL->makeEGLCurrent();
    release(*it->second);
    gl.forgetLuma(it->second->b.id);
    accents.erase(it);
    trim();
    followPointer();
}

void Host::dropAccents() {
    while (!accents.empty())
        drop(accents.begin()->first);
    verdicts.clear();
    laying.reset();
}

Result Host::setWindowRules(WindowRules&& next) {
    if (next == rules) // a config reload says the same again
        return Result::ok;
    dropAccents();
    rules = std::move(next);
    return followRules() ? Result::ok : Result::unavailable;
}

// After the rules, the switch or the attribution changed.
bool Host::followRules() {
    bool on = enabled && !rules.empty();
    if (on) {
        g_pHyprOpenGL->makeEGLCurrent();
        StateGuard guard;
        if (!gl.prepareAccent() || !gl.prepareCut(1)) {
            Log::logger->log(Log::ERR, "[lumen-glass] window accent shader: {}", gl.error());
            on = false;
        }
    }
    const bool before = std::exchange(accenting, on);
    if (!on)
        dropAccents();
    followContent();
    if (!journaling())
        outputs.clear();
    g_pHyprOpenGL->makeEGLCurrent();
    trim();
    if (on || before)
        for (const auto& m : State::monitorState()->monitors())
            g_pHyprRenderer->damageMonitor(m);
    return on || !enabled || rules.empty();
}

const WindowRule* Host::ruleFor(const PHLWINDOW& w) {
    auto& [known, rule] = verdicts[w.get()];
    if (known != w) {
        known = w;
        const auto it = std::ranges::find_if(rules, [&](const auto& r) { return r.matches(w->metadata().appID()); });
        rule = it == rules.end() ? nullptr : &*it;
    }
    return rule;
}

// Hyprland's own way from a surface to its part of the buffer. It is private, and nothing else would stay the same as it.
using SourceFn = void (Render::IElementRenderer::*)(Render::CRenderContext&, PHLWINDOW, SP<CWLSurfaceResource>, PHLMONITOR, bool, const Vector2D&, const Vector2D&, bool);
SourceFn sourceFn();
template <SourceFn F>
struct Open {
    friend SourceFn sourceFn() { return F; }
};
template struct Open<&Render::IElementRenderer::calculateUVForSurface>;

// The corners of what the element shows, in its texture. As in IElementRenderer::drawSurface.
std::array<float, 4> sourceBox(Render::CRenderContext& ctx, CSurfacePassElement& element, const CBox& target) {
    const auto& data = element.m_data;
    const auto m = data.pMonitor.lock();
    const auto& now = data.surface->m_current;
    const auto& drag = g_layoutManager->dragController();
    const bool resizing = data.pWindow->sizeAnimation()->isBeingAnimated() || (drag->target() && drag->mode() == MBIND_RESIZE);
    const auto near = [](double a, double b) { return std::abs(a - b) < 3; };
    const bool misaligned = std::floor(m->m_scale) != m->m_scale && now.scale == 1 && target.size() != now.bufferSize && near(target.w, now.bufferSize.x) &&
        near(target.h, now.bufferSize.y) && !resizing;
    auto& topLeft = ctx.m_data.primarySurfaceUVTopLeft;
    auto& bottomRight = ctx.m_data.primarySurfaceUVBottomRight;
    const auto before = std::pair{topLeft, bottomRight};
    topLeft = bottomRight = Vector2D(-1, -1);
    (g_pHyprRenderer->elementRenderer().get()->*sourceFn())(ctx, data.pWindow, data.surface, m, data.mainSurface, target.size(), element.getTexBox().size(), misaligned);
    std::array<float, 4> out{0, 0, 1, 1};
    if (topLeft != Vector2D(-1, -1) || bottomRight != Vector2D(-1, -1))
        out = {static_cast<float>(topLeft.x), static_cast<float>(topLeft.y), static_cast<float>(bottomRight.x), static_cast<float>(bottomRight.y)};
    std::tie(topLeft, bottomRight) = before;
    return out;
}

// Asked with the first surface of a window: is there a bar to turn into glass, and which of its surfaces shows it?
std::shared_ptr<Plane> Host::accentPlane(CSurfacePassElement& first, const Render::CRenderPass* pass, bool live) {
    const auto& data = first.m_data;
    const auto& w = data.pWindow;
    const auto m = data.pMonitor.lock();
    const auto* const rule = m && w->mapped() && !w->isHidden() ? ruleFor(w) : nullptr;
    if (!rule || speaks(w) || (rule->excludeFullscreen && concealed(w)))
        return nullptr;
    const auto screen = monitorRect(m);
    const auto window = CBox{data.pos - m->m_position, {data.w, data.h}}.scale(m->m_scale).round();
    const Rect whole{static_cast<i32>(window.x), static_cast<i32>(window.y), static_cast<i32>(window.x + window.w), static_cast<i32>(window.y + window.h)};
    auto p = std::make_shared<Plane>();
    std::vector<std::pair<u32, AccentRect>> cards;
    for (std::size_t i = 0; i < rule->regions.size(); ++i)
        if (const auto r = windowAccentRect(whole, rule->regions[i], m->m_scale); !r.box.clip(screen).empty()) {
            cards.emplace_back(static_cast<u32>(i + 1), r);
            p->regions.push_back(rule->regions[i]);
        }
    if (cards.empty())
        return nullptr;
    // Browsers draw into a subsurface over an empty window. The topmost surface with all of the opaque bars has them.
    const auto keyed = [&] { return std::ranges::contains(p->regions, AccentMode::chromaKey, &WindowRegion::mode); };
    if (keyed())
        w->wlSurface()->resource()->breadthfirst(
        [&](SP<CWLSurfaceResource> s, const Vector2D& offset, void*) {
            const auto& texture = s->m_current.texture;
            if (!texture || !texture->m_texID || s->m_current.size.x < 1 || s->m_current.size.y < 1)
                return;
            auto probe = data;
            probe.localPos = offset;
            probe.texture = texture;
            probe.surface = s;
            probe.mainSurface = s == w->wlSurface()->resource();
            const auto shown = CSurfacePassElement{probe}.getTexBox().scale(m->m_scale).round().expand(2);
            if (!std::ranges::all_of(cards, [&](const auto& c) {
                    const auto& r = c.second.box;
                    return p->below(static_cast<std::size_t>(&c - cards.data())) || (shown.x <= r.x0 && shown.y <= r.y0 && shown.x + shown.w >= r.x1 && shown.y + shown.h >= r.y1);
                }))
                return;
            const bool readable = texture->m_type != Render::TEXTURE_EXTERNAL && texture->m_transform == HYPRUTILS_TRANSFORM_NORMAL;
            p->bar = readable ? s.get() : nullptr;
        },
        nullptr);
    if (!p->bar && keyed()) { // what is transparent can do without
        for (std::size_t i = cards.size(); i-- > 0;)
            if (!p->below(i)) {
                cards.erase(cards.begin() + static_cast<std::ptrdiff_t>(i));
                p->regions.erase(p->regions.begin() + static_cast<std::ptrdiff_t>(i));
            }
        if (cards.empty())
            return nullptr;
    }

    auto& a = accents[w.get()];
    if (!a || a->window != w || a->rule != rule) {
        static u64 ids = 0;
        if (a) { // another window at an old address
            g_pHyprOpenGL->makeEGLCurrent();
            release(*a);
        }
        a = std::make_unique<Accent>();
        a->b.id = ++ids | accentBit;
        a->window = w;
        a->rule = rule;
        // The application has chosen its ink for the bar it drew, so the glass has to be as light or as dark as that.
        // Where nothing is keyed the system's theme is the best guess.
        if (std::ranges::any_of(rule->regions, [](const auto& r) { return r.mode == AccentMode::chromaKey; }))
            a->b.tone.activate(palettes.active().isLight);
        followPointer();
    }
    if (!live && frame.open)
        a->b.elsewhere = frame.id;

    auto& o = output(m);
    p->binding = a->b.id;
    p->frame = live ? frame.id : 0;
    p->order = p->above = frame.items.size();
    p->monitor = m->m_id;
    p->pass = pass;
    p->window = true;
    p->clip = data.clipBox;
    p->shape = shapeOf(data, window);
    const float opacity = opacityOf(data);
    if (a->b.tone.active()) {
        p->darkMix = a->b.tone.darkMix(milliseconds());
        p->fading = live && *p->darkMix != a->b.tone.target();
    }
    p->views.reserve(cards.size());
    p->blocks.reserve(cards.size());
    p->blockKeys.reserve(cards.size());
    p->islands.reserve(cards.size());
    const auto& activePalette = palettes.active();
    for (std::size_t i = 0; i < cards.size(); ++i) {
        const auto& [id, r] = cards[i];
        const auto fixed = [](float v) { return static_cast<Fixed>(std::lround(double{v} * unit)); };
        const Card card{id, 0, 0, fixed(r.width), fixed(r.height), fixed(r.radius), 4 * unit, Style::neutral};
        Island island;
        island.lens = makeLens(card, p->regions[i].profile, 0, {double(r.box.x0), double(r.box.y0), m->m_scale, m->m_scale}, p->below(i) ? opacity : 1.0F);
        island.lens.w = static_cast<float>(r.box.x1 - r.box.x0);
        island.lens.h = static_cast<float>(r.box.y1 - r.box.y0);
        island.lens.shadowPx = island.lens.shadowDropPx = 0; // it would fall on the rest of the window
        followWindow(island.lens, *p->shape);
        island.paint = r.box.clip(screen);
        const auto f = lensFootprint(island.paint, screen.x1, screen.y1, island.lens);
        island.key = {{a->b.id}, id, o.epoch, 0, 0, 2, f.tile, f.read};
        View view{.scale = m->m_scale, .tint = tint};
        const auto state = a->b.cards.find({p->monitor, id});
        if (state != a->b.cards.end() && state->second.light)
            view.light = *state->second.light;
        else if (strict)
            view.light = lightFor(m, island.lens, restingLight);
        const std::optional<WindowShape> blockShape = p->below(i) ? p->shape : (island.lens.windowCorners ? std::optional{WindowShape{island.paint}} : std::nullopt);
        const BlockKey bk{island.lens, island.paint, f.tile, view, p->darkMix, activePalette.isLight, blockShape, true};
        p->views.push_back(view);
        p->blockKeys.push_back(bk);
        if (state != a->b.cards.end() && state->second.blockKey.valid && state->second.blockKey == bk) {
            p->blocks.push_back(state->second.shown);
        } else {
            p->blocks.push_back(p->darkMix ? finishBlock(island.lens, island.paint, f.tile, view, *p->darkMix)
                                           : finishBlock(island.lens, activePalette, island.paint, f.tile, view));
            if (blockShape)
                p->blocks.back() = cutTo(p->blocks.back(), island.paint, *blockShape);
        }
        p->islands.push_back(island);
    }
    return p;
}

void Host::overlay(Render::CRenderContext& ctx, Plane& p) {
    auto* const a = accentOf(p.binding);
    auto* const fb = ctx.m_data.currentFB ? dynamic_cast<Render::GL::CGLFramebuffer*>(ctx.m_data.currentFB.get()) : nullptr;
    const auto texture = fb ? fb->getTexture() : nullptr;
    if (!a || !p.carrier || !texture || ctx.m_data.damage.empty())
        return;
    const auto m = p.carrier->pMonitor.lock();
    const auto w = a->window.lock();
    const auto& picture = p.carrier->texture;
    if (!m || !w || !picture || !picture->m_texID)
        return;
    // A transformer has the window drawn somewhere else, at its own size. Anything else has no glass to show.
    Vector2D shift;
    const bool still = ctx.m_data.renderModif.modifs.empty() || !ctx.m_data.renderModif.enabled;
    if (!still) {
        const auto moved = shiftOf(ctx);
        if (!moved)
            return;
        shift = *moved;
    }
    const bool live = p.frame && p.frame == frame.id && still && !p.plate;

    CSurfacePassElement element{*p.carrier};
    const auto& data = element.m_data;
    const auto shown = element.getTexBox().scale(m->m_scale).round();
    if (shown.w <= 1 || shown.h <= 1)
        return;
    const auto uv = sourceBox(ctx, element, shown);
    const float opacity = opacityOf(data);
    const auto shape = shapeOf(data, shown);
    const auto f = [](double v) { return static_cast<float>(v); };

    const Target target{fb->getFBID(), texture->m_texID, static_cast<i32>(fb->m_size.x), static_cast<i32>(fb->m_size.y), {}, {}};
    CRegion open = ctx.m_data.damage.copy();
    if (!ctx.m_data.renderingTransformedSource && data.clipBox.w > 0 && data.clipBox.h > 0)
        open.intersect(data.clipBox);
    std::optional<StateGuard> guard;
    const auto ensureGuard = [&] {
        if (!guard)
            guard.emplace();
    };
    bool measured = false, keyed = false;
    for (std::size_t i = 0; i < p.islands.size(); ++i) {
        if (p.below(i))
            continue;
        const auto& island = p.islands[i];
        const auto& region = p.regions[i];
        const std::pair key{p.monitor, island.key.card};
        const auto it = a->glass.find(key);
        if (it == a->glass.end())
            continue;
        auto& glass = it->second;
        if (live && glass.stale != Accent::Stale::none && island.entry && !island.entry->dirty && gl.pool.valid(island.entry->levels.lease)) {
            ensureGuard();
            const Rect whole{0, 0, island.paint.x1 - island.paint.x0, island.paint.y1 - island.paint.y0};
            auto turned = rimRegion(p.blocks[i], island.paint);
            for (auto& r : turned)
                r = {r.x0 - island.paint.x0, r.y0 - island.paint.y0, r.x1 - island.paint.x0, r.y1 - island.paint.y0};
            gl.view = p.views[i];
            const bool rimOnly = glass.stale == Accent::Stale::rim && glass.ready;
            if (gl.renderAccent(glass.texture, island, island.entry->levels, p.blocks[i], rimOnly ? Region{turned} : Region{&whole, 1}) == Result::ok) {
                glass.stale = Accent::Stale::none;
                glass.ready = true;
            } else {
                glass.ready = glass.ready && glass.texture.texture;
                ++counts.fillFailures;
            }
        }
        const auto state = a->b.cards.find(key);
        if (state == a->b.cards.end())
            continue;
        const bool needProbe = live && a->probe;
        const bool canDraw = glass.ready && state->second.paint == island.paint && (!a->b.tone.active() || a->b.tone.resolved() || a->blind);
        const Rect at{island.paint.x0 + static_cast<i32>(shift.x), island.paint.y0 + static_cast<i32>(shift.y),
                      island.paint.x1 + static_cast<i32>(shift.x), island.paint.y1 + static_cast<i32>(shift.y)};
        CRegion part;
        if (canDraw) {
            part = open.copy().intersect(box(at));
            open.subtract(box(at)); // where two of them meet the first one stays
        }
        if (!needProbe && part.empty())
            continue;
        const auto x = [&](double v) { return f(v + shift.x); };
        const auto y = [&](double v) { return f(v + shift.y); };
        const auto& l = island.lens;
        AccentBlock block;
        block.v[AccentBlock::card] = {x(l.x + 0.5 * l.w), y(l.y + 0.5 * l.h), 0.5F * l.w, 0.5F * l.h};
        block.v[AccentBlock::shape] = {l.radius, l.power, region.tolerance, region.strength};
        block.v[AccentBlock::content] = {x(shown.x), y(shown.y), f(shown.w), f(shown.h)};
        block.v[AccentBlock::uvBox] = uv;
        block.v[AccentBlock::windowBox] = block.v[AccentBlock::content];
        block.v[AccentBlock::cut] = {shape.radius, shape.power, opacity, shape.light};
        block.v[AccentBlock::style] = {region.edge == Edge::left ? 1.0F : region.edge == Edge::right ? 2.0F : 0.0F,
                                       picture->m_type == Render::TEXTURE_RGBX || picture->m_opaque ? 1.0F : 0.0F, static_cast<float>(l.windowCorners), m->m_scale};
        block.v[AccentBlock::glassAt] = {x(island.paint.x0), y(island.paint.y0), 1.5F, 0.12F};
        block.v[AccentBlock::ink] = {p.darkMix ? *p.darkMix : palettes.active().isLight ? 0.0F : 1.0F, data.fadeAlpha > 0 ? opacity / data.fadeAlpha : 0.0F, data.fadeAlpha, 0};
        if (needProbe) {
            ensureGuard();
            keyed = true;
            measured = gl.sampleAccent(island.key.card, picture->m_texID, block) || measured;
        }
        if (part.empty())
            continue;
        ensureGuard();
        fillRects(part, scratch.damageRects);
        auto to = target;
        to.repaint = scratch.damageRects;
        if (gl.drawAccent(to, std::span{&at, 1}, picture->m_texID, glass.texture, block) != Result::ok)
            ++counts.fillFailures;
    }
    if (keyed) {
        a->probe = false;
        a->blind = !(measured && gl.submitLuma(a->b.id, p.monitor));
        if (!a->blind)
            rearm();
    }
}

// ---- windows after an unlock ---------------------------------------------

Growing* growing(const PHLWINDOW& w) {
    const auto& list = w->effects().transformers();
    return list ? list->get<Growing>() : nullptr;
}

Render::SWindowTransformBuffer Growing::transform(Render::CRenderContext&, const Render::SWindowTransformBuffer& in,
                                                  const Render::SWindowTransformContext& context) {
    if (done || context.standalone || context.renderingSnapshot || !context.monitor || !in.framebuffer)
        return in;
    const double px = context.monitor->m_scale;
    // `in.box` is what the picture covers, whole pixels. Where the window's own box goes, it goes as well.
    const auto from = context.currentBox.copy().scale(px), to = apply(context.currentBox).scale(px);
    return {in.framebuffer, {to.middle() + (in.box.pos() - from.middle()) * scale, in.box.size() * scale}, true};
}

PHLLS curtainOn(const PHLMONITOR& m) {
    for (const auto& layer : m->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY])
        if (layer && layer->mapped() && layer->m_namespace == curtainName && layer->m_layerSurface)
            return layer.lock();
    return {};
}

// Hyprland draws no windows any more
bool lockSettled() {
    return g_pSessionLockManager->clientLocked() || g_pSessionLockManager->shallConsiderLockMissing();
}

// Keys and clicks are locked away from now on, but until the lock has a picture
// Hyprland still draws the desktop, and only then says that it is locked. That is
// the time to leave in. Not for a lock that takes over from another one, as after
// a lock screen that died: Hyprland draws the desktop there, too, but whoever comes
// back to a locked screen shall see nothing of the session.
void Host::locked() {
    relocking = g_pSessionLockManager->isSessionLocked(); // for this lock it says so later
    locking = !relocking;
}

// What may be seen before a relock has its picture: the wallpaper, and the lock itself.
bool Host::harmless(IPassElement& element) const {
    if (element.type() == EK_CLEAR || veiling)
        return true;
    if (element.type() != EK_SURFACE || std::strcmp(element.passName(), "CSurfacePassElement"))
        return false;
    const auto& data = static_cast<CSurfacePassElement&>(element).m_data;
    return data.pLS ? data.pLS->m_layer == ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND : g_pSessionLockManager->isSurfaceSessionLock(data.surface);
}

// Once os-lock has hung its curtain. Without one the lock simply covers the desktop.
void Host::leave(const PHLMONITOR& m) {
    if (lockSettled()) {
        locking = false;
        settleAll();
        return;
    }
    auto* const reveal = revealOn(m);
    if ((reveal && reveal->leaving) || !curtainOn(m))
        return;
    if (reveal) // the last unlock was just now
        settle(*reveal);
    gather(m, true);
}

// The lock is about to open. Until the curtain clears the windows wait, unseen.
void Host::unlocked() {
    locking = relocking = false;
    settleAll();
    if (!g_pSessionLockManager->clientLocked()) // it never covered them
        return;
    for (const auto& m : State::monitorState()->monitors())
        gather(m, false);
}

void Host::gather(const PHLMONITOR& m, bool leaving) {
    Reveal* reveal{};
    for (const auto& w : Desktop::windowState()->windows()) { // from the back to the front
        if (!w || w->m_monitor != m || !w->mapped() || w->isHidden() || !g_pHyprRenderer->shouldRenderWindow(w, m))
            continue;
        if (!reveal) {
            reveal = reveals.emplace_back(std::make_unique<Reveal>()).get();
            reveal->monitor = m;
            reveal->leaving = leaving;
            if (leaving) {
                reveal->rehearsed = true;
                reveal->pose = {};
            }
            if (const auto curtain = curtainOn(m))
                if (const auto surface = curtain->m_layerSurface->m_surface.lock()) {
                    reveal->curtain = curtain;
                    reveal->lifting = surface->m_events.commit.listen([reveal] { reveal->lifted = true; });
                }
        }
        const auto box = w->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
        const Vector2D middle = m->m_position + m->m_size / 2.0;
        const auto reach = [](double low, double size, double at, double half) { return std::max(at - low, low + size - at) / half; };
        reveal->out = std::max({reveal->out, reach(box.x, box.w, middle.x, m->m_size.x / 2.0), reach(box.y, box.h, middle.y, m->m_size.y / 2.0)});
        reveal->windows.emplace_back(w);
        reveal->resting = reveal->resting || (!leaving && (speaks(w) || (accenting && ruleFor(w))));
    }
    if (reveal && !reveal->resting)
        grow(*reveal);
}

// From now on they are drawn as pictures. A picture shows glass, but only the glass there is: none can be made in it,
// since what lies behind the window is not there. So with glass on a window the first frame, which nobody sees, draws
// them all without this, at their place, and every glass is made from what will be behind it in the end.
void Host::grow(Reveal& r) {
    for (std::size_t i = 0; i < r.windows.size(); ++i)
        if (const auto w = r.windows[i].lock()) {
            w->effects().transformers()->emplace<Growing>();
            if (auto* const picture = growing(w)) {
                picture->before = r.windows.size() - 1 - i;
                picture->scale = r.pose.scale;
            }
        }
}

Reveal* Host::revealOn(const PHLMONITOR& m) const {
    const auto it = std::ranges::find_if(reveals, [&](const auto& r) { return r->monitor == m; });
    return m && it != reveals.end() ? it->get() : nullptr;
}

void Host::advance(Reveal& r, const PHLMONITOR& m) {
    m->m_solitaryClient.reset(); // a fullscreen window does not cover the screen yet
    r.behind.reset();
    r.backdrop.reset(); // of a frame that was given up half way
    r.stacking = false;
    const auto curtain = r.curtain.lock();
    if (!r.lifted && curtain && curtain->mapped())
        return;
    const auto now = Time::steadyNow();
    if (!r.began)
        r.began = now;
    const double seconds = std::chrono::duration<double>(now - *r.began).count();
    if (!r.leaving && seconds >= reveal::total)
        return settle(r); // and that is the end of `r`
    if (r.leaving && !r.drawn()) // gone, and so it stays until the lock covers everything
        return;
    const double before = r.pose.alpha;
    r.pose = r.leaving ? reveal::leaving::pose(seconds) : reveal::pose(seconds, r.out);
    if (std::min(before, r.pose.alpha) < 1.0 || r.pose.defocus > 0.0) // the fade or defocus covers the whole monitor
        g_pHyprRenderer->damageMonitor(m);
    for (const auto& ref : r.windows) {
        const auto w = ref.lock();
        auto* const picture = w ? growing(w) : nullptr;
        if (!picture)
            continue;
        g_pHyprRenderer->damageWindow(w);
        picture->towards = m->m_position + m->m_size / 2.0 - w->getFullWindowBoundingBox().middle();
        picture->scale = r.leaving ? reveal::leaving::scale(seconds, picture->before) : reveal::scale(seconds, picture->before);
        g_pHyprRenderer->damageWindow(w);
    }
}

// Back to how Hyprland draws them, with nothing of this left on the windows.
void Host::settle(Reveal& r) {
    for (const auto& ref : r.windows)
        if (const auto w = ref.lock())
            if (auto* const picture = growing(w)) {
                g_pHyprRenderer->damageWindow(w);
                picture->done = true;
                w->effects().transformers()->removeInactive();
                g_pHyprRenderer->damageWindow(w);
            }
    std::erase_if(reveals, [&](const auto& other) { return other.get() == &r; });
}

void Host::settleAll() {
    while (!reveals.empty())
        settle(*reveals.back());
}

// Around everything between the bottom layers and the bar.
void Host::stack(const Event::SRenderStageEvent& event) {
    auto* const reveal = revealOn(event.monitor);
    auto& ctx = g_pHyprRenderer->context();
    if (!reveal || !event.context || &event.context->get() != &ctx)
        return;
    const auto add = [&](bool above) {
        UP<IPassElement> element = makeUnique<Fade>(reveal->backdrop, above);
        hooks::add.original<hooks::AddFn>()(&ctx.m_pass, std::move(element));
    };
    if (event.stage == RENDER_PRE_WINDOWS && !reveal->stacking) {
        reveal->stacking = true;
        if ((reveal->pose.alpha < 1.0 || (reveal->leaving && reveal->pose.defocus > 0.0)) && reveal->drawn()) {
            // Only if the curtain comes as well, which ends it
            const bool layered = reveal->leaving && reveal->pose.defocus > 0.0 && curtainOn(event.monitor);
            reveal->backdrop = std::make_shared<Reveal::Backdrop>(nullptr, 1.0 - reveal->pose.alpha, layered, !reveal->behind);
            if (layered && !reveal->behind)
                reveal->behind = reveal->backdrop;
            add(false);
        }
    } else if (event.stage == RENDER_POST_WINDOWS) {
        if (reveal->backdrop)
            add(true);
        reveal->backdrop.reset();
        reveal->stacking = false;
    }
}

// Its picture has glass below it, in place of Hyprland's blur, as the window itself has at rest: see hkAdd and lastMoment.
bool Host::unblurred(const PHLWINDOW& w) const {
    if (speaks(w))
        return true;
    const auto it = accents.find(w.get());
    return it != accents.end() && std::ranges::any_of(it->second->b.cards, [&](const auto& kv) {
        const auto i = kv.first.second - 1; // as in accentPlane
        const auto& regions = it->second->rule->regions;
        return i < regions.size() && regions[i].mode == AccentMode::alpha && gl.pool.valid(kv.second.entry.levels.lease);
    });
}

// Blur and popups are not part of a window's picture, so they follow it here.
// False: there is nothing to see of the windows yet, nor of what comes with them.
bool Host::seen(IPassElement& element) const {
    const auto& data = g_pHyprRenderer->context().m_data;
    const auto* const reveal = revealOn(data.pMonitor.lock());
    if (!reveal || !reveal->stacking)
        return true;
    if (!reveal->drawn())
        return false;
    const auto w = data.currentWindow.lock();
    const auto* const picture = w ? growing(w) : nullptr;
    if (!picture)
        return true;
    if (element.type() == EK_TRANSFORMED_WINDOW) {
        auto& window = static_cast<CTransformedWindowPassElement&>(element).m_data;
        window.blurA *= static_cast<float>(reveal->pose.blur);
        window.blur = window.blur && (reveal->pose.blur > 0.0 || !reveal->rehearsed) && !unblurred(w);
    } else if (element.type() == EK_SURFACE) {
        auto& popup = static_cast<CSurfacePassElement&>(element).m_data;
        const auto middle = w->getFullWindowBoundingBox().middle();
        popup.pos = middle + picture->towards * (1.0 - picture->scale) + (popup.pos - middle) * picture->scale;
    }
    return true;
}

// Once a frame, below os-lock's cover. While the windows fade all of the monitor is damaged, so all of it is there to be blurred.
UP<IPassElement> Host::defocus(IPassElement& element) const {
    if (element.type() != EK_SURFACE || std::strcmp(element.passName(), "CSurfacePassElement"))
        return {};
    const auto m = g_pHyprRenderer->context().m_data.pMonitor.lock();
    auto* const reveal = revealOn(m);
    const auto& layer = static_cast<CSurfacePassElement&>(element).m_data.pLS;
    if (!reveal || !reveal->behind)
        return {};
    if (layer && layer->m_namespace == curtainName)
        return makeUnique<Defocus>(std::exchange(reveal->behind, nullptr), static_cast<float>(reveal->pose.defocus * m->m_scale));
    // Hyprland's own blur takes the alpha below it along, which is not a picture's now. Nobody sees that it is missing.
    static_cast<CSurfacePassElement&>(element).m_data.blur = false;
    return {};
}

// The cover did not come after all. What was queued ends up on the screen all the same, as sharp as it is.
void Host::refocus(const Event::SRenderStageEvent& event) const {
    auto* const reveal = revealOn(event.monitor);
    auto& ctx = g_pHyprRenderer->context();
    if (!reveal || !reveal->behind || !event.context || &event.context->get() != &ctx)
        return;
    UP<IPassElement> element = makeUnique<Defocus>(std::exchange(reveal->behind, nullptr), 0.0F);
    hooks::add.original<hooks::AddFn>()(&ctx.m_pass, std::move(element));
}

// ---- control -------------------------------------------------------------

Result Host::configure(const OptionsV1& o) {
    if (invalidReason(o))
        return Result::invalid;
    g_pHyprOpenGL->makeEGLCurrent();
    gl.pool.beginFrame(); // no frame is open here: the last one's leases may go too
    gl.pool.setLimit(u64{o.budgetMiB} << 20);
    if (!o.enabled) {
        shim->withdraw();
        enabled = false;
        for (auto& [id, b] : bindings)
            clear(*b, b->scene ? std::optional<u32>{5} : std::nullopt);
        (void)followRules();
        return Result::ok;
    }
    if (!enabled) {
        StateGuard guard;
        if (!gl.prepare(0) || !gl.prepare(1)) {
            Log::logger->log(Log::ERR, "[lumen-glass] shader: {}", gl.error());
            return Result::unavailable;
        }
        if (shim->publish(g_pCompositor->m_wlDisplay))
            return Result::unavailable;
        enabled = true;
        (void)followRules(); // the shell has its glass even when the windows get none
    }
    return Result::ok;
}

Result Host::setPalette(Palette&& p) {
    if (invalidReason(p))
        return Result::invalid;
    const u64 before = palettes.activeToken();
    if (palettes.publish(std::move(p)) != before) // colors only, the pyramids stay
        for (auto& [id, b] : bindings)
            if (b->scene) {
                adapt(*b);
                damageCards(*b);
            }
    if (palettes.activeToken() != before)
        for (auto& [window, a] : accents) {
            if (a->b.tone.active())
                changed(a->b, a->b.tone.follow(palettes.active().isLight, milliseconds()));
            damageCards(a->b);
        }
    return Result::ok;
}

void Host::stats(Stats& out) {
    const auto n = [&](const char* name, u64 v) { out.push_back({name, {Stat::Kind::integer, v, {}}}); };
    const auto t = [&](const char* name, std::string v) { out.push_back({name, {Stat::Kind::text, 0, std::move(v)}}); };
    n("d1", gl.counters.d1);
    n("d2", gl.counters.d2);
    n("finish", gl.counters.finish);
    n("finish_pixels", gl.counters.pixels);
    n("plates", gl.counters.plates);
    n("gl_errors", gl.counters.errors);
    n("cache_hits", counts.hits);
    n("cache_misses", counts.misses);
    n("pool_bytes", gl.pool.bytes());
    n("pool_peak", gl.pool.peak());
    n("pool_limit", gl.pool.limit());
    n("pool_leases", gl.pool.leases());
    n("allocations", gl.pool.allocations());
    n("evictions", gl.pool.evictions());
    n("bindings", bindings.size());
    n("active_surfaces", bySurface.size());
    u64 cards = 0, guests = 0, denied = 0;
    for (const auto& [surface, b] : bySurface) {
        cards += b->scene->cards.size();
        guests += b->guest;
        denied += b->denied();
    }
    n("active_cards", cards);
    n("window_surfaces", guests); // of them, those of windows and their popups
    n("window_denied", denied);   // without room for all of their glass
    n("frames", counts.frames);
    n("frames_requested", counts.framesRequested);
    n("timers", timer && timer->armed()); // right now, 0 at rest
    n("wakeups", counts.wakeups);         // how often it went off so far
    n("luma_reads", gl.counters.lumaReads);
    n("adaptive_flips", counts.adaptiveFlips);
    n("looked_ahead", counts.lookedAhead);
    u64 islands = 0;
    for (const auto& [window, a] : accents)
        islands += static_cast<u64>(std::ranges::count_if(a->b.cards, [](const auto& kv) { return kv.second.visible; }));
    n("window_rules", rules.size());
    n("window_accent_islands", islands);             // on a screen right now
    n("window_accent_draws", gl.counters.accents);   // laid over their windows
    n("window_accent_glasses", gl.counters.glasses); // finished, whole or only their rims
    n("wallpaper_shades", counts.shades); // how often one changed
    std::string shades; // of each monitor, in thousandths: whoever shows the wallpaper elsewhere takes it from here
    for (const auto& w : wallpapers)
        if (const auto m = w->monitor.lock(); m && w->layer && w->brightness)
            shades += (shades.empty() ? "" : " ") + m->m_name + "=" + std::to_string(enabled && shading ? std::lround(w->shade * 1000) : 0);
    t("wallpaper_shade", shades);
    n("damage_unknown", counts.unknownDamage);
    n("damage_own", counts.ownDamage);
    n("coverage_failures", counts.coverageFailures);
    n("fill_failures", counts.fillFailures);
    n("defocus_frames", counts.defocused);       // on the way into a lock, with the windows and the bar out of focus
    n("defocus_unblurred", counts.undefocused); // that should have been, and were not
    n("replays", counts.replays);
    n("light_events", counts.lightEvents);
    n("light_turns", counts.lightTurns);
    n("blur_suppressed", counts.blurSuppressed);
    n("frame_markers", counts.frameMarkers);
    n("plain_commits", counts.plainCommits);
    n("prepared", counts.prepared);
    n("activated", counts.activated);
    n("rejected", counts.rejected);
    n("revoked", counts.revoked);
    t("attribution", strict ? "strict" : "degraded");
    t("palette", palettes.active().revision);
    t("mode", palettes.active().isLight ? "light" : "dark");
    out.push_back({"enabled", {Stat::Kind::boolean, enabled, {}}});
    out.push_back({"adaptive", {Stat::Kind::boolean, adaptive, {}}});
    out.push_back({"glass_tint", {Stat::Kind::real, 0, {}, tint}});
}

void Host::forget(const PHLMONITOR& m) {
    if (auto* const reveal = revealOn(m))
        settle(*reveal);
    g_pHyprOpenGL->makeEGLCurrent();
    for (auto& [id, b] : bindings)
        std::erase_if(b->cards, [&](auto& kv) {
            if (kv.first.first != m->m_id)
                return false;
            gl.release(kv.second.entry.levels);
            return true;
        });
    for (auto& [window, a] : accents) {
        for (auto& [key, state] : a->b.cards)
            state.visible = state.visible && key.first != m->m_id;
        release(*a, m->m_id);
    }
    std::erase(furnished, m->m_id); // it comes back under the same number, and empty
    std::erase_if(wallpapers, [&](const auto& w) { return w->monitor == m; });
    std::erase_if(outputs, [&](const auto& o) { return o->ring == &m->m_damage; });
}

void Host::forgetClosed() {
    std::vector<const Desktop::View::CWindow*> gone;
    for (const auto& [window, a] : accents)
        if (!a->window.lock())
            gone.push_back(window);
    for (const auto* const window : gone)
        drop(window);
    std::erase_if(verdicts, [](const auto& kv) { return !kv.second.first.lock(); });
}

void Host::shutdown() {
    rules.clear();
    accenting = false;
    dropAccents();
    // Clients first: the shim revokes, goes inert and forgets this library.
    for (auto& [id, b] : bindings)
        clear(*b, std::nullopt);
    shim->stop();
    if (timer && g_pEventLoopManager)
        g_pEventLoopManager->removeTimer(timer);
    timer.reset();
    pointer.reset();
    listeners.clear();
    wallpapers.clear();
    settleAll(); // Hyprland must not keep a transformer whose code goes away
    bindings.clear();
    if (g_pHyprRenderer)
        for (const auto* const name : {underlayName, overlayName, fadeName, defocusName})
            g_pHyprRenderer->context().m_pass.removeAllOfType(name);
    frame.planes.clear();
    if (g_pHyprOpenGL)
        g_pHyprOpenGL->makeEGLCurrent();
}

// ---- startup checks ------------------------------------------------------

std::string runningBuildId() {
    std::string id;
    dl_iterate_phdr(
        [](dl_phdr_info* info, std::size_t, void* out) {
            for (int i = 0; i < info->dlpi_phnum; ++i) {
                const auto& ph = info->dlpi_phdr[i];
                if (ph.p_type != PT_NOTE)
                    continue;
                const auto* p = reinterpret_cast<const unsigned char*>(info->dlpi_addr + ph.p_vaddr);
                const auto* const end = p + ph.p_memsz;
                while (p + sizeof(ElfW(Nhdr)) <= end) {
                    ElfW(Nhdr) note;
                    std::memcpy(&note, p, sizeof note);
                    const auto* const name = p + sizeof note;
                    const auto* const desc = name + ((note.n_namesz + 3) & ~3U);
                    if (desc + note.n_descsz > end)
                        break;
                    if (note.n_type == NT_GNU_BUILD_ID && note.n_namesz == 4 && !std::memcmp(name, "GNU", 4))
                        for (u32 k = 0; k < note.n_descsz; ++k)
                            *static_cast<std::string*>(out) += std::format("{:02x}", desc[k]);
                    p = desc + ((note.n_descsz + 3) & ~3U);
                }
            }
            return 1; // the first object is the executable
        },
        &id);
    return id;
}

// One resident copy per process, shared by every later load of this plugin.
const lumen_glass_shim_api* loadShim() {
    if (auto* known = dlsym(RTLD_DEFAULT, LUMEN_GLASS_SHIM_SYMBOL))
        return static_cast<const lumen_glass_shim_api*>(known);
    int fd = memfd_create("lumen-glass-shim", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    const auto size = static_cast<std::size_t>(lumenShimEnd - lumenShimStart);
    for (std::size_t done = 0; fd >= 0 && done < size;) {
        const auto n = write(fd, lumenShimStart + done, size - done);
        if (n <= 0) {
            close(fd);
            return nullptr;
        }
        done += static_cast<std::size_t>(n);
    }
    // glibc identifies libraries by path. Find a descriptor number that no
    // library loaded this way has used before.
    for (int attempt = 0; fd >= 0 && attempt < 64; ++attempt) {
        const auto path = std::format("/proc/self/fd/{}", fd);
        if (void* taken = dlopen(path.c_str(), RTLD_NOW | RTLD_NOLOAD)) {
            dlclose(taken);
            const int next = fcntl(fd, F_DUPFD_CLOEXEC, fd + 1);
            close(fd);
            fd = next;
            continue;
        }
        void* const library = dlopen(path.c_str(), RTLD_NOW | RTLD_GLOBAL | RTLD_NODELETE);
        close(fd);
        return library ? static_cast<const lumen_glass_shim_api*>(dlsym(library, LUMEN_GLASS_SHIM_SYMBOL)) : nullptr;
    }
    if (fd >= 0)
        close(fd);
    return nullptr;
}

const lumen_glass_shim_events events{
    .created = [](void* h, u64 id, wl_resource* surface, u32 version) { static_cast<Host*>(h)->created(id, surface, version); },
    .destroyed = [](void* h, u64 id) { static_cast<Host*>(h)->destroyed(id); },
    .set_profile = [](void* h, u64 id, u32 card, u32 profile, const char* palette) {
        static_cast<Host*>(h)->setProfile(id, card, profile, palette);
    },
    .replace = [](void* h, u64 id, u64 serial, u32 phase, i32 width, i32 height, const void* cards, std::size_t bytes) {
        static_cast<Host*>(h)->replace(id, serial, phase, width, height, cards, bytes);
    },
};

void setAttribution(void* h, bool on) noexcept {
    auto& self = *static_cast<Host*>(h);
    if (self.attribution == on)
        return;
    self.attribution = on;
    self.outputs.clear();
    for (auto& [id, b] : self.bindings)
        for (auto& [key, state] : b->cards)
            state.entry.dirty = true;
    for (auto& [window, a] : self.accents)
        for (auto& [key, state] : a->b.cards)
            state.entry.dirty = true;
    if (on)
        self.strict = hooks::installAttribution();
    else {
        for (auto* hook : {&hooks::commit, &hooks::damage, &hooks::transaction})
            hooks::remove(*hook);
        self.strict = false;
    }
    self.followContent();
    if (self.accenting)
        (void)self.followRules();
}

void start() {
    if (std::strcmp(__hyprland_api_get_hash(), __hyprland_api_get_client_hash()))
        throw std::runtime_error("[lumen-glass] built for another Hyprland ABI, rebuild it");
    if (runningBuildId() != LUMEN_HOST_BUILD_ID)
        throw std::runtime_error("[lumen-glass] built for another Hyprland binary, rebuild it");
    if (!g_pHyprOpenGL || !g_pHyprRenderer || !g_pCompositor || !g_pSessionLockManager)
        throw std::runtime_error("[lumen-glass] needs the GLES renderer");
    if (!(shim = loadShim()))
        throw std::runtime_error("[lumen-glass] could not load the protocol library");
    if (!hooks::install(hooks::add, reinterpret_cast<void*>(&hooks::hkAdd)))
        throw std::runtime_error("[lumen-glass] CRenderPass::add is not available, another plugin (hyprglass?) may own it");
    if (!hooks::verifyAdd())
        throw std::runtime_error("[lumen-glass] the render pass hook does not respond");

    auditErrors = std::getenv("LUMEN_GLASS_AUDIT") != nullptr; // the nested tests set it
    host = std::make_unique<Host>();
    host->strict = hooks::installAttribution();
    auto& bus = Event::bus()->m_events;
    host->listeners.push_back(bus.render.stage.listen([](const Event::SRenderStageEvent& e) {
        if (host)
            host->stage(e);
    }));
    host->listeners.push_back(g_pSessionLockManager->m_events.lock.listen([] {
        if (host)
            host->locked();
    }));
    host->listeners.push_back(g_pSessionLockManager->m_events.unlock.listen([] {
        if (host)
            host->unlocked();
    }));
    const auto forget = [](PHLMONITOR m) {
        if (host && m)
            host->forget(m);
    };
    host->listeners.push_back(bus.monitor.removed.listen(forget));
    host->listeners.push_back(bus.monitor.destroyMon.listen(forget));

    // A window that closes is still drawn once, for the picture that fades out. The frame after that lets go of its glass.
    host->listeners.push_back(bus.window.destroy.listen([](const PHLWINDOWREF&) {
        if (host)
            host->forgetClosed();
    }));
    host->listeners.push_back(bus.window.fullscreen.listen([](const PHLWINDOW& w) {
        if (host)
            host->conceal(w);
    }));
    host->listeners.push_back(bus.window.class_.listen([](const PHLWINDOW& w) {
        if (!host || !host->accenting)
            return;
        host->verdicts.erase(w.get());
        host->drop(w.get());
        g_pHyprRenderer->damageWindow(w);
    }));

    luaHost.instance = host.get();
    luaHost.configure = [](void* h, const OptionsV1* o) noexcept -> u32 {
        try {
            return static_cast<u32>(static_cast<Host*>(h)->configure(*o));
        } catch (...) { return static_cast<u32>(Result::unavailable); }
    };
    luaHost.ready = [](void* h) noexcept -> u32 { return static_cast<Host*>(h)->enabled; };
    luaHost.setPalette = [](void* h, Palette&& p) noexcept {
        try {
            return static_cast<Host*>(h)->setPalette(std::move(p));
        } catch (...) { return Result::unavailable; }
    };
    luaHost.setWindowRules = [](void* h, WindowRules&& rules) noexcept {
        try {
            return static_cast<Host*>(h)->setWindowRules(std::move(rules));
        } catch (...) { return Result::unavailable; }
    };
    luaHost.setAttribution = setAttribution;
    luaHost.setAdaptive = [](void* h, bool on) noexcept { static_cast<Host*>(h)->setAdaptive(on); };
    luaHost.setShading = [](void* h, bool on) noexcept { static_cast<Host*>(h)->setShading(on); };
    luaHost.setGlassTint = [](void* h, double tint) noexcept { static_cast<Host*>(h)->setGlassTint(tint); };
    luaHost.setToneSets = [](void* h, ToneSets&& sets) noexcept { static_cast<Host*>(h)->setToneSets(std::move(sets)); };
    luaHost.setClearLayers = [](void* h, ClearLayers&& layers) noexcept { static_cast<Host*>(h)->setClearLayers(std::move(layers)); };
    luaHost.stats = [](void* h, Stats& out) { static_cast<Host*>(h)->stats(out); };
    for (const auto& [name, fn] : {std::pair{"configure", &lua::configure}, {"set_palette", &lua::set_palette}, {"set_window_rules", &lua::set_window_rules},
                                   {"ready", &lua::ready}, {"stats", &lua::stats}})
        if (!HyprlandAPI::addLuaFunction(pluginHandle, lua::nameSpace, name, fn))
            throw std::runtime_error("[lumen-glass] could not register the Lua functions");
    shim->start(&events, host.get()); // the global follows configure{enabled=true}
}

void stop() {
    if (host)
        host->shutdown();
    else if (shim)
        shim->stop();
    luaHost = {};
    hooks::removeAll();
    host.reset(); // frees the GL objects, the context is current
    shim = nullptr;
}

} // namespace
} // namespace lumen::glass

APICALL EXPORT std::string PLUGIN_API_VERSION() { return HYPRLAND_API_VERSION; }

APICALL EXPORT PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE handle) {
    lumen::glass::pluginHandle = handle;
    try {
        lumen::glass::start();
    } catch (...) { // the host ejects us without calling PLUGIN_EXIT
        lumen::glass::stop();
        throw;
    }
    return {"lumen-glass", "Analytic Liquid Glass for layer surfaces", "LumenGlass", "1.0"};
}

APICALL EXPORT void PLUGIN_EXIT() { lumen::glass::stop(); }
