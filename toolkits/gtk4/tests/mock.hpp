#pragma once

// A Wayland compositor on a thread of the test itself. It checks requests as the real one does: `prepare` is
// answered at once, `activate` with the commit it arrives in, and only for a list that fits that commit.
#include <wayland-server.h>

#include "lumen-glass-v1-server-protocol.h"
#include "xdg-shell-server-protocol.h"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <sys/eventfd.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

namespace mock {

struct Card {
    uint32_t id{};
    double x{}, y{}, w{}, h{}, r{}, power{};
    uint32_t style{};
    bool operator==(const Card&) const = default;
};
struct Picture {
    int w{}, h{};
    std::vector<uint32_t> pixels;
    [[nodiscard]] uint32_t at(int x, int y) const { return x < 0 || y < 0 || x >= w || y >= h ? 0 : pixels[size_t(y) * size_t(w) + size_t(x)]; }
    [[nodiscard]] int alpha(int x, int y) const { return int(at(x, y) >> 24); }
};
struct Surface { // everything a test looks at
    int id{};
    bool popup{}, mapped{}, glass{}, held{}; // held: the compositor owns cards of it
    std::vector<Card> cards;                 // of the last applied activation
    std::map<uint32_t, uint32_t> profiles;
    std::vector<uint32_t> phases;            // every replace so far
    Picture picture;
    int commits{};
    bool transparentWithoutGlass{};          // ever showed a hole that no glass was behind
};
enum class Policy { ok, reject, silent };

class Compositor {
  public:
    explicit Compositor(bool glass) {
        display_ = wl_display_create();
        socket_ = wl_display_add_socket_auto(display_);
        wl_display_init_shm(display_);
        wl_display_add_protocol_logger(display_, [](void* self, wl_protocol_logger_type type, const wl_protocol_logger_message*) {
            if (type == WL_PROTOCOL_LOGGER_REQUEST)
                ++static_cast<Compositor*>(self)->requests;
        }, this);
        global<&wl_compositor_interface, &compositorImpl>(5);
        global<&wl_subcompositor_interface, &subcompositorImpl>(1);
        global<&wl_data_device_manager_interface, &dataImpl>(3);
        global<&xdg_wm_base_interface, &wmImpl>(3);
        wl_global_create(display_, &wl_output_interface, 4, this, [](wl_client* c, void*, uint32_t v, uint32_t id) {
            auto* r = make(c, &wl_output_interface, int(v), id, &outputImpl, nullptr);
            wl_output_send_geometry(r, 0, 0, 300, 200, 0, "mock", "mock", 0);
            wl_output_send_mode(r, WL_OUTPUT_MODE_CURRENT, 1280, 800, 60000);
            wl_output_send_scale(r, 1);
            wl_output_send_done(r);
        });
        if (glass)
            publish(true);
        wake_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        wl_event_loop_add_fd(wl_display_get_event_loop(display_), wake_, WL_EVENT_READABLE, [](int fd, uint32_t, void* data) {
            uint64_t n;
            (void)!read(fd, &n, sizeof n);
            auto& self = *static_cast<Compositor*>(data);
            std::vector<std::function<void()>> jobs;
            { std::lock_guard l(self.lock_); jobs.swap(self.jobs_); }
            for (auto& job : jobs)
                job();
            return 0;
        }, this);
        thread_ = std::thread([this] { wl_display_run(display_); });
    }
    [[nodiscard]] const char* socket() const { return socket_; }

    // From the test's thread.
    void run(std::function<void()> job) {
        std::lock_guard l(lock_);
        jobs_.push_back(std::move(job));
        const uint64_t one = 1;
        (void)!write(wake_, &one, sizeof one);
    }
    [[nodiscard]] std::vector<Surface> surfaces() {
        std::lock_guard l(lock_);
        std::vector<Surface> out;
        for (auto* s : all_)
            out.push_back(s->seen);
        return out;
    }
    [[nodiscard]] Surface find(bool popup) { // the newest mapped one, or one without an id
        const auto s = surfaces();
        for (auto it = s.rbegin(); it != s.rend(); ++it)
            if (it->popup == popup && it->mapped)
                return *it;
        return {};
    }
    void setGlobal(bool on) { run([this, on] { publish(on); }); }
    void revoke(uint32_t reason) {
        run([this, reason] {
            for (auto* s : all_)
                if (s->glass && s->seen.held) {
                    { std::lock_guard l(lock_); s->seen.held = false; }
                    lumen_glass_surface_v1_send_revoked(s->glass, reason);
                }
        });
    }
    void tone(bool dark) {
        run([this, dark] {
            for (auto* s : all_)
                if (s->glass && wl_resource_get_version(s->glass) >= 2)
                    lumen_glass_surface_v1_send_backdrop_tone(s->glass, dark, dark ? 100 : 900);
        });
    }
    void resize(int w, int h) {
        run([this, w, h] {
            for (auto* s : all_)
                if (s->toplevel) {
                    s->w = w, s->h = h;
                    configure(s);
                }
        });
    }
    void close() {
        run([this] { wl_display_terminate(display_); });
        thread_.join();
    }

    std::atomic<Policy> prepare{Policy::ok}, activate{Policy::ok};
    std::atomic<int> refuse{0}; // so many prepares, before the policy applies
    std::atomic<long> requests{0};
    std::atomic<uint32_t> bound{0};

  private:
    struct Live {
        Compositor* self{};
        Surface seen;
        wl_resource *res{}, *buffer{}, *xdg{}, *toplevel{}, *popup{}, *glass{};
        bool attached{}, configured{};
        int w{}, h{}, pw{}, ph{};
        std::vector<wl_resource*> frames;
        std::map<uint32_t, uint32_t> profiles;
        bool staged{};
        uint32_t hi{}, lo{}, phase{};
        int gw{}, gh{};
        std::vector<Card> cards;
    };
    struct Positioner { int w{}, h{}; };

    template <class T> static T* get(wl_resource* r) { return static_cast<T*>(wl_resource_get_user_data(r)); }
    static void gone(wl_client*, wl_resource* r) { wl_resource_destroy(r); }
    template <class... A> static void ignore(A...) {}
    static wl_resource* make(wl_client* c, const wl_interface* i, int v, uint32_t id, const void* impl, void* data, wl_resource_destroy_func_t end = nullptr) {
        auto* r = wl_resource_create(c, i, v, id);
        wl_resource_set_implementation(r, impl, data, end);
        return r;
    }
    template <const wl_interface* I, const auto* Impl> wl_global* global(int version) {
        return wl_global_create(display_, I, version, this, [](wl_client* c, void* self, uint32_t v, uint32_t id) { make(c, I, int(v), id, Impl, self); });
    }
    void publish(bool on) {
        if (on && !glass_)
            glass_ = wl_global_create(display_, &lumen_glass_manager_v1_interface, 2, this, [](wl_client* c, void* self, uint32_t v, uint32_t id) {
                static_cast<Compositor*>(self)->bound = v;
                make(c, &lumen_glass_manager_v1_interface, int(v), id, &managerImpl, self);
            });
        else if (!on && glass_)
            wl_global_remove(std::exchange(glass_, nullptr));
    }
    static void configure(Live* s) {
        s->configured = true;
        if (s->toplevel) {
            wl_array states;
            wl_array_init(&states);
            if (s->w) // sized by the compositor, as a tiled window is
                *static_cast<uint32_t*>(wl_array_add(&states, 4)) = XDG_TOPLEVEL_STATE_ACTIVATED;
            xdg_toplevel_send_configure(s->toplevel, s->w, s->h, &states);
            wl_array_release(&states);
        }
        if (s->popup)
            xdg_popup_send_configure(s->popup, 0, 0, s->pw, s->ph);
        xdg_surface_send_configure(s->xdg, wl_display_next_serial(s->self->display_));
    }
    static void commit(wl_client*, wl_resource* r) {
        auto* s = get<Live>(r);
        auto& self = *s->self;
        {
            std::lock_guard l(self.lock_);
            ++s->seen.commits;
            if (s->attached) {
                s->seen.mapped = s->buffer;
                if (auto* shm = s->buffer ? wl_shm_buffer_get(s->buffer) : nullptr) {
                    auto& p = s->seen.picture;
                    p.w = wl_shm_buffer_get_width(shm), p.h = wl_shm_buffer_get_height(shm);
                    p.pixels.resize(size_t(p.w) * size_t(p.h));
                    wl_shm_buffer_begin_access(shm);
                    for (int y = 0; y < p.h; ++y)
                        std::memcpy(&p.pixels[size_t(y) * size_t(p.w)], static_cast<char*>(wl_shm_buffer_get_data(shm)) + y * wl_shm_buffer_get_stride(shm), size_t(p.w) * 4);
                    wl_shm_buffer_end_access(shm);
                } else if (!s->buffer) {
                    s->seen.held = false;
                    s->configured = false;
                }
            }
        }
        if (s->buffer)
            wl_buffer_send_release(s->buffer);
        s->buffer = nullptr;
        s->attached = false;
        if (std::exchange(s->staged, false) && s->glass) {
            const bool fits = s->gw == s->seen.picture.w && s->gh == s->seen.picture.h;
            const auto policy = self.activate.load();
            if (s->phase == LUMEN_GLASS_SURFACE_V1_PHASE_CLEAR) {
                std::lock_guard l(self.lock_);
                s->seen.held = false;
                s->seen.cards.clear();
            } else if (!fits || policy == Policy::reject)
                lumen_glass_surface_v1_send_rejected(s->glass, s->hi, s->lo, fits ? LUMEN_GLASS_SURFACE_V1_REASON_OVER_BUDGET : LUMEN_GLASS_SURFACE_V1_REASON_INVALID);
            else if (policy == Policy::ok) {
                { std::lock_guard l(self.lock_); s->seen.held = true; s->seen.cards = s->cards; s->seen.profiles = s->profiles; }
                lumen_glass_surface_v1_send_active(s->glass, s->hi, s->lo);
            }
        }
        if (!s->cards.empty() && s->seen.mapped && !s->seen.held) { // the top edge of an accent carries no text
            const auto& c = s->cards.front();
            std::lock_guard l(self.lock_);
            s->seen.transparentWithoutGlass |= s->seen.picture.alpha(int(c.x + c.w / 2), int(c.y) + 3) < 255;
        }
        for (auto* f : std::exchange(s->frames, {})) {
            wl_callback_send_done(f, wl_display_get_serial(self.display_));
            wl_resource_destroy(f);
        }
        if (!s->configured && s->xdg && (s->toplevel || s->popup))
            configure(s);
    }
    static void replace(wl_client*, wl_resource* r, uint32_t hi, uint32_t lo, uint32_t phase, int32_t w, int32_t h, wl_array* cards) {
        auto* s = get<Live>(r);
        if (!s)
            return;
        auto& self = *s->self;
        { std::lock_guard l(self.lock_); s->seen.phases.push_back(phase); }
        std::vector<Card> list;
        for (size_t at = 0; at + 32 <= cards->size; at += 32) {
            int32_t v[8];
            std::memcpy(v, static_cast<char*>(cards->data) + at, 32);
            list.push_back({uint32_t(v[0]), v[1] / 256.0, v[2] / 256.0, v[3] / 256.0, v[4] / 256.0, v[5] / 256.0, v[6] / 256.0, uint32_t(v[7])});
        }
        if (phase == LUMEN_GLASS_SURFACE_V1_PHASE_PREPARE) {
            s->cards = list;
            const bool early = self.refuse > 0 && self.refuse-- > 0;
            if (early || self.prepare == Policy::reject)
                lumen_glass_surface_v1_send_rejected(r, hi, lo, LUMEN_GLASS_SURFACE_V1_REASON_UNAVAILABLE);
            else if (self.prepare == Policy::ok)
                lumen_glass_surface_v1_send_prepared(r, hi, lo);
            return;
        }
        s->staged = true;
        s->hi = hi, s->lo = lo, s->phase = phase, s->gw = w, s->gh = h;
        if (phase == LUMEN_GLASS_SURFACE_V1_PHASE_ACTIVATE)
            s->cards = std::move(list);
    }

    static const struct wl_output_interface outputImpl;
    static const struct wl_region_interface regionImpl;
    static const struct wl_subsurface_interface subsurfaceImpl;
    static const struct wl_subcompositor_interface subcompositorImpl;
    static const struct wl_data_source_interface sourceImpl;
    static const struct wl_data_device_interface deviceImpl;
    static const struct wl_data_device_manager_interface dataImpl;
    static const struct wl_surface_interface surfaceImpl;
    static const struct wl_compositor_interface compositorImpl;
    static const struct xdg_toplevel_interface toplevelImpl;
    static const struct xdg_popup_interface popupImpl;
    static const struct xdg_positioner_interface positionerImpl;
    static const struct xdg_surface_interface xdgImpl;
    static const struct xdg_wm_base_interface wmImpl;
    static const struct lumen_glass_surface_v1_interface glassImpl;
    static const struct lumen_glass_manager_v1_interface managerImpl;

    wl_display* display_{};
    const char* socket_{};
    wl_global* glass_{};
    int wake_{}, ids_{};
    std::thread thread_;
    std::mutex lock_;
    std::vector<Live*> all_;
    std::vector<std::function<void()>> jobs_;
};

// ---- the requests ----

inline const struct wl_output_interface Compositor::outputImpl{gone};
inline const struct wl_region_interface Compositor::regionImpl{gone, ignore, ignore};
inline const struct wl_subsurface_interface Compositor::subsurfaceImpl{gone, ignore, ignore, ignore, ignore, ignore};
inline const struct wl_subcompositor_interface Compositor::subcompositorImpl{gone, [](wl_client* c, wl_resource*, uint32_t id, wl_resource*, wl_resource*) {
    make(c, &wl_subsurface_interface, 1, id, &subsurfaceImpl, nullptr); }};
inline const struct wl_data_source_interface Compositor::sourceImpl{ignore, gone, ignore};
inline const struct wl_data_device_interface Compositor::deviceImpl{ignore, ignore, gone};
inline const struct wl_data_device_manager_interface Compositor::dataImpl{
    [](wl_client* c, wl_resource*, uint32_t id) { make(c, &wl_data_source_interface, 3, id, &sourceImpl, nullptr); },
    [](wl_client* c, wl_resource*, uint32_t id, wl_resource*) { make(c, &wl_data_device_interface, 3, id, &deviceImpl, nullptr); }};
inline const struct wl_surface_interface Compositor::surfaceImpl{
    .destroy = gone,
    .attach = [](wl_client*, wl_resource* r, wl_resource* b, int, int) { get<Live>(r)->buffer = b; get<Live>(r)->attached = true; },
    .damage = ignore,
    .frame = [](wl_client* c, wl_resource* r, uint32_t id) { get<Live>(r)->frames.push_back(make(c, &wl_callback_interface, 1, id, nullptr, nullptr)); },
    .set_opaque_region = ignore, .set_input_region = ignore, .commit = commit,
    .set_buffer_transform = ignore, .set_buffer_scale = ignore, .damage_buffer = ignore, .offset = ignore};
inline const struct wl_compositor_interface Compositor::compositorImpl{
    [](wl_client* c, wl_resource* r, uint32_t id) {
        auto* s = new Live;
        s->self = get<Compositor>(r);
        s->res = make(c, &wl_surface_interface, wl_resource_get_version(r), id, &surfaceImpl, s, [](wl_resource* res) {
            auto* dead = get<Live>(res);
            for (auto* role : {dead->xdg, dead->glass})
                if (role)
                    wl_resource_set_user_data(role, nullptr);
            std::lock_guard l(dead->self->lock_);
            std::erase(dead->self->all_, dead);
            delete dead;
        });
        std::lock_guard l(s->self->lock_);
        s->seen.id = ++s->self->ids_;
        s->self->all_.push_back(s);
    },
    [](wl_client* c, wl_resource*, uint32_t id) { make(c, &wl_region_interface, 1, id, &regionImpl, nullptr); }};
inline const struct xdg_toplevel_interface Compositor::toplevelImpl{gone, ignore, ignore, ignore, ignore, ignore, ignore, ignore, ignore, ignore, ignore, ignore, ignore, ignore};
inline const struct xdg_popup_interface Compositor::popupImpl{gone, ignore,
    [](wl_client*, wl_resource* r, wl_resource* positioner, uint32_t token) { // GTK waits for the answer
        auto* s = get<Live>(r);
        s->pw = get<Positioner>(positioner)->w, s->ph = get<Positioner>(positioner)->h;
        xdg_popup_send_repositioned(r, token);
        configure(s);
    }};
inline const struct xdg_positioner_interface Compositor::positionerImpl{gone,
    [](wl_client*, wl_resource* r, int32_t w, int32_t h) { get<Positioner>(r)->w = w, get<Positioner>(r)->h = h; },
    ignore, ignore, ignore, ignore, ignore, ignore, ignore, ignore};
inline const struct xdg_surface_interface Compositor::xdgImpl{
    .destroy = gone,
    .get_toplevel = [](wl_client* c, wl_resource* r, uint32_t id) {
        auto* s = get<Live>(r);
        s->toplevel = make(c, &xdg_toplevel_interface, wl_resource_get_version(r), id, &toplevelImpl, s, [](wl_resource*) {});
    },
    .get_popup = [](wl_client* c, wl_resource* r, uint32_t id, wl_resource*, wl_resource* positioner) {
        auto* s = get<Live>(r);
        s->popup = make(c, &xdg_popup_interface, wl_resource_get_version(r), id, &popupImpl, s, [](wl_resource*) {});
        s->pw = get<Positioner>(positioner)->w, s->ph = get<Positioner>(positioner)->h;
        std::lock_guard l(s->self->lock_);
        s->seen.popup = true;
    },
    .set_window_geometry = ignore, .ack_configure = ignore};
inline const struct xdg_wm_base_interface Compositor::wmImpl{gone,
    [](wl_client* c, wl_resource* r, uint32_t id) {
        make(c, &xdg_positioner_interface, wl_resource_get_version(r), id, &positionerImpl, new Positioner, [](wl_resource* res) { delete get<Positioner>(res); });
    },
    [](wl_client* c, wl_resource* r, uint32_t id, wl_resource* surface) {
        auto* s = get<Live>(surface);
        s->configured = false;
        s->xdg = make(c, &xdg_surface_interface, wl_resource_get_version(r), id, &xdgImpl, s, [](wl_resource* res) {
            if (auto* dead = get<Live>(res))
                dead->xdg = dead->toplevel = dead->popup = nullptr;
        });
    }, ignore};
inline const struct lumen_glass_surface_v1_interface Compositor::glassImpl{gone,
    [](wl_client*, wl_resource* r, uint32_t card, uint32_t profile, const char*) { if (auto* s = get<Live>(r)) s->profiles[card] = profile; }, replace};
inline const struct lumen_glass_manager_v1_interface Compositor::managerImpl{gone, [](wl_client* c, wl_resource* r, uint32_t id, wl_resource* surface) {
    auto* s = get<Live>(surface);
    s->glass = make(c, &lumen_glass_surface_v1_interface, wl_resource_get_version(r), id, &glassImpl, s, [](wl_resource* res) {
        if (auto* dead = get<Live>(res); dead && dead->glass == res) {
            std::lock_guard l(dead->self->lock_);
            dead->glass = nullptr;
            dead->seen.glass = dead->seen.held = false;
        }
    });
    std::lock_guard l(s->self->lock_);
    s->seen.glass = true;
}};

} // namespace mock
