#pragma once

// The lumen_glass_v1 client, on the toolkit's own connection and its default queue. Main thread only.
#include "layout.hpp"

#include <optional>
#include <vector>

struct lumen_glass_manager_v1;
struct lumen_glass_surface_v1;
struct wl_display;
struct wl_registry;
struct wl_surface;

namespace lumen::gtk4 {

class GlassSurface;

class Manager {
  public:
    explicit Manager(wl_display*);
    ~Manager();
    Manager(const Manager&) = delete;
    Manager& operator=(const Manager&) = delete;
    [[nodiscard]] lumen_glass_manager_v1* handle() const noexcept { return manager_; }

  private:
    friend class GlassSurface;
    static void onGlobal(void*, wl_registry*, uint32_t name, const char* interface, uint32_t version);
    static void onGlobalRemove(void*, wl_registry*, uint32_t name);
    void drop();
    wl_registry* registry_{};
    lumen_glass_manager_v1* manager_{};
    uint32_t name_{};
    std::vector<GlassSurface*> surfaces_;
};

// One mapped wl_surface. `prepare` asks, `activate` goes out with a frame, and only the `active` that answers it
// makes the client transparent. Everything else, from a missing global to a revocation, keeps it opaque.
class GlassSurface {
  public:
    struct Owner {
        virtual ~Owner() = default;
        virtual void activeChanged(bool active) = 0; // repaint with or without the opaque background, now
        virtual void toneChanged() = 0;
        virtual void wantFrame() = 0; // call update() and then commit(), even if nothing was painted
    };
    GlassSurface(Manager&, wl_surface*, Owner&);
    ~GlassSurface();
    GlassSurface(const GlassSurface&) = delete;
    GlassSurface& operator=(const GlassSurface&) = delete;

    void update(const Batch&); // before the toolkit commits a frame of this size
    void commit();             // after it has: requests that must not wait for the next frame
    void clear();              // before the surface goes away
    [[nodiscard]] bool active() const noexcept { return state_ == State::active; }
    [[nodiscard]] std::optional<bool> darkBackdrop() const noexcept { return dark_; }

  private:
    friend class Manager;
    enum class State { idle, preparing, activating, active, refused };
    struct Events;
    void detach();
    void send(uint32_t phase, const Batch&);
    void enter(State);
    void fail(const char* what, uint32_t reason, bool final);

    Manager& manager_;
    wl_surface* const surface_;
    Owner& owner_;
    lumen_glass_surface_v1* glass_{};
    State state_{State::idle};
    Batch last_;
    uint64_t serial_{}, since_{}; // since_: of the current attempt. Older answers are void.
    int attempts_{};
    bool holds_{};  // the compositor has cards from us
    bool uncommitted_{};
    std::optional<bool> dark_;
};

[[gnu::format(printf, 1, 2)]] void trace(const char* format, ...); // with LUMEN_GTK4_GLASS_DEBUG

} // namespace lumen::gtk4
