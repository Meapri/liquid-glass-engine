#define _GNU_SOURCE
// E2E client. Reads commands from stdin, prints every glass event.
//   client window  PATTERN          xdg_toplevel: stripes | white | black | gray | pale | red | orange | blue | text | split (black above 540)
//                                   and applications: aurora | browser-light | browser-dark | sidebar-light | sidebar-dark, those without any alpha
//                                   alphabar | clearbar: a page below a bar that is 40 % opaque, or not at all
//   client window  app CLASS        xdg_toplevel that asks for glass itself, as a toolkit does: a header bar and a sidebar are its cards,
//                                   transparent there and opaque everywhere else. Commands: side, style, sweep, menu-open, menu-close, menu-drop
//   client lock    PATTERN          locks the session and covers it. `open` unlocks it
//   client glass   light|dark [popup]   layer surface with three analytic cards
// GLASS_LATE=1 asks before it maps and draws nothing before the answer, as a shell's panel does: `unmap` and
// `remap` close and open it. Its ink is what it was told.
// APP_SUB=1 draws a window in a subsurface over an empty one, as Chromium does.
// GLASS_NS=NAME gives it another namespace, and a single small card away from those of the others. GLASS_OVER=1 puts it above all others, so that these see nothing of it.
// GLASS_V1=1 binds version 1 of the glass protocol, as clients from before backdrop_tone do.
#include "ext-session-lock-client.h"
#include "lumen-glass-v1-client.h"
#include "viewporter-client.h"
#include "wlr-layer-shell-client.h"
#include "xdg-shell-client.h"

#include <cairo.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define SCALE 1.5
enum { NEUTRAL, LIGHT_INK, DARK_INK };

static struct wl_display* display;
static struct wl_compositor* compositor;
static struct wl_shm* shm;
static struct wp_viewporter* viewporter;
static struct xdg_wm_base* wm;
static struct zwlr_layer_shell_v1* layers;
static struct lumen_glass_manager_v1* manager;
static struct wl_output* output;
static struct ext_session_lock_manager_v1* locks;
static struct ext_session_lock_v1* lock;
static uint32_t manager_name;
static struct wl_surface* surface;
static struct wp_viewport* viewport;
static struct lumen_glass_surface_v1* glass;
static int width = 1280, height = 800, configured, dark, use_frame = 1;
static const char* pattern = "";
static uint64_t serial;
static char revision[80] = "";
static int counter, blank, late;
static struct wl_subcompositor* subcompositor;
static struct wl_surface* root; // with APP_SUB
static struct wp_viewport* root_viewport;

struct card { uint32_t id; double x, y, w, h, r; int power; uint32_t profile; int ink; uint32_t inv_alpha; };
static struct card cards[] = {
    {1, 40, 24, 1200, 42, 14, 4, 1, 1, 0},   // Balanced Optical bar
    {2, 60, 110, 520, 420, 22, 4, 2, 1, 0},  // Focused Sheet
    {3, 680, 140, 220, 64, 32, 2, 0, 0, 0},  // Clear Liquid capsule, no ink
};
static size_t card_count = sizeof cards / sizeof *cards;

// The application with glass of its own. `side` points of sidebar below a header bar, without a sidebar it has no glass at all.
#define HEADER 46
static double side = 180;
static int app, style, fullscreen, sweeping, step;
static struct xdg_surface* top_xdg;

static cairo_surface_t* image; // what the surface shows, in buffer pixels

static void attach(const cairo_rectangle_int_t* damage) {
    const int w = cairo_image_surface_get_width(image), h = cairo_image_surface_get_height(image), stride = w * 4;
    int fd = memfd_create("buffer", MFD_CLOEXEC);
    if (ftruncate(fd, (off_t)stride * h)) exit(1);
    void* data = mmap(NULL, (size_t)stride * h, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    cairo_surface_flush(image);
    memcpy(data, cairo_image_surface_get_data(image), (size_t)stride * h);
    munmap(data, (size_t)stride * h);
    struct wl_shm_pool* pool = wl_shm_create_pool(shm, fd, stride * h);
    struct wl_buffer* buffer = wl_shm_pool_create_buffer(pool, 0, w, h, stride, strchr(pattern, '-') ? WL_SHM_FORMAT_XRGB8888 : WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    wl_surface_attach(surface, buffer, 0, 0);
    wp_viewport_set_destination(viewport, width, height);
    if (damage) wl_surface_damage_buffer(surface, damage->x, damage->y, damage->width, damage->height);
    else wl_surface_damage_buffer(surface, 0, 0, w, h);
}

static void hex(cairo_t* c, unsigned rgb, double a) {
    cairo_set_source_rgba(c, (rgb >> 16) / 255.0, (rgb >> 8 & 255) / 255.0, (rgb & 255) / 255.0, a);
}
static void label(cairo_t* c, double x, double y, double size, unsigned rgb, const char* text) {
    cairo_select_font_face(c, "Pretendard", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(c, size);
    hex(c, rgb, 1);
    cairo_move_to(c, x, y);
    cairo_show_text(c, text);
}

static void blob(cairo_t* c, double x, double y, double r, unsigned rgb) {
    cairo_pattern_t* p = cairo_pattern_create_radial(x, y, 0, x, y, r);
    cairo_pattern_add_color_stop_rgba(p, 0, (rgb >> 16) / 255.0, (rgb >> 8 & 255) / 255.0, (rgb & 255) / 255.0, 1);
    cairo_pattern_add_color_stop_rgba(p, 1, (rgb >> 16) / 255.0, (rgb >> 8 & 255) / 255.0, (rgb & 255) / 255.0, 0);
    cairo_set_source(c, p); cairo_paint(c); cairo_pattern_destroy(p);
}
static void rounded(cairo_t* c, double x, double y, double w, double h, double r, unsigned rgb) {
    cairo_new_sub_path(c);
    cairo_arc(c, x + w - r, y + r, r, -1.5707963, 0); cairo_arc(c, x + w - r, y + h - r, r, 0, 1.5707963);
    cairo_arc(c, x + r, y + h - r, r, 1.5707963, 3.1415927); cairo_arc(c, x + r, y + r, r, 3.1415927, 4.712389);
    cairo_close_path(c); hex(c, rgb, 1); cairo_fill(c);
}
static void aurora(cairo_t* c) { // a vivid wallpaper: broad colors, and fine bright lines that show what is refracted
    hex(c, 0x1b1464, 1); cairo_paint(c);
    blob(c, 150, 60, 420, 0xff2d78); blob(c, 560, 40, 380, 0xff9f0a); blob(c, 980, 90, 420, 0x00c7be);
    blob(c, 1240, 420, 420, 0x5e5ce6); blob(c, 80, 520, 420, 0x0a84ff); blob(c, 520, 720, 460, 0xbf5af2); blob(c, 1000, 760, 380, 0x30d158);
    cairo_set_line_width(c, 5);
    for (int i = -20; i < 30; ++i) { hex(c, i % 2 ? 0xffffff : 0x0b0b2b, .55); cairo_move_to(c, i * 64, 0); cairo_line_to(c, i * 64 + 420, 800); cairo_stroke(c); }
}
static void browser(cairo_t* c, int night) {
    const unsigned strip = night ? 0x1f2020 : 0xdee1e6, bar = night ? 0x3c3c3c : 0xffffff, field = night ? 0x282828 : 0xeef1f6, ink = night ? 0xe8eaed : 0x202124,
                   soft = night ? 0xc4c7cc : 0x46494e, page = night ? 0x18181b : 0xffffff;
    static const unsigned icons[] = {0x4285f4, 0xea4335, 0x34a853, 0xfbbc04};
    static const char* titles[] = {"LumenGlass engine", "Hyprland Wiki", "Inbox (3)", "Liquid Glass, design notes"};
    hex(c, page, 1); cairo_paint(c);
    hex(c, strip, 1); cairo_rectangle(c, 0, 0, width, 41); cairo_fill(c);
    rounded(c, 12, 7, 220, 44, 10, bar);
    hex(c, bar, 1); cairo_rectangle(c, 0, 41, width, 43); cairo_fill(c);
    for (int i = 0; i < 4; ++i) {
        rounded(c, 24 + i * 226, 17, 14, 14, 3, icons[i]);
        label(c, 46 + i * 226, 29, 12.5, i ? soft : ink, titles[i]);
        label(c, 214 + i * 226, 29, 13, soft, "\303\227");
        if (i) { hex(c, soft, .5); cairo_rectangle(c, 12 + i * 226, 17, 1, 14); cairo_fill(c); }
    }
    label(c, 924, 30, 18, soft, "+");
    label(c, 18, 69, 17, ink, "\342\206\220"); label(c, 52, 69, 17, soft, "\342\206\222"); label(c, 86, 69, 17, ink, "\342\206\273");
    rounded(c, 122, 46, width - 262, 33, 16.5, field);
    rounded(c, 137, 57, 11, 11, 3, soft);
    label(c, 158, 67.5, 13.5, ink, "github.com/lumen/liquid-glass-engine/compositor");
    for (int i = 0; i < 3; ++i) rounded(c, width - 122 + i * 36, 54, 17, 17, i == 2 ? 8.5 : 4, i == 2 ? 0x8ab4f8 : soft);
    label(c, 60, 150, 30, ink, "The page stays exactly as it was");
    for (int i = 0; i < 17; ++i)
        label(c, 60, 190 + i * 28, 14, i % 3 ? soft : ink, "Everything below the bar belongs to the document: every letter, picture and line of it keeps its own pixels. 0123456789");
    rounded(c, width - 270, 190, 210, 150, 12, 0xff9f0a); rounded(c, width - 270, 360, 210, 150, 12, 0x0a84ff);
}
static void sidebar(cairo_t* c, int night) {
    const unsigned side = night ? 0x202326 : 0xeff0f1, view = night ? 0x141618 : 0xffffff, ink = night ? 0xfcfcfc : 0x232629, soft = night ? 0xc3c7ca : 0x474b4f, chosen = night ? 0x3b6f94 : 0x93cee9;
    static const char* places[] = {"Home", "Desktop", "Documents", "Downloads", "Music", "Pictures", "Videos", "Trash"};
    static const unsigned icons[] = {0x3daee9, 0xf67400, 0x27ae60, 0x9b59b6, 0xe74c3c, 0x1abc9c, 0xfdbc4b, 0x7f8c8d};
    hex(c, view, 1); cairo_paint(c);
    hex(c, side, 1); cairo_rectangle(c, 0, 0, 220, height); cairo_fill(c);
    label(c, 18, 32, 11.5, soft, "Places");
    rounded(c, 10, 74, 200, 28, 6, chosen);
    for (int i = 0; i < 8; ++i) {
        rounded(c, 20, 50 + i * 32, 16, 16, 4, icons[i]);
        label(c, 46, 63 + i * 32, 13.5, ink, places[i]);
    }
    label(c, 18, 338, 11.5, soft, "Threads");
    for (int i = 0; i < 9; ++i) label(c, 20, 366 + i * 28, 13, i % 2 ? soft : ink, i % 2 ? "Window accents, review" : "Glass on tab bars");
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 6; ++x) {
            rounded(c, 260 + x * 140, 60 + y * 150, 64, 52, 8, icons[(x + y) % 8]);
            label(c, 254 + x * 140, 134 + y * 150, 12.5, ink, (x + y) % 2 ? "shaders.hpp" : "host.cpp");
        }
}

static void paint_app(cairo_t* c) {
    const int glassy = side > 0 && !fullscreen; // behind a fullscreen window there is nothing
    hex(c, 0x2b5c8a, 1); cairo_paint(c);
    rounded(c, side + 60, 100, 300, 120, 12, 0xffd60a);
    label(c, side + 60, 280, 15, 0xffffff, "The document is opaque and keeps every pixel.");
    if (glassy) cairo_set_operator(c, CAIRO_OPERATOR_CLEAR); else hex(c, 0x6e6e73, 1);
    cairo_rectangle(c, 0, 0, width, HEADER); cairo_rectangle(c, 0, 0, side, height); cairo_fill(c);
    cairo_set_operator(c, CAIRO_OPERATOR_OVER);
    if (blank) return;
    label(c, 20, 29, 14, 0x101014, "Header");
    for (int i = 0; side > 0 && i < 9; ++i) label(c, 20, 90 + i * 30, 13, 0x101014, "Mailbox");
}
static void bar(cairo_t* c, int solid) { // the toolbar of a browser whose stylesheet made it transparent
    hex(c, 0xffffff, 1); cairo_paint(c);
    for (int i = 0; i < 17; ++i) label(c, 60, 130 + i * 28, 14, 0x202124, "Everything below the bar belongs to the document. 0123456789");
    cairo_set_operator(c, CAIRO_OPERATOR_SOURCE);
    hex(c, 0x3c3c3c, solid ? .4 : 0); cairo_rectangle(c, 0, 0, width, 84); cairo_fill(c);
    cairo_set_operator(c, CAIRO_OPERATOR_OVER);
    if (solid) for (int i = 0; i < 6; ++i) { label(c, 60 + i * 170, 30, 13, 0xffffff, "Tab, crisp ink"); rounded(c, 60 + i * 170, 48, 120, 24, 12, 0x8ab4f8); }
}

static void paint_window(void) {
    static const unsigned colors[] = {0xff2d55, 0xffcc00, 0x34c759, 0x007aff, 0xaf52de, 0xffffff, 0x101014, 0xff9500};
    cairo_t* c = cairo_create(image);
    cairo_scale(c, SCALE, SCALE);
    const int night = !!strstr(pattern, "-dark"), browsing = !strncmp(pattern, "browser", 7);
    if (app || strstr(pattern, "bar") == pattern + 5) {
        app ? paint_app(c) : bar(c, *pattern == 'a');
        cairo_destroy(c);
        return;
    }
    if (browsing || !strncmp(pattern, "sidebar", 7) || !strcmp(pattern, "aurora")) {
        browsing ? browser(c, night) : *pattern == 's' ? sidebar(c, night) : aurora(c);
        cairo_destroy(c);
        return;
    }
    const int stripes = !strcmp(pattern, "stripes");
    hex(c, !strcmp(pattern, "black") ? 0x000000 : !strcmp(pattern, "gray") ? 0x808080 : !strcmp(pattern, "pale") ? 0xbdbdbd : !strcmp(pattern, "red") ? 0xff0000 : !strcmp(pattern, "orange") ? 0xff8c00
         : !strcmp(pattern, "blue") ? 0x0000ff : 0xffffff, 1);
    cairo_paint(c);
    if (!strcmp(pattern, "split")) { hex(c, 0x000000, 1); cairo_rectangle(c, 0, 0, width, 540); cairo_fill(c); }
    if (stripes)
        for (int i = 0; i * 40 < width; ++i) {
            hex(c, colors[i % 8], 1);
            cairo_rectangle(c, i * 40, 0, 40, height);
            cairo_fill(c);
        }
    if (stripes || !strcmp(pattern, "text"))
        for (int y = 14; y < height; y += 24)
            for (int x = 4; x < width; x += 330)
                label(c, x, y, 13, (y / 24) % 2 ? 0x000000 : stripes ? 0xffffff : 0x3344aa, "The quick brown fox jumps over the lazy dog 0123456789");
    if (stripes)
        for (int y = 95; y < height; y += 120) { hex(c, 0x101014, 1); cairo_rectangle(c, 0, y, width, 3); cairo_fill(c); }
    cairo_destroy(c);
}

static void paint_glass(void) {
    const unsigned ink = dark ? 0xfdf7fe : 0x141317, secondary = dark ? 0xd5cfd9 : 0x3f3c44;
    cairo_t* c = cairo_create(image);
    cairo_set_operator(c, CAIRO_OPERATOR_CLEAR);
    cairo_paint(c);
    cairo_set_operator(c, CAIRO_OPERATOR_OVER);
    cairo_scale(c, SCALE, SCALE);
    if (blank) { cairo_destroy(c); return; }
    char text[96];
    snprintf(text, sizeof text, "LumenGlass   Workspace 1   Balanced Optical bar   count %d", counter);
    label(c, cards[0].x + 20, cards[0].y + 27, 14, ink, text);
    if (card_count < 2) { cairo_destroy(c); return; }
    label(c, cards[1].x + 26, cards[1].y + 44, 20, ink, "Focused Sheet, primary ink");
    for (int i = 0; i < 13; ++i)
        label(c, cards[1].x + 26, cards[1].y + 78 + i * 25, 13, i % 2 ? secondary : ink,
              i % 2 ? "Secondary label over a busy backdrop, 4.5 to 1" : "Primary label over a busy backdrop, 7 to 1");
    cairo_destroy(c);
}

static void app_replace(void) {
    const int32_t w[2][8] = {{1, 0, HEADER * 256, (int32_t)(side * 256), (height - HEADER) * 256, 0, 4 * 256, style}, {2, 0, 0, width * 256, HEADER * 256, 0, 4 * 256, style}};
    if (!glass) return;
    struct wl_array a;
    wl_array_init(&a);
    if (side > 0) memcpy(wl_array_add(&a, sizeof w), w, sizeof w);
    ++serial;
    lumen_glass_surface_v1_replace(glass, (uint32_t)(serial >> 32), (uint32_t)serial, side > 0 ? 1 : 2, width, height, &a);
    wl_array_release(&a);
}

// The lens is requested with the exact frame that no longer paints a fallback.
static void replace(uint32_t phase) {
    if (!glass) { printf("no glass object\n"); return; }
    if (use_frame) wl_surface_frame(surface); // marker, as the Qt bridge sends one
    struct wl_array a;
    wl_array_init(&a);
    for (size_t i = 0; phase != 2 && i < card_count; ++i) {
        const struct card* k = &cards[i];
        lumen_glass_surface_v1_set_profile(glass, k->id, k->profile, revision);
        const uint32_t style_word = (uint32_t)(k->ink ? (dark ? LIGHT_INK : DARK_INK) : NEUTRAL) | ((k->inv_alpha & 0xffu) << 8);
        const int32_t w[8] = {(int32_t)k->id, (int32_t)(k->x * 256), (int32_t)(k->y * 256), (int32_t)(k->w * 256), (int32_t)(k->h * 256),
                              (int32_t)(k->r * 256), k->power * 256, (int32_t)style_word};
        memcpy(wl_array_add(&a, sizeof w), w, sizeof w);
    }
    ++serial;
    lumen_glass_surface_v1_replace(glass, (uint32_t)(serial >> 32), (uint32_t)serial, phase, width, height, &a);
    wl_array_release(&a);
}

static void prepared(void* d, struct lumen_glass_surface_v1* g, uint32_t hi, uint32_t lo) {
    (void)d; (void)hi;
    printf("prepared %u\n", lo);
    if (late && g == glass && strcmp(getenv("GLASS_LATE"), "hold")) { replace(1); paint_glass(); attach(NULL); wl_surface_commit(surface); }
}
static void active(void* d, struct lumen_glass_surface_v1* g, uint32_t hi, uint32_t lo) { (void)d; (void)g; (void)hi; printf("active %u\n", lo); }
static void rejected(void* d, struct lumen_glass_surface_v1* g, uint32_t hi, uint32_t lo, uint32_t r) { (void)d; (void)g; (void)hi; printf("rejected %u reason %u\n", lo, r); }
static void revoked(void* d, struct lumen_glass_surface_v1* g, uint32_t r) { (void)d; (void)g; printf("revoked reason %u\n", r); }
static void backdrop_tone(void* d, struct lumen_glass_surface_v1* g, uint32_t tone, uint32_t luma) { (void)d; (void)g; if (late) dark = tone == 1; printf("tone %s %u\n", tone ? "dark" : "light", luma); }
static const struct lumen_glass_surface_v1_listener glass_listener = {prepared, active, rejected, revoked, backdrop_tone};

static void bind_glass(void) {
    if (!manager || !surface || (*pattern && !app)) return;
    glass = lumen_glass_manager_v1_get_surface(manager, surface);
    lumen_glass_surface_v1_add_listener(glass, &glass_listener, NULL);
}

static void resize(int w, int h) {
    if (w > 0) width = w;
    if (h > 0) height = h;
    if (image) cairo_surface_destroy(image);
    image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, (int)(width * SCALE + .5), (int)(height * SCALE + .5));
}
static void frame_done(void* d, struct wl_callback* c, uint32_t t);
static const struct wl_callback_listener frame_listener = {frame_done};
static void show(void) {
    if (app) app_replace();
    if (sweeping) wl_callback_add_listener(wl_surface_frame(surface), &frame_listener, NULL);
    *pattern ? paint_window() : paint_glass();
    attach(NULL);
    wl_surface_commit(surface);
}
static void frame_done(void* d, struct wl_callback* c, uint32_t t) { // a sidebar that is dragged, a step with every frame
    (void)d; (void)t;
    wl_callback_destroy(c);
    side = 260 - abs(++step % 160 - 80);
    show();
}
static void layer_configure(void* d, struct zwlr_layer_surface_v1* l, uint32_t s, uint32_t w, uint32_t h) {
    (void)d;
    zwlr_layer_surface_v1_ack_configure(l, s);
    if (configured++) return;
    resize((int)w, (int)h);
    if (late) replace(0); else show();
}
static void layer_closed(void* d, struct zwlr_layer_surface_v1* l) { (void)d; (void)l; printf("closed\n"); }
static const struct zwlr_layer_surface_v1_listener layer_listener = {layer_configure, layer_closed};
static struct wl_buffer* clear_buffer(int w, int h);
static void lock_configure(void* d, struct ext_session_lock_surface_v1* l, uint32_t s, uint32_t w, uint32_t h) {
    (void)d;
    ext_session_lock_surface_v1_ack_configure(l, s);
    resize((int)w, (int)h);
    show();
}
static const struct ext_session_lock_surface_v1_listener lock_surface_listener = {lock_configure};
static void lock_locked(void* d, struct ext_session_lock_v1* l) { (void)d; (void)l; printf("locked\n"); }
static void lock_finished(void* d, struct ext_session_lock_v1* l) { (void)d; (void)l; printf("refused\n"); }
static const struct ext_session_lock_v1_listener lock_listener = {lock_locked, lock_finished};
static void xdg_configure(void* d, struct xdg_surface* x, uint32_t s) {
    (void)d;
    xdg_surface_ack_configure(x, s);
    resize(0, 0);
    if (root) {
        wl_surface_attach(root, clear_buffer(8, 8), 0, 0);
        wp_viewport_set_destination(root_viewport, width, height);
        wl_surface_damage(root, 0, 0, width, height);
    }
    show();
    if (root) wl_surface_commit(root);
}
static const struct xdg_surface_listener xdg_listener = {xdg_configure};
static void top_configure(void* d, struct xdg_toplevel* t, int32_t w, int32_t h, struct wl_array* a) {
    (void)d; (void)t;
    uint32_t* state;
    fullscreen = 0;
    wl_array_for_each(state, a) fullscreen |= *state == XDG_TOPLEVEL_STATE_FULLSCREEN;
    if (w > 0) width = w;
    if (h > 0) height = h;
}
static void top_close(void* d, struct xdg_toplevel* t) { (void)d; (void)t; exit(0); }
static void top_bounds(void* d, struct xdg_toplevel* t, int32_t w, int32_t h) { (void)d; (void)t; (void)w; (void)h; }
static void top_caps(void* d, struct xdg_toplevel* t, struct wl_array* a) { (void)d; (void)t; (void)a; }
static const struct xdg_toplevel_listener top_listener = {top_configure, top_close, top_bounds, top_caps};
static void ping(void* d, struct xdg_wm_base* w, uint32_t s) { (void)d; xdg_wm_base_pong(w, s); }
static const struct xdg_wm_base_listener wm_listener = {ping};

static void global(void* d, struct wl_registry* r, uint32_t name, const char* i, uint32_t v) {
    (void)d;
    if (!strcmp(i, "wl_compositor")) compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
    else if (!strcmp(i, "wl_subcompositor")) subcompositor = wl_registry_bind(r, name, &wl_subcompositor_interface, 1);
    else if (!strcmp(i, "wl_shm")) shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    else if (!strcmp(i, "wp_viewporter")) viewporter = wl_registry_bind(r, name, &wp_viewporter_interface, 1);
    else if (!strcmp(i, "xdg_wm_base")) { wm = wl_registry_bind(r, name, &xdg_wm_base_interface, v < 5 ? v : 5); xdg_wm_base_add_listener(wm, &wm_listener, NULL); }
    else if (!strcmp(i, "zwlr_layer_shell_v1")) layers = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, 1);
    else if (!strcmp(i, "wl_output")) output = wl_registry_bind(r, name, &wl_output_interface, 1);
    else if (!strcmp(i, "ext_session_lock_manager_v1")) locks = wl_registry_bind(r, name, &ext_session_lock_manager_v1_interface, 1);
    else if (!strcmp(i, "lumen_glass_manager_v1")) {
        manager = wl_registry_bind(r, name, &lumen_glass_manager_v1_interface, v < 2 || getenv("GLASS_V1") ? 1 : 2);
        manager_name = name;
        printf("glass global added\n");
        bind_glass();
    }
}
static void global_gone(void* d, struct wl_registry* r, uint32_t name) {
    (void)d; (void)r;
    if (name == manager_name) { printf("glass global removed\n"); manager = NULL; }
}
static const struct wl_registry_listener registry_listener = {global, global_gone};

// A popup, of the layer or of the window, with one card of its own. Prepares on configure, activates on prepared.
static struct wl_surface* pop_surface;
static struct xdg_surface* pop_xdg;
static struct xdg_popup* pop;
static struct lumen_glass_surface_v1* pop_glass;
static struct wl_buffer* clear_buffer(int w, int h) {
    int fd = memfd_create("popup", MFD_CLOEXEC);
    if (ftruncate(fd, (off_t)w * h * 4)) exit(1);
    struct wl_shm_pool* p = wl_shm_create_pool(shm, fd, w * h * 4);
    struct wl_buffer* b = wl_shm_pool_create_buffer(p, 0, w, h, w * 4, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(p);
    close(fd);
    return b;
}
static void pop_replace(uint32_t phase) {
    const int32_t w[8] = {9, 10 * 256, 10 * 256, 240 * 256, 180 * 256, 16 * 256, 4 * 256, dark ? LIGHT_INK : DARK_INK};
    struct wl_array a;
    wl_array_init(&a);
    memcpy(wl_array_add(&a, sizeof w), w, sizeof w);
    lumen_glass_surface_v1_replace(pop_glass, 0, phase + 1, phase, 260, 200, &a);
    wl_array_release(&a);
    wl_surface_commit(pop_surface);
}
static void pop_prepared(void* d, struct lumen_glass_surface_v1* g, uint32_t hi, uint32_t lo) { prepared(d, g, hi, lo); pop_replace(1); }
static const struct lumen_glass_surface_v1_listener pop_listener = {pop_prepared, active, rejected, revoked, backdrop_tone};
static void pop_xdg_configure(void* d, struct xdg_surface* x, uint32_t s) {
    (void)d;
    xdg_surface_ack_configure(x, s);
    if (pop_glass) return;
    wl_surface_attach(pop_surface, clear_buffer(260, 200), 0, 0);
    wl_surface_damage(pop_surface, 0, 0, 260, 200);
    wl_surface_commit(pop_surface);
    pop_glass = lumen_glass_manager_v1_get_surface(manager, pop_surface);
    lumen_glass_surface_v1_add_listener(pop_glass, &pop_listener, NULL);
    pop_replace(0);
}
static const struct xdg_surface_listener pop_xdg_listener = {pop_xdg_configure};
static void pop_configure(void* d, struct xdg_popup* p, int32_t x, int32_t y, int32_t w, int32_t h) { (void)d; (void)p; (void)x; (void)y; (void)w; (void)h; }
static void pop_done(void* d, struct xdg_popup* p) { (void)d; (void)p; printf("popup done\n"); }
static void pop_repositioned(void* d, struct xdg_popup* p, uint32_t t) { (void)d; (void)p; (void)t; }
static const struct xdg_popup_listener pop_popup_listener = {pop_configure, pop_done, pop_repositioned};
static struct zwlr_layer_surface_v1* layer;
static void open_popup(void) {
    pop_surface = wl_compositor_create_surface(compositor);
    pop_xdg = xdg_wm_base_get_xdg_surface(wm, pop_surface);
    struct xdg_positioner* q = xdg_wm_base_create_positioner(wm);
    xdg_positioner_set_size(q, 260, 200);
    xdg_positioner_set_anchor_rect(q, 540, 480, 1, 1);
    xdg_positioner_set_gravity(q, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
    pop = xdg_surface_get_popup(pop_xdg, top_xdg, q);
    xdg_positioner_destroy(q);
    if (!top_xdg) zwlr_layer_surface_v1_get_popup(layer, pop);
    xdg_surface_add_listener(pop_xdg, &pop_xdg_listener, NULL);
    xdg_popup_add_listener(pop, &pop_popup_listener, NULL);
    wl_surface_commit(pop_surface);
}
static void close_popup(void) {
    lumen_glass_surface_v1_destroy(pop_glass); pop_glass = NULL;
    xdg_popup_destroy(pop); xdg_surface_destroy(pop_xdg); wl_surface_destroy(pop_surface);
}

// Its role goes and the wl_surface with its glass object stays, as with toolkits that keep a surface for the next menu.
static void drop_popup(void) { xdg_popup_destroy(pop); xdg_surface_destroy(pop_xdg); }

static void command(char* line) {
    double a, b, w, h, r; unsigned color; int id; char word[80];
    line[strcspn(line, "\n")] = 0;
    if (!strcmp(line, "prepare")) { replace(0); wl_surface_commit(surface); }
    else if (!strcmp(line, "activate")) { replace(1); paint_glass(); attach(NULL); wl_surface_commit(surface); }
    else if (!strcmp(line, "activate-bare")) { use_frame = 0; replace(1); wl_surface_commit(surface); use_frame = 1; } // nothing else pending
    else if (!strcmp(line, "wrong-size")) { width += 1; replace(1); width -= 1; wl_surface_commit(surface); }
    else if (!strcmp(line, "clear")) { replace(2); wl_surface_commit(surface); }
    else if (!strcmp(line, "unmap")) { wl_surface_attach(surface, NULL, 0, 0); wl_surface_commit(surface); }
    else if (!strcmp(line, "remap")) { configured = 0; wl_surface_commit(surface); }
    else if (!strcmp(line, "popup-open") || !strcmp(line, "menu-open")) open_popup();
    else if (!strcmp(line, "popup-close") || !strcmp(line, "menu-close")) close_popup();
    else if (!strcmp(line, "menu-drop")) drop_popup();
    else if (sscanf(line, "side %lf", &a) == 1) { side = a; show(); }
    else if (sscanf(line, "style %d", &style) == 1) show();
    else if (!strcmp(line, "sweep")) { sweeping = 1; show(); }
    else if (!strcmp(line, "stop")) sweeping = 0;
    else if (!strcmp(line, "blank")) { blank = !blank; if (app) paint_window(); else paint_glass(); attach(NULL); wl_surface_commit(surface); } // no labels, to measure the glass
    else if (!strcmp(line, "rebind")) bind_glass();
    else if (!strcmp(line, "destroy-glass")) { lumen_glass_surface_v1_destroy(glass); glass = NULL; }
    else if (!strcmp(line, "destroy-surface")) wl_surface_destroy(surface);
    else if (!strcmp(line, "garbage")) { struct wl_array x; wl_array_init(&x); memset(wl_array_add(&x, 37), 0xff, 37); lumen_glass_surface_v1_replace(glass, 0, (uint32_t)++serial, 1, width, height, &x); wl_array_release(&x); wl_surface_commit(surface); }
    else if (!strcmp(line, "text")) { // own foreground only
        ++counter; paint_glass();
        const struct card* k = &cards[0];
        attach(&(cairo_rectangle_int_t){(int)(k->x * SCALE), (int)(k->y * SCALE), (int)(k->w * SCALE), (int)(k->h * SCALE)});
        wl_surface_commit(surface);
    }
    else if (sscanf(line, "theme %79s", word) == 1) { dark = !strcmp(word, "dark"); replace(1); paint_glass(); attach(NULL); wl_surface_commit(surface); }
    else if (sscanf(line, "revision %79s", word) == 1) strcpy(revision, strcmp(word, "none") ? word : "");
    else if (sscanf(line, "move %d %lf %lf", &id, &a, &b) == 3) { cards[id - 1].x = a; cards[id - 1].y = b; replace(1); paint_glass(); attach(NULL); wl_surface_commit(surface); }
    else if (sscanf(line, "size %d %lf %lf %lf %lf %lf", &id, &a, &b, &w, &h, &r) == 6 && id >= 1 && id <= (int)card_count) {
        cards[id - 1].x = a; cards[id - 1].y = b; cards[id - 1].w = w; cards[id - 1].h = h; cards[id - 1].r = r;
        replace(1); paint_glass(); attach(NULL); wl_surface_commit(surface);
    }
    else if (sscanf(line, "alpha %d %lf", &id, &a) == 2 && id >= 1 && id <= (int)card_count) {
        long inv = (long)((1.0 - a) * 255.0 + 0.5);
        if (inv < 0) inv = 0;
        if (inv > 254) inv = 254;
        cards[id - 1].inv_alpha = (uint32_t)inv;
        replace(1);
        wl_surface_commit(surface);
    }
    else if (sscanf(line, "pattern %79s", word) == 1) { pattern = strdup(word); show(); }
    else if (sscanf(line, "damage %lf %lf %lf %lf %x", &a, &b, &w, &h, &color) == 5) { // window: one filled box, logical px
        cairo_t* c = cairo_create(image);
        cairo_scale(c, SCALE, SCALE);
        hex(c, color, 1);
        cairo_rectangle(c, a, b, w, h);
        cairo_fill(c);
        cairo_destroy(c);
        attach(&(cairo_rectangle_int_t){(int)(a * SCALE), (int)(b * SCALE), (int)(w * SCALE), (int)(h * SCALE)});
        wl_surface_commit(surface);
    }
    else if (!strcmp(line, "open")) { ext_session_lock_v1_unlock_and_destroy(lock); wl_display_roundtrip(display); exit(0); }
    else if (!strcmp(line, "quit")) { wl_display_flush(display); exit(0); }
    else if (*line) printf("unknown command: %s\n", line);
}

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc < 3 || !(display = wl_display_connect(NULL))) return 1;
    struct wl_registry* registry = wl_display_get_registry(display);
    const int window = !strcmp(argv[1], "window"), paper = !strcmp(argv[1], "paper"), locking = !strcmp(argv[1], "lock"); // a wallpaper
    late = !!getenv("GLASS_LATE");
    if (window || paper || locking) { pattern = argv[2]; app = window && !strcmp(pattern, "app"); } else dark = !strcmp(argv[2], "dark");
    wl_registry_add_listener(registry, &registry_listener, NULL);
    wl_display_roundtrip(display);
    surface = wl_compositor_create_surface(compositor);
    viewport = wp_viewporter_get_viewport(viewporter, surface);
    if (window) {
        if (getenv("APP_SUB")) {
            root = wl_compositor_create_surface(compositor);
            root_viewport = wp_viewporter_get_viewport(viewporter, root);
            wl_subsurface_set_desync(wl_subcompositor_get_subsurface(subcompositor, surface, root));
        }
        struct xdg_surface* x = top_xdg = xdg_wm_base_get_xdg_surface(wm, root ? root : surface);
        struct xdg_toplevel* t = xdg_surface_get_toplevel(x);
        xdg_surface_add_listener(x, &xdg_listener, NULL);
        xdg_toplevel_add_listener(t, &top_listener, NULL);
        xdg_toplevel_set_app_id(t, argc > 3 ? argv[3] : "backdrop");
        bind_glass(); // only an application with glass of its own
    } else if (locking) {
        lock = ext_session_lock_manager_v1_lock(locks);
        ext_session_lock_v1_add_listener(lock, &lock_listener, NULL);
        ext_session_lock_surface_v1_add_listener(ext_session_lock_v1_get_lock_surface(lock, surface, output), &lock_surface_listener, NULL);
    } else {
        if (getenv("GLASS_NS")) { cards[0] = (struct card){1, 900, 600, 220, 64, 32, 2, 1, 1, 0}; card_count = 1; }
        struct zwlr_layer_surface_v1* l = layer = zwlr_layer_shell_v1_get_layer_surface(layers, surface, NULL, paper ? ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND : getenv("GLASS_OVER") ? ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY : ZWLR_LAYER_SHELL_V1_LAYER_TOP, paper ? "paper" : getenv("GLASS_NS") ? getenv("GLASS_NS") : "lumen-e2e");
        zwlr_layer_surface_v1_set_anchor(l, 15);
        zwlr_layer_surface_v1_set_exclusive_zone(l, -1);
        zwlr_layer_surface_v1_add_listener(l, &layer_listener, NULL);
        if (!paper) bind_glass();
    }
    if (!locking) wl_surface_commit(root ? root : surface); // that one has to wait for its size

    struct pollfd fds[2] = {{wl_display_get_fd(display), POLLIN, 0}, {0, POLLIN, 0}};
    char buffer[1024]; size_t used = 0;
    for (;;) {
        while (wl_display_prepare_read(display)) wl_display_dispatch_pending(display);
        wl_display_flush(display);
        fds[1].fd = image || locking ? 0 : -1; // no command before there is something to draw on, however busy the machine is
        fds[1].revents = 0;
        poll(fds, 2, -1);
        if (fds[0].revents & POLLIN) wl_display_read_events(display); else wl_display_cancel_read(display);
        if (wl_display_dispatch_pending(display) < 0 || fds[0].revents & (POLLHUP | POLLERR)) {
            printf("disconnected: %d\n", wl_display_get_error(display));
            return 2;
        }
        if (fds[1].revents & POLLIN) {
            ssize_t n = read(0, buffer + used, sizeof buffer - 1 - used);
            if (n <= 0) return 0;
            used += (size_t)n; buffer[used] = 0;
            char* line = buffer; char* end;
            while ((end = strchr(line, '\n'))) { *end = 0; command(line); line = end + 1; }
            used = strlen(line); memmove(buffer, line, used + 1);
        }
    }
}
