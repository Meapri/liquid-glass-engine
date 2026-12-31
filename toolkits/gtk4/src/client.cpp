#include "client.hpp"

#include "lumen-glass-v1-client-protocol.h"

#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace lumen::gtk4 {

void trace(const char* format, ...) {
    static const bool on = std::getenv("LUMEN_GTK4_GLASS_DEBUG") != nullptr;
    if (!on)
        return;
    std::va_list args;
    va_start(args, format);
    std::fputs("lumen-gtk4-glass: ", stderr);
    std::vfprintf(stderr, format, args);
    std::fputc('\n', stderr);
    va_end(args);
}

// ---- the global ----------------------------------------------------------

Manager::Manager(wl_display* display) {
    static constexpr wl_registry_listener listener{&onGlobal, &onGlobalRemove};
    registry_ = wl_display_get_registry(display);
    wl_registry_add_listener(registry_, &listener, this);
}

Manager::~Manager() {
    drop();
    wl_registry_destroy(registry_);
}

void Manager::drop() {
    if (!manager_)
        return;
    lumen_glass_manager_v1_destroy(manager_);
    manager_ = nullptr;
    for (auto* surface : surfaces_)
        surface->detach();
}

void Manager::onGlobal(void* data, wl_registry* registry, uint32_t name, const char* interface, uint32_t version) {
    auto& self = *static_cast<Manager*>(data);
    if (self.manager_ || std::strcmp(interface, lumen_glass_manager_v1_interface.name) != 0)
        return;
    self.name_ = name;
    self.manager_ = static_cast<lumen_glass_manager_v1*>(
        wl_registry_bind(registry, name, &lumen_glass_manager_v1_interface, std::min(version, 2U)));
    trace("manager bound, version %u", std::min(version, 2U));
    for (auto* surface : self.surfaces_)
        surface->owner_.wantFrame();
}

void Manager::onGlobalRemove(void* data, wl_registry*, uint32_t name) {
    auto& self = *static_cast<Manager*>(data);
    if (self.manager_ && self.name_ == name)
        self.drop();
}

// ---- a surface -----------------------------------------------------------

struct GlassSurface::Events {
    static GlassSurface& of(void* data) { return *static_cast<GlassSurface*>(data); }

    static void prepared(void* data, lumen_glass_surface_v1*, uint32_t hi, uint32_t lo) {
        auto& self = of(data);
        if (self.state_ != State::preparing || wire::join(hi, lo) != self.serial_)
            return;
        self.enter(State::activating);
        self.owner_.wantFrame();
    }
    static void active(void* data, lumen_glass_surface_v1*, uint32_t hi, uint32_t lo) {
        auto& self = of(data);
        if (self.state_ != State::activating || !self.holds_ || wire::join(hi, lo) < self.since_)
            return;
        self.attempts_ = 0;
        self.enter(State::active);
    }
    static void rejected(void* data, lumen_glass_surface_v1*, uint32_t hi, uint32_t lo, uint32_t reason) {
        auto& self = of(data);
        if (wire::join(hi, lo) >= self.since_)
            self.fail("rejected", reason, false);
    }
    static void revoked(void* data, lumen_glass_surface_v1*, uint32_t reason) {
        auto& self = of(data);
        self.holds_ = false;
        lumen_glass_surface_v1_destroy(std::exchange(self.glass_, nullptr)); // inert from now on
        self.fail("revoked", reason, true);
    }
    static void tone(void* data, lumen_glass_surface_v1*, uint32_t tone, uint32_t) {
        auto& self = of(data);
        const bool dark = tone == LUMEN_GLASS_SURFACE_V1_TONE_DARK;
        if (self.dark_ == dark)
            return;
        self.dark_ = dark;
        self.owner_.toneChanged();
    }
    static constexpr lumen_glass_surface_v1_listener listener{&prepared, &active, &rejected, &revoked, &tone};
};

GlassSurface::GlassSurface(Manager& manager, wl_surface* surface, Owner& owner) : manager_(manager), surface_(surface), owner_(owner) {
    manager_.surfaces_.push_back(this);
}

GlassSurface::~GlassSurface() {
    std::erase(manager_.surfaces_, this);
    if (glass_)
        lumen_glass_surface_v1_destroy(glass_);
}

void GlassSurface::detach() {
    if (glass_)
        lumen_glass_surface_v1_destroy(glass_);
    glass_ = nullptr;
    holds_ = uncommitted_ = false;
    attempts_ = 0;
    dark_.reset();
    enter(State::idle);
}

void GlassSurface::enter(State next) {
    const bool was = active();
    state_ = next;
    if (was != active()) {
        trace("surface %p %s", static_cast<void*>(surface_), active() ? "active" : "opaque");
        owner_.activeChanged(active());
    }
}

// Three attempts in a row: a window may ask before the compositor has mapped it, or in the middle of a resize.
void GlassSurface::fail(const char* what, uint32_t reason, bool final) {
    if (state_ == State::idle || state_ == State::refused)
        return;
    trace("surface %p %s, reason %u, attempt %d", static_cast<void*>(surface_), what, reason, attempts_ + 1);
    final = ++attempts_ >= 3 || final;
    if (state_ == State::preparing)
        holds_ = false; // a refused prepare left nothing behind
    enter(final ? State::refused : State::idle);
    owner_.wantFrame(); // to clear what is left, and to try again
}

void GlassSurface::send(uint32_t phase, const Batch& batch) {
    const auto bytes = batch.bytes();
    for (const auto& card : batch.cards)
        lumen_glass_surface_v1_set_profile(glass_, card[0], LUMEN_GLASS_SURFACE_V1_PROFILE_BALANCED_OPTICAL, "");
    wl_array cards{bytes.size(), bytes.size(), const_cast<unsigned char*>(bytes.data())};
    ++serial_;
    trace("surface %p %s %dx%d", static_cast<void*>(surface_), phase == 0 ? "prepare" : phase == 1 ? "activate" : "clear", batch.width, batch.height);
    for (const auto& c : batch.cards) {
        const auto px = [&](int i) { return static_cast<int32_t>(c[i]) / 256.0; };
        trace("  card %u: %g,%g %gx%g radius %g style %u", c[0], px(1), px(2), px(3), px(4), px(5), c[7]);
    }
    lumen_glass_surface_v1_replace(glass_, wire::high(serial_), wire::low(serial_), phase, batch.width, batch.height, &cards);
    last_ = batch;
}

void GlassSurface::update(const Batch& batch) {
    const bool wanted = !batch.cards.empty() && batch.cards.size() <= wire::maxCards && batch.width > 0 && batch.height > 0;
    if (state_ == State::refused && !(wanted && !batch.sameIslands(last_)))
        return clear(); // the same request would be refused again
    if (!wanted) {
        clear();
        enter(State::idle);
        return;
    }
    if (state_ == State::idle || state_ == State::refused) {
        clear();
        if (!manager_.handle())
            return;
        if (!glass_) {
            glass_ = lumen_glass_manager_v1_get_surface(manager_.handle(), surface_);
            lumen_glass_surface_v1_add_listener(glass_, &Events::listener, this);
        }
        enter(State::preparing);
        send(LUMEN_GLASS_SURFACE_V1_PHASE_PREPARE, batch);
        since_ = serial_;
        return;
    }
    if (state_ == State::preparing || (holds_ && batch == last_))
        return;
    send(LUMEN_GLASS_SURFACE_V1_PHASE_ACTIVATE, batch);
    if (!holds_)
        uncommitted_ = true; // nothing has changed on screen yet, so the toolkit may skip its commit
    holds_ = true;
}

void GlassSurface::clear() {
    if (!holds_)
        return;
    const auto shown = std::move(last_);
    send(LUMEN_GLASS_SURFACE_V1_PHASE_CLEAR, {});
    last_ = shown; // what a refusal was about
    since_ = serial_ + 1;
    holds_ = false;
    uncommitted_ = true;
}

void GlassSurface::commit() {
    if (std::exchange(uncommitted_, false))
        wl_surface_commit(surface_);
}

} // namespace lumen::gtk4
