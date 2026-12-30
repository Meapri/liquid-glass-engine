// Headless Wayland compositor for the bridge tests. It logs every surface
// request as one JSON line on stdout and takes commands on stdin:
//   policy prepare ok|reject|silent    policy activate ok|reject
//   global on|off      revoke REASON      quit
#include <wayland-server.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <unistd.h>
#include <vector>

#include "lumen-glass-v1-server.h"
#include "wlr-layer-shell-unstable-v1-server.h"
#include "xdg-shell-server.h"

static wl_display* display;
static wl_event_loop* loop;
static wl_global* glassGlobal;
static std::string preparePolicy = "ok", activatePolicy = "ok";
static int nextSurface = 0;

static double now() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return double(t.tv_sec) * 1e3 + double(t.tv_nsec) / 1e6;
}
template <typename... A>
static void say(const char* event, int surface, const char* format = "", A... args) {
    std::printf("{\"t\":%.3f,\"ev\":\"%s\",\"s\":%d", now(), event, surface);
    std::printf(format, args...);
    std::printf("}\n");
    std::fflush(stdout);
}

struct Glass;
struct Surface {
    int id = ++nextSurface;
    wl_resource* res{};
    wl_resource* buffer{};
    bool attached = false;
    std::vector<wl_resource*> pendingFrames, frames;
    wl_event_source* timer{};
    Glass* glass{};
    wl_resource *layer{}, *xdg{}, *toplevel{}, *popup{};
    int w = 0, h = 0;
    uint32_t anchor = 0;
    bool configured = false;
};
struct Glass {
    wl_resource* res{};
    Surface* surface{};
    int id = 0;
    bool pending = false, holds = false;
    uint32_t hi = 0, lo = 0, phase = 0;
};
static std::vector<Glass*> glasses;

static void destroyRequest(wl_client*, wl_resource* r) { wl_resource_destroy(r); }
template <typename... A> static void ignore(A...) {}
template <typename T> static T* get(wl_resource* r) { return static_cast<T*>(wl_resource_get_user_data(r)); }
static wl_resource* make(wl_client* c, const wl_interface* i, int v, uint32_t id, const void* impl, void* data,
                         wl_resource_destroy_func_t destroy = nullptr) {
    auto* r = wl_resource_create(c, i, v, id);
    wl_resource_set_implementation(r, impl, data, destroy);
    return r;
}

// ---- glass ----
static void setProfile(wl_client*, wl_resource* r, uint32_t card, uint32_t profile, const char* palette) {
    say("set_profile", get<Glass>(r)->id, ",\"card\":%u,\"profile\":%u,\"palette\":\"%s\"", card, profile, palette);
}
static void replace(wl_client*, wl_resource* r, uint32_t hi, uint32_t lo, uint32_t phase, int32_t w, int32_t h, wl_array* cards) {
    auto* g = get<Glass>(r);
    std::string hex;
    char two[3];
    for (size_t i = 0; i < cards->size; ++i) {
        std::snprintf(two, 3, "%02x", static_cast<unsigned char*>(cards->data)[i]);
        hex += two;
    }
    say("replace", g->id, ",\"serial\":%llu,\"phase\":%u,\"w\":%d,\"h\":%d,\"cards\":\"%s\"",
        (unsigned long long)hi << 32 | lo, phase, w, h, hex.c_str());
    g->pending = true;
    g->hi = hi, g->lo = lo, g->phase = phase;
}
static constexpr struct lumen_glass_surface_v1_interface glassImpl{destroyRequest, setProfile, replace};
static void getSurface(wl_client* c, wl_resource*, uint32_t id, wl_resource* surface) {
    auto* g = new Glass;
    g->surface = get<Surface>(surface);
    g->id = g->surface->id;
    g->surface->glass = g;
    g->res = make(c, &lumen_glass_surface_v1_interface, 1, id, &glassImpl, g, [](wl_resource* res) {
        auto* dead = get<Glass>(res);
        say("glass_destroy", dead->id, ",\"surface_alive\":%s", dead->surface ? "true" : "false");
        if (dead->surface)
            dead->surface->glass = nullptr;
        std::erase(glasses, dead);
        delete dead;
    });
    glasses.push_back(g);
    say("get_surface", g->id);
}
static constexpr struct lumen_glass_manager_v1_interface managerImpl{destroyRequest, getSurface};
static void glassCommit(Glass* g) {
    if (!g->pending)
        return;
    g->pending = false;
    const auto& policy = g->phase == 0 ? preparePolicy : activatePolicy;
    if (g->phase == 2) {
        g->holds = false;
    } else if (policy == "reject") {
        lumen_glass_surface_v1_send_rejected(g->res, g->hi, g->lo, LUMEN_GLASS_SURFACE_V1_REASON_OVER_BUDGET);
    } else if (policy == "ok" && g->phase == 0) {
        lumen_glass_surface_v1_send_prepared(g->res, g->hi, g->lo);
    } else if (policy == "ok") {
        g->holds = true;
        lumen_glass_surface_v1_send_active(g->res, g->hi, g->lo);
    }
}

// ---- wl_surface ----
static void fireFrames(Surface* s) {
    for (auto* f : s->frames) {
        wl_callback_send_done(f, uint32_t(now()));
        wl_resource_destroy(f);
    }
    s->frames.clear();
}
static void configure(Surface* s) {
    s->configured = true;
    const auto serial = wl_display_next_serial(display);
    if (s->layer) {
        // Anchored on both sides means "fill the 800x600 output".
        const bool wide = (s->anchor & 12) == 12, tall = (s->anchor & 3) == 3;
        zwlr_layer_surface_v1_send_configure(s->layer, serial, wide && !s->w ? 800 : s->w, tall && !s->h ? 600 : s->h);
    } else {
        wl_array states;
        wl_array_init(&states);
        if (s->toplevel)
            xdg_toplevel_send_configure(s->toplevel, 0, 0, &states);
        if (s->popup)
            xdg_popup_send_configure(s->popup, 0, 0, 100, 60);
        xdg_surface_send_configure(s->xdg, serial);
    }
}
static void commit(wl_client*, wl_resource* r) {
    auto* s = get<Surface>(r);
    unsigned pixel = 0;
    int w = 0, h = 0;
    if (auto* shm = s->buffer ? wl_shm_buffer_get(s->buffer) : nullptr) {
        w = wl_shm_buffer_get_width(shm), h = wl_shm_buffer_get_height(shm);
        wl_shm_buffer_begin_access(shm);
        if (w > 60 && h > 40) // inside the first test card, clear of its foreground
            std::memcpy(&pixel, static_cast<char*>(wl_shm_buffer_get_data(shm)) + 40 * wl_shm_buffer_get_stride(shm) + 60 * 4, 4);
        wl_shm_buffer_end_access(shm);
    }
    say("commit", s->id, ",\"kind\":\"%s\",\"pixel\":\"%08x\",\"bw\":%d,\"bh\":%d",
        !s->attached ? "none" : s->buffer ? "buffer" : "null", pixel, w, h);
    if (s->buffer)
        wl_buffer_send_release(s->buffer);
    if (s->attached && !s->buffer)
        s->configured = false;
    s->buffer = nullptr;
    s->attached = false;
    if (s->glass)
        glassCommit(s->glass);
    if (!s->pendingFrames.empty()) {
        s->frames.insert(s->frames.end(), s->pendingFrames.begin(), s->pendingFrames.end());
        s->pendingFrames.clear();
        wl_event_source_timer_update(s->timer, 16);
    }
    if (!s->configured && (s->layer || s->xdg))
        configure(s);
}
static constexpr struct wl_surface_interface surfaceImpl{
    .destroy = destroyRequest,
    .attach = [](wl_client*, wl_resource* r, wl_resource* b, int, int) {
        get<Surface>(r)->buffer = b;
        get<Surface>(r)->attached = true;
    },
    .damage = ignore,
    .frame = [](wl_client* c, wl_resource* r, uint32_t id) {
        auto* s = get<Surface>(r);
        say("frame", s->id);
        s->pendingFrames.push_back(make(c, &wl_callback_interface, 1, id, nullptr, nullptr));
    },
    .set_opaque_region = ignore, .set_input_region = ignore, .commit = commit,
    .set_buffer_transform = ignore, .set_buffer_scale = ignore, .damage_buffer = ignore, .offset = ignore,
};
static constexpr struct wl_region_interface regionImpl{destroyRequest, ignore, ignore};
static constexpr struct wl_compositor_interface compositorImpl{
    [](wl_client* c, wl_resource* r, uint32_t id) {
        auto* s = new Surface;
        s->res = make(c, &wl_surface_interface, wl_resource_get_version(r), id, &surfaceImpl, s, [](wl_resource* res) {
            auto* dead = get<Surface>(res);
            say("surface_destroy", dead->id, ",\"glass_alive\":%s", dead->glass ? "true" : "false");
            if (dead->glass)
                dead->glass->surface = nullptr;
            for (auto* role : {dead->layer, dead->xdg})
                if (role)
                    wl_resource_set_user_data(role, nullptr);
            for (auto* f : dead->pendingFrames)
                wl_resource_destroy(f);
            for (auto* f : dead->frames)
                wl_resource_destroy(f);
            wl_event_source_remove(dead->timer);
            delete dead;
        });
        s->timer = wl_event_loop_add_timer(loop, [](void* d) { fireFrames(static_cast<Surface*>(d)); return 0; }, s);
    },
    [](wl_client* c, wl_resource*, uint32_t id) { make(c, &wl_region_interface, 1, id, &regionImpl, nullptr); },
};
static constexpr struct wl_subsurface_interface subsurfaceImpl{destroyRequest, ignore, ignore, ignore, ignore, ignore};
static constexpr struct wl_subcompositor_interface subcompositorImpl{
    destroyRequest, [](wl_client* c, wl_resource*, uint32_t id, wl_resource*, wl_resource*) {
        make(c, &wl_subsurface_interface, 1, id, &subsurfaceImpl, nullptr);
    }};

// ---- shells ----
static constexpr struct zwlr_layer_surface_v1_interface layerImpl{
    .set_size = [](wl_client*, wl_resource* r, uint32_t w, uint32_t h) { if (auto* s = get<Surface>(r)) s->w = int(w), s->h = int(h); },
    .set_anchor = [](wl_client*, wl_resource* r, uint32_t a) { if (auto* s = get<Surface>(r)) s->anchor = a; },
    .set_exclusive_zone = ignore, .set_margin = ignore, .set_keyboard_interactivity = ignore,
    .get_popup = ignore, .ack_configure = ignore, .destroy = destroyRequest, .set_layer = ignore,
    .set_exclusive_edge = ignore,
};
static constexpr struct zwlr_layer_shell_v1_interface layerShellImpl{
    .get_layer_surface = [](wl_client* c, wl_resource* r, uint32_t id, wl_resource* surface, wl_resource*, uint32_t, const char*) {
        auto* s = get<Surface>(surface);
        s->configured = false;
        s->layer = make(c, &zwlr_layer_surface_v1_interface, wl_resource_get_version(r), id, &layerImpl, s,
                        [](wl_resource* res) { if (auto* s = get<Surface>(res)) s->layer = nullptr; });
    },
    .destroy = destroyRequest,
};
static constexpr struct xdg_toplevel_interface toplevelImpl{
    destroyRequest, ignore, ignore, ignore, ignore, ignore, ignore, ignore, ignore, ignore, ignore, ignore, ignore, ignore};
static constexpr struct xdg_popup_interface popupImpl{destroyRequest, ignore, ignore};
static constexpr struct xdg_positioner_interface positionerImpl{
    destroyRequest, ignore, ignore, ignore, ignore, ignore, ignore, ignore, ignore, ignore};
static constexpr struct xdg_surface_interface xdgImpl{
    .destroy = destroyRequest,
    .get_toplevel = [](wl_client* c, wl_resource* r, uint32_t id) {
        get<Surface>(r)->toplevel = make(c, &xdg_toplevel_interface, 1, id, &toplevelImpl, nullptr);
    },
    .get_popup = [](wl_client* c, wl_resource* r, uint32_t id, wl_resource*, wl_resource*) {
        get<Surface>(r)->popup = make(c, &xdg_popup_interface, 1, id, &popupImpl, nullptr);
    },
    .set_window_geometry = ignore, .ack_configure = ignore,
};
static constexpr struct xdg_wm_base_interface wmImpl{
    destroyRequest,
    [](wl_client* c, wl_resource*, uint32_t id) { make(c, &xdg_positioner_interface, 1, id, &positionerImpl, nullptr); },
    [](wl_client* c, wl_resource*, uint32_t id, wl_resource* surface) {
        auto* s = get<Surface>(surface);
        s->xdg = make(c, &xdg_surface_interface, 1, id, &xdgImpl, s,
                      [](wl_resource* res) { if (auto* s = get<Surface>(res)) s->xdg = s->toplevel = s->popup = nullptr; });
    },
    ignore};

template <const wl_interface* I, const auto* Impl>
static void bind(wl_client* c, void*, uint32_t v, uint32_t id) { make(c, I, int(v), id, Impl, nullptr); }
static void bindOutput(wl_client* c, void*, uint32_t v, uint32_t id) {
    static constexpr struct wl_output_interface impl{destroyRequest};
    auto* r = make(c, &wl_output_interface, int(v), id, &impl, nullptr);
    wl_output_send_geometry(r, 0, 0, 200, 150, 0, "mock", "mock", 0);
    wl_output_send_mode(r, WL_OUTPUT_MODE_CURRENT, 800, 600, 60000);
    wl_output_send_scale(r, 1);
    wl_output_send_name(r, "MOCK-1");
    wl_output_send_done(r);
}
static void glassGlobalSet(bool on) {
    if (on && !glassGlobal) {
        glassGlobal = wl_global_create(display, &lumen_glass_manager_v1_interface, 1, nullptr,
                                       bind<&lumen_glass_manager_v1_interface, &managerImpl>);
    } else if (!on && glassGlobal) {
        wl_global_remove(glassGlobal); // left allocated so late binds stay valid
        glassGlobal = nullptr;
    }
}

static int command(int fd, uint32_t, void*) {
    static std::string buffer;
    char chunk[256];
    const auto n = read(fd, chunk, sizeof chunk);
    if (n <= 0) {
        wl_display_terminate(display);
        return 0;
    }
    buffer.append(chunk, size_t(n));
    for (size_t end; (end = buffer.find('\n')) != std::string::npos; buffer.erase(0, end + 1)) {
        const auto line = buffer.substr(0, end);
        if (line.starts_with("policy prepare ")) preparePolicy = line.substr(15);
        else if (line.starts_with("policy activate ")) activatePolicy = line.substr(16);
        else if (line == "global on") glassGlobalSet(true);
        else if (line == "global off") glassGlobalSet(false);
        else if (line.starts_with("revoke ")) {
            for (auto* g : glasses)
                g->holds = false, lumen_glass_surface_v1_send_revoked(g->res, uint32_t(std::atoi(line.c_str() + 7)));
        } else if (line == "quit") wl_display_terminate(display);
        say("cmd", 0, ",\"line\":\"%s\"", line.c_str());
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 3)
        return 2;
    display = wl_display_create();
    loop = wl_display_get_event_loop(display);
    if (wl_display_add_socket(display, argv[1]) != 0)
        return 1;
    wl_display_init_shm(display);
    wl_global_create(display, &wl_compositor_interface, 5, nullptr, bind<&wl_compositor_interface, &compositorImpl>);
    wl_global_create(display, &wl_subcompositor_interface, 1, nullptr, bind<&wl_subcompositor_interface, &subcompositorImpl>);
    wl_global_create(display, &wl_output_interface, 4, nullptr, bindOutput);
    wl_global_create(display, &xdg_wm_base_interface, 1, nullptr, bind<&xdg_wm_base_interface, &wmImpl>);
    wl_global_create(display, &zwlr_layer_shell_v1_interface, 4, nullptr, bind<&zwlr_layer_shell_v1_interface, &layerShellImpl>);
    glassGlobalSet(std::strcmp(argv[2], "on") == 0);
    wl_event_loop_add_fd(loop, 0, WL_EVENT_READABLE, command, nullptr);
    say("ready", 0);
    wl_display_run(display);
    wl_display_destroy_clients(display);
    return 0;
}
