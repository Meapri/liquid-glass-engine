// Finds the chrome of every GTK 4 window, hands it to the compositor as glass and takes the paint off it.
//
// Nothing polls. A window is looked at when its frame clock runs the layout phase, which GTK asks for after a
// new size, a new child or a new style. An idle window costs nothing.
#include "client.hpp"

#include <gdk/wayland/gdkwayland.h>
#include <gtk/gtk.h>

#include <atomic>
#include <cstring>
#include <map>
#include <memory>
#include <unordered_map>

namespace lumen::gtk4 {
namespace {

constexpr char activeClass[] = "lumen-glass-active", accentClass[] = "lumen-glass-accent", clearClass[] = "lumen-glass-clear",
               lightInkClass[] = "lumen-glass-light-ink", darkInkClass[] = "lumen-glass-dark-ink";
// Above the user's own gtk.css, which colors the same nodes.
constexpr guint priority = GTK_STYLE_PROVIDER_PRIORITY_USER + 10;
// The classes exist only while the compositor holds glass behind them.
// A popover keeps its shadow: GTK lays the surface out around it, and would stretch the menu without it.
constexpr char sheet[] = R"(
.lumen-glass-accent, .lumen-glass-clear { background: none; }
.lumen-glass-accent:not(contents), .lumen-glass-clear { box-shadow: none; }
.lumen-glass-accent.lumen-glass-light-ink { color: white; }
.lumen-glass-accent.lumen-glass-dark-ink { color: rgba(0,0,6,0.8); }
popover.lumen-glass-active > contents { background: none; }
popover.lumen-glass-active > arrow { background: none; border-color: transparent; }
)";

// ---- widgets -------------------------------------------------------------

class Weak { // GTK may destroy a widget at any time
  public:
    Weak() = default;
    explicit Weak(GtkWidget* w) { g_weak_ref_init(&ref_, w); }
    Weak(const Weak& o) : Weak(o.get()) {}
    Weak& operator=(const Weak& o) { g_weak_ref_set(&ref_, o.get()); return *this; }
    ~Weak() { g_weak_ref_clear(&ref_); }
    [[nodiscard]] GtkWidget* get() const { // main thread: whoever owns it still does after this
        auto* w = static_cast<GtkWidget*>(g_weak_ref_get(&ref_));
        if (w)
            g_object_unref(w);
        return w;
    }

  private:
    mutable GWeakRef ref_{};
};

// libadwaita is not linked: its types exist or they do not.
bool isA(GtkWidget* w, const char* type) {
    const GType t = g_type_from_name(type);
    return t && G_TYPE_CHECK_INSTANCE_TYPE(w, t);
}
bool flag(GtkWidget* w, const char* property) {
    gboolean value = FALSE;
    if (g_object_class_find_property(G_OBJECT_GET_CLASS(w), property))
        g_object_get(w, property, &value, nullptr);
    return value;
}
GtkWidget* childOf(GtkWidget* w, const char* property) {
    GtkWidget* child = nullptr;
    if (g_object_class_find_property(G_OBJECT_GET_CLASS(w), property))
        g_object_get(w, property, &child, nullptr);
    if (child)
        g_object_unref(child); // its parent keeps it
    return child;
}
bool named(GtkWidget* w, const char* node) { return !g_strcmp0(gtk_widget_get_css_name(w), node); }
void setClass(GtkWidget* w, const char* name, bool on) {
    if (w && static_cast<bool>(gtk_widget_has_css_class(w, name)) != on)
        (on ? gtk_widget_add_css_class : gtk_widget_remove_css_class)(w, name);
}
Rect boundsIn(GtkWidget* w, GtkWidget* target) {
    graphene_rect_t r;
    if (!gtk_widget_compute_bounds(w, target, &r))
        return {};
    return {r.origin.x, r.origin.y, r.size.width, r.size.height};
}
Color inkOf(GtkWidget* w) {
    GdkRGBA c;
    gtk_widget_get_color(w, &c);
    return {c.red, c.green, c.blue, c.alpha};
}

G_GNUC_BEGIN_IGNORE_DEPRECATIONS // GTK offers no other way to read a background, and no replacement
Color backgroundOf(GtkWidget* w) {
    const auto box = boundsIn(w, w);
    if (box.empty())
        return {0, 0, 0, 0};
    unsigned char pixel[4]{};
    auto* surface = cairo_image_surface_create_for_data(pixel, CAIRO_FORMAT_ARGB32, 1, 1, 4);
    auto* cr = cairo_create(surface);
    cairo_translate(cr, -std::floor(box.w / 2), -std::floor(box.h / 2));
    gtk_render_background(gtk_widget_get_style_context(w), cr, 0, 0, box.w, box.h);
    cairo_destroy(cr);
    cairo_surface_flush(surface);
    cairo_surface_destroy(surface);
    guint32 v;
    std::memcpy(&v, pixel, 4);
    const double a = (v >> 24) / 255.0;
    if (a <= 0)
        return {0, 0, 0, 0};
    const auto part = [&](int shift) { return std::min(1.0, ((v >> shift) & 255) / 255.0 / a); };
    return {part(16), part(8), part(0), a};
}
// Changes with the theme, and with an application that recolors itself.
std::vector<Color> themeOf(GtkWidget* root) {
    std::vector<Color> out{inkOf(root)};
    for (const char* name : {"window_bg_color", "headerbar_bg_color", "popover_bg_color", "theme_bg_color"}) {
        GdkRGBA c{};
        gtk_style_context_lookup_color(gtk_widget_get_style_context(root), name, &c);
        out.push_back({c.red, c.green, c.blue, c.alpha});
    }
    return out;
}
G_GNUC_END_IGNORE_DEPRECATIONS

// The radius of one corner of the painted box: GTK does not tell it, but it knows which points lie inside.
double cornerRadius(GtkWidget* w, const Rect& box, bool right, bool bottom) {
    const double sx = right ? -1 : 1, sy = bottom ? -1 : 1, x = right ? box.right() : box.x, y = bottom ? box.bottom() : box.y;
    const auto inside = [&](double d) { return gtk_widget_contains(w, x + sx * d, y + sy * d); };
    double out = 0, in = std::min(box.w, box.h) / 2;
    if (inside(0.02) || !inside(in))
        return 0;
    while (in - out > 0.01) {
        const double middle = (in + out) / 2;
        (inside(middle) ? in : out) = middle;
    }
    return std::round(radiusFromDiagonal(in) * 4) / 4;
}

// ---- discovery -----------------------------------------------------------

struct Search {
    GtkWidget* root;
    std::vector<GtkWidget*> found;

    // What scrolls or draws a document holds no chrome of the window, and may hold thousands of widgets.
    static bool isContent(GtkWidget* w) {
        return GTK_IS_TEXT_VIEW(w) || GTK_IS_LIST_BASE(w) || GTK_IS_LIST_BOX(w) || GTK_IS_FLOW_BOX(w) || GTK_IS_COLUMN_VIEW(w) ||
            GTK_IS_DRAWING_AREA(w) || GTK_IS_GL_AREA(w) || GTK_IS_PICTURE(w) || GTK_IS_BUTTON(w) || GTK_IS_LABEL(w) || GTK_IS_TEXT(w) || GTK_IS_ENTRY(w);
    }
    void children(GtkWidget* w, bool sidebars, const GtkWidget* except = nullptr) {
        for (auto* c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c))
            if (c != except)
                visit(c, sidebars);
    }
    // `sidebars`: whether one here would have the backdrop of the window behind it, and not the window's content.
    void visit(GtkWidget* w, bool sidebars) {
        if (!w || !gtk_widget_get_mapped(w) || gtk_widget_get_opacity(w) <= 0 || GTK_IS_NATIVE(w))
            return;
        if (isA(w, "AdwDialog") || isA(w, "AdwFloatingSheet"))
            return; // lies on top of the window's own content
        if (GTK_IS_HEADER_BAR(w) || isA(w, "AdwHeaderBar") || (sidebars && gtk_widget_has_css_class(w, "sidebar-pane")) ||
            (sidebars && gtk_widget_has_css_class(w, "navigation-sidebar"))) {
            found.push_back(w);
            return;
        }
        if (isContent(w))
            return;
        if (GTK_IS_OVERLAY(w))
            return visit(gtk_overlay_get_child(GTK_OVERLAY(w)), sidebars);
        if (isA(w, "AdwBottomSheet"))
            return visit(childOf(w, "content"), sidebars);
        if (isA(w, "AdwNavigationView"))
            return visit(childOf(w, "visible-page"), sidebars);
        if (isA(w, "AdwNavigationSplitView") || isA(w, "AdwOverlaySplitView"))
            return children(w, sidebars && !flag(w, "collapsed"));
        if (isA(w, "AdwToolbarView")) {
            auto* bar = gtk_widget_get_first_child(w);
            while (bar && !gtk_widget_has_css_class(bar, "top-bar"))
                bar = gtk_widget_get_next_sibling(bar);
            if (bar && gtk_widget_get_mapped(bar) && !flag(w, "extend-content-to-top-edge")) // else the content scrolls below it
                found.push_back(bar);
            return children(w, sidebars, bar);
        }
        children(w, sidebars);
    }
};

// ---- one window or popover -----------------------------------------------

std::map<wl_display*, std::unique_ptr<Manager>> managers;

class Glass final : GlassSurface::Owner {
  public:
    explicit Glass(GtkNative* native)
        : native_(native), surface_(gtk_native_get_surface(native)), clock_(gdk_surface_get_frame_clock(surface_)), number_(++numbers),
          provider_(gtk_css_provider_new()),
          glass_(*managers.at(gdk_wayland_display_get_wl_display(gdk_surface_get_display(surface_))), gdk_wayland_surface_get_wl_surface(surface_), *this) {
        g_object_ref(clock_);
        gtk_style_context_add_provider_for_display(display(), GTK_STYLE_PROVIDER(provider_), priority);
        layout_ = g_signal_connect_after(clock_, "layout", G_CALLBACK(+[](GdkFrameClock*, gpointer self) { static_cast<Glass*>(self)->layout(); }), this);
        after_ = g_signal_connect_after(clock_, "after-paint", G_CALLBACK(+[](GdkFrameClock*, gpointer self) { static_cast<Glass*>(self)->glass_.commit(); }), this);
        wantFrame();
    }
    ~Glass() override {
        g_signal_handler_disconnect(clock_, layout_);
        g_signal_handler_disconnect(clock_, after_);
        glass_.clear(); // GTK has unmapped the surface or is about to
        dress(false);
        gtk_style_context_remove_provider_for_display(display(), GTK_STYLE_PROVIDER(provider_));
        g_object_unref(provider_);
        g_object_unref(clock_);
    }

  private:
    struct Accent {
        Weak widget;
        uint32_t id{};
        bool lightInk{};
    };
    struct Host { // an ancestor that paints behind an accent
        Weak widget;
        std::string name;
        Color color;
    };
    [[nodiscard]] GtkWidget* root() const { return GTK_WIDGET(native_); }
    [[nodiscard]] GdkDisplay* display() const { return gdk_surface_get_display(surface_); }

    void wantFrame() override {
        gdk_frame_clock_request_phase(clock_, static_cast<GdkFrameClockPhase>(GDK_FRAME_CLOCK_PHASE_LAYOUT | GDK_FRAME_CLOCK_PHASE_PAINT | GDK_FRAME_CLOCK_PHASE_AFTER_PAINT));
    }
    void activeChanged(bool active) override {
        dress(active);
        wantFrame();
    }
    void toneChanged() override {
        if (glass_.active())
            dress(true);
        wantFrame();
    }

    std::vector<GtkWidget*> search() const {
        if (GTK_IS_POPOVER(native_)) {
            for (auto* c = gtk_widget_get_first_child(root()); c; c = gtk_widget_get_next_sibling(c))
                if (named(c, "contents"))
                    return {c};
            return {};
        }
        Search s{root(), {}};
        s.children(root(), true);
        return s.found;
    }

    void layout() {
        if (!gtk_widget_get_mapped(root()))
            return;
        const auto found = search();
        const auto same = std::ranges::equal(found, accents_, {}, {}, [](const Accent& a) { return a.widget.get(); });
        if (auto theme = themeOf(root()); !same || theme != theme_) {
            theme_ = std::move(theme);
            adopt(found);
        }

        // The widgets' coordinates start inside the shadow margin of a window that draws its own.
        double dx = 0, dy = 0;
        gtk_native_get_surface_transform(native_, &dx, &dy);
        const Rect window = boundsIn(root(), root());
        const bool popover = GTK_IS_POPOVER(native_);
        double corners[4]{};
        if (!popover)
            for (int i = 0; i < 4; ++i) // clockwise from the top left
                corners[i] = cornerRadius(root(), window, i == 1 || i == 2, i >= 2);

        Batch batch{gdk_surface_get_width(surface_), gdk_surface_get_height(surface_), {}};
        holes_.clear();
        for (const auto& a : accents_) {
            auto* const w = a.widget.get();
            Hole hole{visible(w), 0, {}};
            if (hole.box.empty())
                continue;
            if (popover) {
                hole.radius = cornerRadius(w, boundsIn(w, w), false, false);
                std::ranges::fill(hole.outer, true);
            } else {
                const bool l = std::abs(hole.box.x - window.x) < 0.5, t = std::abs(hole.box.y - window.y) < 0.5,
                           r = std::abs(hole.box.right() - window.right()) < 0.5, b = std::abs(hole.box.bottom() - window.bottom()) < 0.5;
                const bool touches[4]{t && l, t && r, b && r, b && l};
                for (int i = 0; i < 4; ++i)
                    if (touches[i] && corners[i] > 0) {
                        hole.outer[i] = true;
                        hole.radius = std::max(hole.radius, corners[i]);
                    }
            }
            const auto box = hole.box.moved(dx, dy);
            if (auto card = wire::encode({a.id, box.x, box.y, box.w, box.h, hole.radius, wire::BalancedOptical, styleOf(lightInk(a))})) {
                if (hole.radius > 0)
                    (*card)[6] = 2 * 256; // a circle, as GTK draws the corner and the shadow around it, or the glass would stick out
                batch.cards.push_back(*card);
                holes_.push_back(hole);
            }
        }
        if (glass_.active())
            paint();
        glass_.update(batch);
    }

    // The part of an accent that its ancestors do not cut off: a list may be longer than the pane it scrolls in.
    Rect visible(GtkWidget* w) const {
        auto box = boundsIn(w, root());
        for (auto* p = gtk_widget_get_parent(w); p && !box.empty(); p = gtk_widget_get_parent(p)) {
            box = intersect(box, boundsIn(p, root()));
            if (p == root())
                break;
        }
        return box;
    }

    // The ink an application chose, unless the compositor turned the glass to suit what is behind it.
    [[nodiscard]] bool lightInk(const Accent& a) const { return glass_.darkBackdrop().value_or(a.lightInk); }

    // Takes over a new set of accents. Colors are read from the application's own style, so ours comes off first.
    void adopt(const std::vector<GtkWidget*>& found) {
        dress(false);
        std::vector<Accent> next;
        for (auto* w : found) {
            const auto old = std::ranges::find(accents_, w, [](const Accent& a) { return a.widget.get(); });
            next.push_back({Weak(w), old == accents_.end() ? ++ids_ : old->id, isLightInk(inkOf(w))});
        }
        accents_ = std::move(next);
        hosts_.clear();
        cleared_.clear();
        for (auto* w : found) {
            strip(w, gtk_widget_get_width(w));
            for (auto* p = w == root() ? nullptr : gtk_widget_get_parent(w); p; p = gtk_widget_get_parent(p)) {
                const bool known = std::ranges::contains(hosts_, p, [](const Host& h) { return h.widget.get(); });
                if (const auto color = known ? Color{} : backgroundOf(p); !known && color.a > 0)
                    hosts_.push_back({Weak(p), "lumen-glass-host-" + std::to_string(number_) + "-" + std::to_string(hosts_.size()), color});
                if (p == root())
                    break;
            }
        }
        if (glass_.active())
            dress(true);
    }

    // Bars and panes inside an accent that would paint over all of its width. Rows, buttons and banners stay.
    void strip(GtkWidget* accent, int width) {
        for (auto* c = gtk_widget_get_first_child(accent); c; c = gtk_widget_get_next_sibling(c)) {
            if (!gtk_widget_get_mapped(c) || GTK_IS_NATIVE(c) || GTK_IS_BUTTON(c) || GTK_IS_LIST_BOX_ROW(c) || named(c, "row") || isA(c, "AdwBanner"))
                continue;
            if (gtk_widget_get_width(c) < width - 2 && !GTK_IS_POPOVER(native_))
                continue;
            if (!GTK_IS_POPOVER(native_) && backgroundOf(c).a > 0.9)
                cleared_.emplace_back(c);
            if (!GTK_IS_LIST_BASE(c) && !GTK_IS_LIST_BOX(c))
                strip(c, width);
        }
    }

    // Every class of ours, on or off. Off is exactly the application's own look.
    void dress(bool on) {
        setClass(root(), activeClass, on);
        const auto dark = on ? glass_.darkBackdrop() : std::nullopt;
        for (const auto& a : accents_) {
            setClass(a.widget.get(), accentClass, on);
            setClass(a.widget.get(), lightInkClass, dark && *dark && !a.lightInk);
            setClass(a.widget.get(), darkInkClass, dark && !*dark && a.lightInk);
        }
        for (const auto& w : cleared_)
            setClass(w.get(), clearClass, on);
        for (const auto& h : hosts_)
            setClass(h.widget.get(), h.name.c_str(), on);
        if (on)
            paint();
    }

    void paint() {
        std::string text;
        for (const auto& h : hosts_) {
            auto* const w = h.widget.get();
            if (!w)
                continue;
            const auto own = boundsIn(w, w), at = boundsIn(w, root());
            auto holes = holes_;
            for (auto& hole : holes)
                hole.box = hole.box.moved(own.x - at.x, own.y - at.y);
            text += holedBackground("." + h.name, own, holes, h.color, w == root());
        }
        if (text == css_)
            return;
        css_ = std::move(text);
        gtk_css_provider_load_from_string(provider_, css_.c_str());
    }

    inline static unsigned numbers = 0;
    GtkNative* const native_;
    GdkSurface* const surface_;
    GdkFrameClock* const clock_;
    const unsigned number_;
    GtkCssProvider* const provider_;
    gulong layout_{}, after_{};
    uint32_t ids_{};
    std::vector<Accent> accents_;
    std::vector<Weak> cleared_;
    std::vector<Host> hosts_;
    std::vector<Hole> holes_;
    std::vector<Color> theme_;
    std::string css_;
    GlassSurface glass_; // last: it calls back into the rest
};

// ---- windows come and go -------------------------------------------------

std::unordered_map<GtkWidget*, std::unique_ptr<Glass>> glasses;

bool ours(GtkWidget* w) { return GTK_IS_WINDOW(w) || GTK_IS_POPOVER(w); }

void mapped(GtkWidget* w) {
    auto* const surface = gtk_native_get_surface(GTK_NATIVE(w));
    if (!surface || !GDK_IS_WAYLAND_SURFACE(surface) || !gtk_widget_get_mapped(w) || glasses.contains(w))
        return;
    auto* const display = gdk_surface_get_display(surface);
    auto& manager = managers[gdk_wayland_display_get_wl_display(display)];
    if (!manager) {
        auto* const provider = gtk_css_provider_new();
        gtk_css_provider_load_from_string(provider, sheet);
        gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(provider), priority);
        g_object_unref(provider);
        manager = std::make_unique<Manager>(gdk_wayland_display_get_wl_display(display));
        g_signal_connect(display, "closed", G_CALLBACK(+[](GdkDisplay* d, gboolean, gpointer) {
            std::erase_if(glasses, [&](const auto& g) { return gtk_widget_get_display(g.first) == d; });
            managers.erase(gdk_wayland_display_get_wl_display(d));
        }), nullptr);
    }
    glasses.emplace(w, std::make_unique<Glass>(GTK_NATIVE(w)));
}

// `map` and `unmap` of every widget, now and later. They are rare, and all but windows and popovers leave at once.
void watch(const char* signal, void (*handle)(GtkWidget*)) {
    g_signal_add_emission_hook(g_signal_lookup(signal, GTK_TYPE_WIDGET), 0, [](GSignalInvocationHint*, guint, const GValue* values, gpointer data) -> gboolean {
        auto* const w = static_cast<GtkWidget*>(g_value_get_object(values));
        if (ours(w))
            reinterpret_cast<void (*)(GtkWidget*)>(data)(w);
        return TRUE;
    }, reinterpret_cast<gpointer>(handle), nullptr);
}

// On the main loop. GTK may not be initialized yet, or never will be: looks again a few times, then rests.
gboolean begin(gpointer data) {
    const auto attempt = GPOINTER_TO_UINT(data);
    if (!gtk_is_initialized()) {
        if (attempt < 8)
            g_timeout_add(20U << attempt, begin, GUINT_TO_POINTER(attempt + 1));
        return G_SOURCE_REMOVE;
    }
    trace("watching the windows of %s", g_get_prgname() ? g_get_prgname() : "this process");
    g_type_class_unref(g_type_class_ref(GTK_TYPE_WIDGET)); // no widget yet: its signals do not exist before its class
    watch("map", mapped);
    watch("unmap", [](GtkWidget* w) { glasses.erase(w); });
    auto* const windows = gtk_window_get_toplevels();
    for (guint i = 0; i < g_list_model_get_n_items(windows); ++i) {
        auto* const w = static_cast<GtkWidget*>(g_list_model_get_item(windows, i));
        mapped(w);
        g_object_unref(w);
    }
    return G_SOURCE_REMOVE;
}

} // namespace
} // namespace lumen::gtk4

// From the GIO module, on whichever thread GLib loads its modules.
extern "C" __attribute__((visibility("default"))) void lumen_gtk4_glass_start() {
    static std::atomic_flag started;
    if (!started.test_and_set())
        g_idle_add_full(G_PRIORITY_HIGH, lumen::gtk4::begin, nullptr, nullptr);
}
