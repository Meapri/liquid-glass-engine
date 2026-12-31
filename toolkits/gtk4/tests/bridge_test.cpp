// Real GTK windows on the mock compositor. The bridge comes in the way it does on a desktop: GLib loads it from
// GIO_EXTRA_MODULES, the test never names it. One scene per process, given on the command line.
#include "check.hpp"
#include "mock.hpp"

#include <adwaita.h>

#include <chrono>
#include <cmath>
#include <cstdlib>

using mock::Card, mock::Policy;

static mock::Compositor* server;
static int warnings = 0;

static bool until(const std::function<bool()>& done, int ms = 3000) {
    const auto end = g_get_monotonic_time() + ms * 1000;
    while (!done()) {
        if (g_get_monotonic_time() > end)
            return false;
        while (g_main_context_iteration(nullptr, FALSE)) {}
        g_usleep(1000);
    }
    return true;
}
static void pass(int ms) { until([] { return false; }, ms); }
static bool settle() { // no request for a while
    long last = -1;
    for (int i = 0; i < 40; ++i) {
        const long now = server->requests;
        if (now == last)
            return true;
        last = now;
        pass(120);
    }
    return false;
}
static bool dressed(GtkWidget* w) { return gtk_widget_has_css_class(w, "lumen-glass-active"); }

// Where GTK says a widget is, on the surface: what a card must say.
static Card expected(GtkWidget* w, GtkNative* native) {
    graphene_rect_t r, all;
    double dx, dy;
    CHECK(gtk_widget_compute_bounds(w, GTK_WIDGET(native), &r) && gtk_widget_compute_bounds(GTK_WIDGET(native), GTK_WIDGET(native), &all));
    for (auto* p = gtk_widget_get_parent(w); p && p != GTK_WIDGET(native); p = gtk_widget_get_parent(p)) // a header bar is a pixel wider than its pane
        if (graphene_rect_t outer; gtk_widget_compute_bounds(p, GTK_WIDGET(native), &outer))
            graphene_rect_intersection(&r, &outer, &r);
    graphene_rect_intersection(&r, &all, &r);
    gtk_native_get_surface_transform(native, &dx, &dy);
    return {0, r.origin.x + dx, r.origin.y + dy, r.size.width, r.size.height, 0, 0, 0};
}
static bool sameBox(const Card& a, const Card& b) {
    const auto near = [](double x, double y) { return std::abs(x - y) < 0.01; };
    return near(a.x, b.x) && near(a.y, b.y) && near(a.w, b.w) && near(a.h, b.h);
}
static bool has(const mock::Surface& s, const Card& box) {
    for (const auto& c : s.cards)
        if (sameBox(c, box))
            return true;
    std::printf("    wanted %g,%g %gx%g among:", box.x, box.y, box.w, box.h);
    for (const auto& c : s.cards)
        std::printf("  %g,%g %gx%g r%g", c.x, c.y, c.w, c.h, c.r);
    std::puts("");
    return false;
}
static Card cardAt(const mock::Surface& s, const Card& box) {
    for (const auto& c : s.cards)
        if (sameBox(c, box))
            return c;
    return {};
}
static double coverage(const mock::Picture& p, const Card& box, bool opaque) { // share of pixels that are opaque, or clear
    long hits = 0, all = 0;
    for (int y = int(std::ceil(box.y)); y < int(box.y + box.h); ++y)
        for (int x = int(std::ceil(box.x)); x < int(box.x + box.w); ++x, ++all)
            hits += p.alpha(x, y) == (opaque ? 255 : 0);
    return all ? double(hits) / double(all) : -1;
}

struct Window {
    GtkWidget *window, *header, *sidebar, *text, *scroller, *popover, *anchor;
    GtkNative* native() const { return GTK_NATIVE(window); }
    mock::Surface shown() const { return server->find(false); }
};
static GtkWidget* sidebarList(int rows) {
    auto* list = gtk_list_box_new();
    gtk_widget_add_css_class(list, "navigation-sidebar");
    for (int i = 0; i < rows; ++i)
        gtk_list_box_append(GTK_LIST_BOX(list), gtk_label_new("Place"));
    return list;
}
static Window plain(GtkApplication* app) {
    Window w{};
    w.window = app ? gtk_application_window_new(app) : gtk_window_new();
    w.header = gtk_header_bar_new();
    gtk_window_set_titlebar(GTK_WINDOW(w.window), w.header);
    gtk_window_set_title(GTK_WINDOW(w.window), "Test");
    gtk_window_set_default_size(GTK_WINDOW(w.window), 640, 480);
    auto* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    w.sidebar = sidebarList(4);
    gtk_widget_set_size_request(w.sidebar, 180, -1);
    w.text = gtk_text_view_new();
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(w.text)), "document", -1);
    w.scroller = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(w.scroller), w.text);
    gtk_widget_set_hexpand(w.scroller, TRUE);
    gtk_box_append(GTK_BOX(box), w.sidebar);
    gtk_box_append(GTK_BOX(box), w.scroller);
    gtk_window_set_child(GTK_WINDOW(w.window), box);
    w.anchor = gtk_button_new_with_label("Menu");
    gtk_header_bar_pack_end(GTK_HEADER_BAR(w.header), w.anchor);
    w.popover = gtk_popover_new();
    auto* text = gtk_label_new("A popover with some text in it");
    gtk_widget_set_size_request(text, 200, 90);
    gtk_popover_set_child(GTK_POPOVER(w.popover), text);
    gtk_popover_set_autohide(GTK_POPOVER(w.popover), FALSE); // the mock has no seat to grab
    gtk_widget_set_parent(w.popover, w.anchor);
    return w;
}
static void dark(bool on) {
    g_object_set(gtk_settings_get_default(), "gtk-interface-color-scheme", on ? GTK_INTERFACE_COLOR_SCHEME_DARK : GTK_INTERFACE_COLOR_SCHEME_LIGHT, nullptr);
}

static bool idle(const char* what) { // a second in which nothing happens at all
    CHECK(settle());
    static int frames;
    frames = 0;
    std::vector<std::pair<gpointer, gulong>> hooks;
    auto* list = gtk_window_get_toplevels();
    for (guint i = 0; i < g_list_model_get_n_items(list); ++i) {
        auto* w = static_cast<GtkWidget*>(g_list_model_get_item(list, i));
        if (auto* clock = gtk_widget_get_mapped(w) ? gtk_widget_get_frame_clock(w) : nullptr)
            hooks.emplace_back(clock, g_signal_connect(clock, "before-paint", G_CALLBACK(+[](GdkFrameClock*, gpointer) { ++frames; }), nullptr));
        g_object_unref(w);
    }
    const long before = server->requests;
    int wakeups = 0;
    const auto end = g_get_monotonic_time() + 1000 * 1000;
    while (g_get_monotonic_time() < end) {
        while (g_main_context_iteration(nullptr, FALSE))
            ++wakeups;
        g_usleep(2000);
    }
    for (auto [clock, id] : hooks)
        g_signal_handler_disconnect(clock, id);
    std::printf("    %s: %ld requests, %d frames, %d main loop dispatches in 1 s\n", what, server->requests - before, frames, wakeups);
    return server->requests == before && frames == 0 && wakeups == 0;
}

// ---- scenes --------------------------------------------------------------

static void window(GtkApplication* app) {
    auto w = plain(app);
    server->refuse = 1; // asked before the compositor knew the window: the bridge asks again
    gtk_window_present(GTK_WINDOW(w.window));
    CHECK(until([&] { return dressed(w.window); }));
    CHECK(settle());
    auto s = w.shown();
    CHECK(server->bound == 2 && s.held && s.cards.size() == 2);
    CHECK(!s.transparentWithoutGlass);
    CHECK(has(s, expected(w.header, w.native())) && has(s, expected(w.sidebar, w.native())));
    for (const auto& c : s.cards)
        CHECK(c.power == (c.r > 0 ? 2 : 4) && c.style == 2 && s.profiles[c.id] == 1); // dark ink on light glass, balanced_optical
    double dx, dy;
    gtk_native_get_surface_transform(w.native(), &dx, &dy);
    const auto first = cardAt(s, expected(w.header, w.native()));
    CHECK(dx > 0 && dy > 0 && first.x == dx && first.y == dy); // inside the shadow margin
    CHECK(first.r > 0);
    std::printf("    shadow margin %g,%g, header %gx%g radius %g\n", dx, dy, first.w, first.h, first.r);

    // The picture: chrome without paint, the document without a hole.
    const auto header = expected(w.header, w.native()), side = expected(w.sidebar, w.native()), text = expected(w.scroller, w.native());
    std::printf("    header %.0f%% clear, sidebar %.0f%% clear, document %.3f%% opaque\n", 100 * coverage(s.picture, header, false),
                100 * coverage(s.picture, side, false), 100 * coverage(s.picture, text, true));
    CHECK(coverage(s.picture, header, false) > 0.7 && coverage(s.picture, side, false) > 0.8);
    CHECK(s.picture.alpha(int(header.x + header.w / 4), int(header.y + 5)) == 0);
    auto inner = text;
    inner.h -= first.r, inner.w -= first.r; // the window rounds its own corner off
    CHECK(coverage(s.picture, inner, true) == 1);
    CHECK(idle("glass window"));

    // The compositor sizes the window.
    server->resize(900, 640);
    CHECK(until([&] { return gtk_widget_get_width(w.window) == 900; }));
    CHECK(settle());
    s = w.shown();
    CHECK(s.held && s.cards.size() == 2 && has(s, expected(w.header, w.native())) && has(s, expected(w.sidebar, w.native())));
    CHECK(cardAt(s, expected(w.header, w.native())).w == 900);

    // Without its sidebar, and with it again.
    gtk_widget_set_visible(w.sidebar, FALSE);
    CHECK(until([&] { return w.shown().cards.size() == 1; }));
    CHECK(settle());
    s = w.shown();
    CHECK(has(s, expected(w.header, w.native())) && coverage(s.picture, {0, header.x + 1, header.y + header.h + 1, 170, 300}, true) == 1);
    gtk_widget_set_visible(w.sidebar, TRUE);
    CHECK(until([&] { return w.shown().cards.size() == 2; }));

    // A menu.
    auto* contents = gtk_widget_get_first_child(w.popover);
    while (contents && g_strcmp0(gtk_widget_get_css_name(contents), "contents"))
        contents = gtk_widget_get_next_sibling(contents);
    gtk_popover_popup(GTK_POPOVER(w.popover));
    CHECK(until([&] { return gtk_widget_get_width(contents) > 0; }));
    const int wide = gtk_widget_get_width(contents), tall = gtk_widget_get_height(contents);
    CHECK(!dressed(w.popover) && until([&] { return dressed(w.popover); }));
    CHECK(settle());
    CHECK(gtk_widget_get_width(contents) == wide && gtk_widget_get_height(contents) == tall); // glass moves nothing
    s = server->find(true);
    CHECK(s.held && s.cards.size() == 1 && !s.transparentWithoutGlass && s.phases.front() == 0);
    if (s.cards.size() == 1) {
        CHECK(has(s, expected(contents, GTK_NATIVE(w.popover))));
        const auto& c = s.cards[0];
        std::printf("    popover %gx%g, radius %g, %.0f%% clear\n", c.w, c.h, c.r, 100 * coverage(s.picture, c, false));
        CHECK(c.r > 4 && c.r <= 24 && c.power == 2 && s.profiles[c.id] == 1 && coverage(s.picture, c, false) > 0.7);
    }
    CHECK(w.shown().held);
    CHECK(idle("window and popover"));
    const int id = s.id;
    gtk_popover_popdown(GTK_POPOVER(w.popover));
    CHECK(until([&] { return !dressed(w.popover) && !server->find(true).id; }));
    CHECK(settle());
    for (const auto& gone : server->surfaces())
        CHECK(gone.id != id || (!gone.held && gone.phases.back() == 2));
    CHECK(w.shown().held && w.shown().cards.size() == 2);
    gtk_popover_popup(GTK_POPOVER(w.popover)); // a second time as the first
    CHECK(until([&] { return dressed(w.popover) && server->find(true).held; }));
    gtk_popover_popdown(GTK_POPOVER(w.popover));
    CHECK(settle());

    // Dark theme: light ink on dark glass, and the document takes its new color.
    const auto light = w.shown().picture.at(int(text.x + 100), int(text.y + 200));
    dark(true);
    CHECK(until([&] { const auto now = w.shown(); return now.cards.size() == 2 && now.cards[0].style == 1 && now.cards[1].style == 1; }));
    CHECK(settle());
    s = w.shown();
    CHECK(s.held && s.picture.at(int(text.x + 100), int(text.y + 200)) != light && s.picture.alpha(int(text.x + 100), int(text.y + 200)) == 255);
    // The compositor turned the glass light, for a bright backdrop: ink and style follow, and go back.
    server->tone(false);
    CHECK(until([&] { return w.shown().cards[0].style == 2 && gtk_widget_has_css_class(w.header, "lumen-glass-dark-ink"); }));
    server->tone(true);
    CHECK(until([&] { return w.shown().cards[0].style == 1 && !gtk_widget_has_css_class(w.header, "lumen-glass-dark-ink"); }));
    dark(false);
    CHECK(settle());

    // Hidden and shown again.
    gtk_widget_set_visible(w.window, FALSE);
    CHECK(settle() && !dressed(w.window));
    gtk_window_present(GTK_WINDOW(w.window));
    CHECK(until([&] { return dressed(w.window) && w.shown().held; }));

    // The compositor takes its glass back.
    server->revoke(5);
    CHECK(until([&] { return !dressed(w.window); }));
    CHECK(settle());
    s = w.shown();
    CHECK(!s.held && s.picture.alpha(int(header.x + header.w / 4), int(header.y + 5)) == 255);
    CHECK(!dressed(w.window)); // and is not asked for the same again
    server->setGlobal(false);
    pass(50);
    server->setGlobal(true); // the plugin was loaded again
    CHECK(until([&] { return dressed(w.window) && w.shown().held; }));
    server->setGlobal(false);
    CHECK(until([&] { return !dressed(w.window); }));
    CHECK(settle());
    CHECK(w.shown().picture.alpha(int(header.x + header.w / 4), int(header.y + 5)) == 255);
    gtk_widget_unparent(w.popover);
    gtk_window_destroy(GTK_WINDOW(w.window));
    pass(100);
}

// No glass to be had: the application looks as if the bridge were not there.
static void fallback(GtkApplication* app, const char* why) {
    if (!std::strcmp(why, "reject-prepare"))
        server->prepare = Policy::reject;
    if (!std::strcmp(why, "silent"))
        server->prepare = Policy::silent;
    if (!std::strcmp(why, "reject-activate"))
        server->activate = Policy::reject;
    auto w = plain(app);
    gtk_window_present(GTK_WINDOW(w.window));
    CHECK(until([&] { return w.shown().id != 0; }));
    for (int i = 0; i < 40; ++i) {
        pass(10);
        CHECK(!dressed(w.window) && !gtk_widget_has_css_class(w.header, "lumen-glass-accent"));
    }
    CHECK(settle());
    auto s = w.shown();
    const auto header = expected(w.header, w.native());
    auto body = expected(w.window, w.native());
    body.y += 20, body.h -= 40; // without the rounded corners
    CHECK(!s.held && !s.transparentWithoutGlass && coverage(s.picture, body, true) == 1);
    CHECK(s.picture.alpha(int(header.x + header.w / 4), int(header.y + 5)) == 255);
    std::printf("    %s: %zu requests for glass\n", why, s.phases.size());
    CHECK(s.phases.size() <= 9); // three attempts
    CHECK(idle(why));
    gtk_popover_popup(GTK_POPOVER(w.popover));
    CHECK(until([&] { return server->find(true).id != 0; }));
    CHECK(settle() && !dressed(w.popover));
    gtk_popover_popdown(GTK_POPOVER(w.popover));
    gtk_widget_unparent(w.popover);
    gtk_window_destroy(GTK_WINDOW(w.window));
    pass(100);
}

static GtkWidget* pane(GtkWidget** bar, GtkWidget* content) {
    auto* view = adw_toolbar_view_new();
    *bar = adw_header_bar_new();
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), *bar);
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), content);
    return view;
}

static void adwaita(GtkApplication* app) {
    auto* window = adw_application_window_new(app);
    gtk_window_set_default_size(GTK_WINDOW(window), 900, 600);
    auto* list = sidebarList(60); // longer than the pane
    auto* scrolled = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), list);
    auto* page = gtk_text_view_new();
    GtkWidget *sideBar, *mainBar;
    auto* split = adw_navigation_split_view_new();
    auto* side = adw_navigation_page_new(pane(&sideBar, scrolled), "Places");
    auto* main = pane(&mainBar, page);
    adw_navigation_split_view_set_sidebar(ADW_NAVIGATION_SPLIT_VIEW(split), side);
    adw_navigation_split_view_set_content(ADW_NAVIGATION_SPLIT_VIEW(split), adw_navigation_page_new(main, "Page"));
    adw_application_window_set_content(ADW_APPLICATION_WINDOW(window), split);
    gtk_window_present(GTK_WINDOW(window));
    const auto shown = [] { return server->find(false); };
    CHECK(until([&] { return dressed(window); }));
    CHECK(settle());

    // The whole pane is one card, its own header bar is not a second one. The other bar begins beside it.
    auto s = shown();
    CHECK(s.held && s.cards.size() == 2 && has(s, expected(GTK_WIDGET(side), GTK_NATIVE(window))) && has(s, expected(mainBar, GTK_NATIVE(window))));
    const auto text = expected(page, GTK_NATIVE(window)), bar = expected(mainBar, GTK_NATIVE(window)), places = expected(GTK_WIDGET(side), GTK_NATIVE(window));
    std::printf("    bar %.0f%% clear, pane %.0f%% clear\n", 100 * coverage(s.picture, bar, false), 100 * coverage(s.picture, places, false));
    CHECK(coverage(s.picture, bar, false) > 0.7 && coverage(s.picture, places, false) > 0.7);
    CHECK(s.picture.alpha(int(text.x + 60), int(text.y + 100)) == 255 && coverage(s.picture, {0, text.x, text.y, text.w - 20, text.h - 20, 0, 0, 0}, true) == 1);
    CHECK(idle("split view"));

    // Scrolling the list moves no card.
    const auto replaces = s.phases.size();
    auto* adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scrolled));
    for (int i = 0; i < 20; ++i) {
        gtk_adjustment_set_value(adjustment, i * 10);
        pass(16);
    }
    CHECK(settle() && shown().phases.size() == replaces);

    // Narrow: the sidebar is a page of its own, the content bar stays.
    adw_navigation_split_view_set_show_content(ADW_NAVIGATION_SPLIT_VIEW(split), TRUE);
    adw_navigation_split_view_set_collapsed(ADW_NAVIGATION_SPLIT_VIEW(split), TRUE);
    CHECK(until([&] { return shown().cards.size() == 1; }));
    CHECK(settle() && has(shown(), expected(mainBar, GTK_NATIVE(window))));
    // Content that scrolls below its bar cannot have glass there.
    adw_toolbar_view_set_extend_content_to_top_edge(ADW_TOOLBAR_VIEW(main), TRUE);
    CHECK(until([&] { return !dressed(window); }));
    CHECK(settle() && !shown().held);
    adw_toolbar_view_set_extend_content_to_top_edge(ADW_TOOLBAR_VIEW(main), FALSE);
    CHECK(until([&] { return dressed(window); }));

    // A dialog floats over the content, so its own bar gets none.
    GtkWidget* dialogBar;
    auto* dialog = adw_dialog_new();
    adw_dialog_set_child(dialog, pane(&dialogBar, gtk_label_new("Settings")));
    adw_dialog_set_content_width(dialog, 300);
    adw_dialog_set_content_height(dialog, 200);
    adw_dialog_present(dialog, window);
    pass(600);
    CHECK(settle());
    s = shown();
    CHECK(s.cards.size() == 1 && has(s, expected(mainBar, GTK_NATIVE(window))));
    const auto over = expected(dialogBar, GTK_NATIVE(window));
    CHECK(s.picture.alpha(int(over.x + over.w / 4), int(over.y + 20)) == 255);
    adw_dialog_force_close(dialog);
    pass(400);

    adw_style_manager_set_color_scheme(adw_style_manager_get_default(), ADW_COLOR_SCHEME_FORCE_DARK);
    CHECK(until([&] { const auto now = shown(); return now.cards.size() == 1 && now.cards[0].style == 1; }));
    CHECK(settle());
    s = shown();
    const auto pixel = s.picture.at(int(text.x + 60), int(text.y + 100));
    CHECK(pixel >> 24 == 255 && (pixel & 255) < 100);
    gtk_window_destroy(GTK_WINDOW(window));
    pass(100);
}

int main(int argc, char** argv) {
    const std::string scene = argc > 1 ? argv[1] : "window";
    mock::Compositor compositor(scene != "missing");
    server = &compositor;
    g_setenv("WAYLAND_DISPLAY", compositor.socket(), TRUE);
    g_setenv("GDK_BACKEND", "wayland", TRUE);
    g_setenv("GSK_RENDERER", "cairo", TRUE);
    g_setenv("GTK_A11Y", "none", TRUE);
    g_log_set_writer_func([](GLogLevelFlags level, const GLogField* f, gsize n, gpointer) {
        for (gsize i = 0; i < n; ++i) // GTK alone says this on the mock, which has no presentation-time
            if (!g_strcmp0(f[i].key, "MESSAGE") && g_str_has_prefix(static_cast<const char*>(f[i].value), "gdk_frame_timings_submitted()"))
                return G_LOG_WRITER_HANDLED;
        if (level & (G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_ERROR)) {
            ++warnings;
            std::printf("    %s\n", g_log_writer_format_fields(level, f, n, FALSE));
        }
        return G_LOG_WRITER_HANDLED;
    }, nullptr, nullptr);

    static std::string chosen;
    chosen = scene;
    auto* app = scene == "adwaita" ? GTK_APPLICATION(adw_application_new("dev.lumen.Test", G_APPLICATION_NON_UNIQUE)) : gtk_application_new("dev.lumen.Test", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app, "activate", G_CALLBACK(+[](GtkApplication* a, gpointer) {
        if (chosen == "window")
            window(a);
        else if (chosen == "adwaita")
            adwaita(a);
        else
            fallback(a, chosen.c_str());
    }), nullptr);
    CHECK(g_application_run(G_APPLICATION(app), 0, nullptr) == 0);
    g_object_unref(app);
    CHECK(warnings == 0);
    std::fflush(stdout);
    const int code = finish(scene.c_str());
    std::fflush(stdout);
    _exit(code); // the compositor lives on this process' own thread
}
