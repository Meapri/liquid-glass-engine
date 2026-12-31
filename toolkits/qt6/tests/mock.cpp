#include "mock.hpp"

#include <poll.h>
#include <unistd.h>
#include <wayland-server.h>

#include <QDebug>

#include <cstring>

#include "lumen-glass-v1-server.h"
#include "xdg-decoration-server.h"
#include "xdg-shell-server.h"

namespace {

Mock* mock;

template <class T> T* of(wl_resource* r) { return static_cast<T*>(wl_resource_get_user_data(r)); }
Mock::Surface* surfaceOf(wl_resource* r) {
    const auto it = mock->surfaces.find(uint32_t(uintptr_t(wl_resource_get_user_data(r))));
    return it == mock->surfaces.end() ? nullptr : &it->second;
}
void destroy(wl_client*, wl_resource* r) { wl_resource_destroy(r); }
wl_resource* make(wl_client* c, const wl_interface* i, wl_resource* parent, uint32_t id, const void* impl, void* data, wl_resource_destroy_func_t gone = nullptr) {
    auto* r = wl_resource_create(c, i, wl_resource_get_version(parent), id);
    wl_resource_set_implementation(r, impl, data, gone);
    return r;
}

// ---- wl_region, wl_surface
const struct wl_region_interface regionImpl {
    destroy,
    [](wl_client*, wl_resource* r, int32_t x, int32_t y, int32_t w, int32_t h) { *of<QRegion>(r) += QRect(x, y, w, h); },
    [](wl_client*, wl_resource* r, int32_t x, int32_t y, int32_t w, int32_t h) { *of<QRegion>(r) -= QRect(x, y, w, h); }
};
void ignore1(wl_client*, wl_resource*, int32_t) {}
const struct wl_surface_interface surfaceImpl {
    destroy,
    [](wl_client*, wl_resource* r, wl_resource* buffer, int32_t, int32_t) { auto* s = surfaceOf(r); s->buffer = buffer; s->attached = true; },
    [](wl_client*, wl_resource*, int32_t, int32_t, int32_t, int32_t) {},
    [](wl_client* c, wl_resource* r, uint32_t id) { surfaceOf(r)->callbacks.append(wl_resource_create(c, &wl_callback_interface, 1, id)); },
    [](wl_client*, wl_resource* r, wl_resource* region) { surfaceOf(r)->nextOpaque = region ? *of<QRegion>(region) : QRegion(); },
    [](wl_client*, wl_resource*, wl_resource*) {},
    [](wl_client*, wl_resource* r) { mock->commit(*surfaceOf(r)); },
    ignore1,
    ignore1,
    [](wl_client*, wl_resource*, int32_t, int32_t, int32_t, int32_t) {},
    [](wl_client*, wl_resource*, int32_t, int32_t) {},
#ifdef WL_SURFACE_GET_RELEASE_SINCE_VERSION
    nullptr,
#endif
};
const struct wl_compositor_interface compositorImpl {
    [](wl_client* c, wl_resource* r, uint32_t id) {
        const auto key = ++mock->born;
        auto& s = mock->surfaces[key];
        s.resource = make(c, &wl_surface_interface, r, id, &surfaceImpl, reinterpret_cast<void*>(uintptr_t(key)), [](wl_resource* gone) {
            auto* surface = surfaceOf(gone);
            surface->resource = nullptr;
            surface->mapped = false;
        });
    },
    [](wl_client* c, wl_resource* r, uint32_t id) {
        make(c, &wl_region_interface, r, id, &regionImpl, new QRegion, [](wl_resource* gone) { delete of<QRegion>(gone); });
    },
#ifdef WL_COMPOSITOR_RELEASE_SINCE_VERSION
    destroy,
#endif
};
const struct wl_subsurface_interface subsurfaceImpl {
    destroy, [](wl_client*, wl_resource*, int32_t, int32_t) {}, [](wl_client*, wl_resource*, wl_resource*) {},
    [](wl_client*, wl_resource*, wl_resource*) {}, [](wl_client*, wl_resource*) {}, [](wl_client*, wl_resource*) {}
};
const struct wl_subcompositor_interface subcompositorImpl {
    destroy, [](wl_client* c, wl_resource* r, uint32_t id, wl_resource*, wl_resource*) { make(c, &wl_subsurface_interface, r, id, &subsurfaceImpl, nullptr); }
};

// ---- xdg-shell
void none(wl_client*, wl_resource*) {}
const struct xdg_positioner_interface positionerImpl {
    destroy,
    [](wl_client*, wl_resource* r, int32_t w, int32_t h) { *of<QSize>(r) = {w, h}; },
    [](wl_client*, wl_resource*, int32_t, int32_t, int32_t, int32_t) {},
    [](wl_client*, wl_resource*, uint32_t) {}, [](wl_client*, wl_resource*, uint32_t) {}, [](wl_client*, wl_resource*, uint32_t) {},
    [](wl_client*, wl_resource*, int32_t, int32_t) {}, none, [](wl_client*, wl_resource*, int32_t, int32_t) {}, [](wl_client*, wl_resource*, uint32_t) {}
};
const struct xdg_popup_interface popupImpl {
    destroy, [](wl_client*, wl_resource*, wl_resource*, uint32_t) {}, [](wl_client*, wl_resource*, wl_resource*, uint32_t) {}
};
void text(wl_client*, wl_resource*, const char*) {}
void size(wl_client*, wl_resource*, int32_t, int32_t) {}
const struct xdg_toplevel_interface toplevelImpl {
    destroy, [](wl_client*, wl_resource*, wl_resource*) {}, text, text,
    [](wl_client*, wl_resource*, wl_resource*, uint32_t, int32_t, int32_t) {}, [](wl_client*, wl_resource*, wl_resource*, uint32_t) {},
    [](wl_client*, wl_resource*, wl_resource*, uint32_t, uint32_t) {}, size, size, none, none,
    [](wl_client*, wl_resource*, wl_resource*) {}, none, none
};
void roleGone(wl_resource* r) {
    if (auto* s = surfaceOf(r))
        s->role = nullptr, s->mapped = false, s->configured = false;
}
const struct xdg_surface_interface xdgSurfaceImpl {
    destroy,
    [](wl_client* c, wl_resource* r, uint32_t id) {
        auto* s = surfaceOf(r);
        s->popup = false;
        s->role = make(c, &xdg_toplevel_interface, r, id, &toplevelImpl, wl_resource_get_user_data(r), roleGone);
    },
    [](wl_client* c, wl_resource* r, uint32_t id, wl_resource*, wl_resource* positioner) {
        auto* s = surfaceOf(r);
        s->popup = true;
        s->popupSize = *of<QSize>(positioner);
        s->role = make(c, &xdg_popup_interface, r, id, &popupImpl, wl_resource_get_user_data(r), roleGone);
    },
    [](wl_client*, wl_resource*, int32_t, int32_t, int32_t, int32_t) {}, [](wl_client*, wl_resource*, uint32_t) {}
};
const struct xdg_wm_base_interface wmBaseImpl {
    destroy,
    [](wl_client* c, wl_resource* r, uint32_t id) {
        make(c, &xdg_positioner_interface, r, id, &positionerImpl, new QSize, [](wl_resource* gone) { delete of<QSize>(gone); });
    },
    [](wl_client* c, wl_resource* r, uint32_t id, wl_resource* surface) {
        surfaceOf(surface)->xdg = make(c, &xdg_surface_interface, r, id, &xdgSurfaceImpl, wl_resource_get_user_data(surface));
    },
    [](wl_client*, wl_resource*, uint32_t) {}
};
const struct zxdg_toplevel_decoration_v1_interface decorationImpl { destroy, [](wl_client*, wl_resource*, uint32_t) {}, none };
const struct zxdg_decoration_manager_v1_interface decorationManagerImpl {
    destroy, [](wl_client* c, wl_resource* r, uint32_t id, wl_resource*) {
        zxdg_toplevel_decoration_v1_send_configure(make(c, &zxdg_toplevel_decoration_v1_interface, r, id, &decorationImpl, nullptr),
                                                   ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    }
};

// ---- wl_seat: Qt opens no menu for an application that never had any input
wl_resource* pointer;
const struct wl_pointer_interface pointerImpl { [](wl_client*, wl_resource*, uint32_t, wl_resource*, int32_t, int32_t) {}, destroy };
const struct wl_seat_interface seatImpl {
    [](wl_client* c, wl_resource* r, uint32_t id) { pointer = make(c, &wl_pointer_interface, r, id, &pointerImpl, nullptr, [](wl_resource*) { pointer = nullptr; }); },
    [](wl_client*, wl_resource*, uint32_t) {}, [](wl_client*, wl_resource*, uint32_t) {}, destroy
};
void bindSeat(wl_client* c, void*, uint32_t version, uint32_t id) {
    auto* r = wl_resource_create(c, &wl_seat_interface, int(version), id);
    wl_resource_set_implementation(r, &seatImpl, nullptr, nullptr);
    wl_seat_send_capabilities(r, WL_SEAT_CAPABILITY_POINTER);
}
void click(wl_resource* surface, int x, int y) {
    static uint32_t serial = 100;
    if (!pointer)
        return;
    wl_pointer_send_enter(pointer, ++serial, surface, wl_fixed_from_int(x), wl_fixed_from_int(y));
    for (const auto state : {WL_POINTER_BUTTON_STATE_PRESSED, WL_POINTER_BUTTON_STATE_RELEASED})
        wl_pointer_send_button(pointer, ++serial, 0, 0x110, state);
    wl_pointer_send_leave(pointer, ++serial, surface);
}

// ---- lumen_glass_v1, with the order of checks of the real one
const struct lumen_glass_surface_v1_interface glassImpl {
    destroy, [](wl_client*, wl_resource*, uint32_t, uint32_t, const char*) {},
    [](wl_client*, wl_resource* r, uint32_t hi, uint32_t lo, uint32_t phase, int32_t w, int32_t h, wl_array* cards) {
        auto* s = surfaceOf(r);
        Mock::Request request{phase, {w, h}, {}, uint64_t(hi) << 32 | lo};
        for (size_t at = 0; at + 32 <= cards->size; at += 32)
            std::memcpy(request.cards.emplaceBack().data(), static_cast<char*>(cards->data) + at, 32);
        const bool stale = !s->requests.isEmpty() && s->requests.last().serial >= request.serial;
        s->requests.append(request);
        const bool clear = phase == LUMEN_GLASS_SURFACE_V1_PHASE_CLEAR;
        uint32_t reason = 0;
        if (stale)
            reason = LUMEN_GLASS_SURFACE_V1_REASON_STALE;
        else if (phase > 2 || cards->size % 32 || clear != !cards->size)
            reason = LUMEN_GLASS_SURFACE_V1_REASON_INVALID;
        else if (!clear && mock->onlyMapped && !s->mapped)
            reason = LUMEN_GLASS_SURFACE_V1_REASON_UNAVAILABLE;
        else if (phase == LUMEN_GLASS_SURFACE_V1_PHASE_PREPARE)
            reason = mock->rejectPrepare;
        if (reason)
            lumen_glass_surface_v1_send_rejected(r, hi, lo, reason);
        else if (phase == LUMEN_GLASS_SURFACE_V1_PHASE_PREPARE)
            lumen_glass_surface_v1_send_prepared(r, hi, lo);
        else
            s->next = request;
    }
};
const struct lumen_glass_manager_v1_interface managerImpl {
    destroy, [](wl_client* c, wl_resource* r, uint32_t id, wl_resource* surface) {
        surfaceOf(surface)->lumen = make(c, &lumen_glass_surface_v1_interface, r, id, &glassImpl, wl_resource_get_user_data(surface), [](wl_resource* gone) {
            if (auto* s = surfaceOf(gone); s && s->lumen == gone)
                s->lumen = nullptr, s->glass.clear(), s->next.reset();
        });
    }
};

template <const wl_interface* I> void bind(wl_client* c, void* impl, uint32_t version, uint32_t id) {
    wl_resource_set_implementation(wl_resource_create(c, I, int(version), id), impl, nullptr, nullptr);
}
void bindOutput(wl_client* c, void*, uint32_t version, uint32_t id) {
    static const struct wl_output_interface impl { destroy };
    auto* r = wl_resource_create(c, &wl_output_interface, int(version), id);
    wl_resource_set_implementation(r, &impl, nullptr, nullptr);
    wl_output_send_geometry(r, 0, 0, 300, 200, 0, "mock", "mock", 0);
    wl_output_send_mode(r, WL_OUTPUT_MODE_CURRENT, 1920, 1200, 60000);
    wl_output_send_scale(r, 1);
    wl_output_send_done(r);
}

} // namespace

void Mock::commit(Surface& s) {
    s.opaque = s.nextOpaque;
    if (s.role && !s.configured) {
        s.configured = true;
        if (s.popup) {
            xdg_popup_send_configure(s.role, 0, 0, s.popupSize.width(), s.popupSize.height());
        } else {
            wl_array states;
            wl_array_init(&states);
            xdg_toplevel_send_configure(s.role, 0, 0, &states);
        }
        xdg_surface_send_configure(s.xdg, 1);
    }
    const bool attached = std::exchange(s.attached, false);
    if (attached) {
        const bool first = s.buffer && !std::exchange(s.mapped, s.buffer != nullptr);
        if (auto* shm = s.buffer ? wl_shm_buffer_get(s.buffer) : nullptr) {
            wl_shm_buffer_begin_access(shm);
            s.hadAlphaChannel = wl_shm_buffer_get_format(shm) == WL_SHM_FORMAT_ARGB8888;
            s.image = QImage(static_cast<const uchar*>(wl_shm_buffer_get_data(shm)), wl_shm_buffer_get_width(shm), wl_shm_buffer_get_height(shm),
                             wl_shm_buffer_get_stride(shm), s.hadAlphaChannel ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32)
                          .copy();
            s.image.convertTo(QImage::Format_ARGB32_Premultiplied);
            wl_shm_buffer_end_access(shm);
            wl_buffer_send_release(s.buffer);
            ++s.commits;
        }
        if (first && !s.popup)
            click(s.resource, s.image.width() - 60, s.image.height() - 4); // on the status bar
        s.buffer = nullptr;
    }
    if (const auto next = std::exchange(s.next, std::nullopt); next && s.lumen) {
        const auto hi = uint32_t(next->serial >> 32), lo = uint32_t(next->serial);
        if (next->phase == LUMEN_GLASS_SURFACE_V1_PHASE_CLEAR)
            s.glass.clear();
        else if (rejectActivate || next->size != s.image.size())
            lumen_glass_surface_v1_send_rejected(s.lumen, hi, lo, rejectActivate ? rejectActivate : uint32_t(LUMEN_GLASS_SURFACE_V1_REASON_INVALID));
        else {
            s.glass = next->cards;
            lumen_glass_surface_v1_send_active(s.lumen, hi, lo);
        }
    }
    if (s.mapped && s.glass.isEmpty() && s.requests.size() < 3)
        ++s.opaqueFirst;
    if (s.mapped) { // what this frame shows: is there glass wherever it is see-through?
        QRegion glass;
        for (const auto& c : std::as_const(s.glass))
            glass += QRectF(c[1] / 256.0, c[2] / 256.0, c[3] / 256.0, c[4] / 256.0).toAlignedRect();
        bool naked = false;
        QPoint where;
        for (int y = 0; y < s.image.height() && !naked; ++y)
            for (int x = 0; x < s.image.width() && !naked; ++x)
                if (qAlpha(reinterpret_cast<const QRgb*>(s.image.constScanLine(y))[x]) < 255)
                    naked = !glass.contains(QPoint(x, y)) || s.opaque.contains(QPoint(x, y)), where = {x, y};
        if (naked && s.role)
            qInfo() << "naked at" << where << "of" << s.image.size() << "commit" << s.commits << "with buffer" << attached << "glass" << glass << "opaque"
                    << s.opaque << "last phase" << (s.requests.isEmpty() ? -1 : int(s.requests.last().phase));
        s.naked += naked;
    }
    for (auto* callback : std::exchange(s.callbacks, {})) {
        wl_callback_send_done(callback, 0);
        wl_resource_destroy(callback);
    }
}

Mock::Mock(bool withManager, bool serverDecorations) {
    mock = this;
    m_display = wl_display_create();
    qputenv("WAYLAND_DISPLAY", wl_display_add_socket_auto(m_display));
    wl_display_init_shm(m_display);
    const auto global = [&](const wl_interface* i, int version, const void* impl, wl_global_bind_func_t bind) {
        return wl_global_create(m_display, i, version, const_cast<void*>(impl), bind);
    };
    global(&wl_compositor_interface, 4, &compositorImpl, bind<&wl_compositor_interface>);
    global(&wl_subcompositor_interface, 1, &subcompositorImpl, bind<&wl_subcompositor_interface>);
    global(&wl_output_interface, 3, nullptr, bindOutput);
    global(&wl_seat_interface, 4, nullptr, bindSeat);
    global(&xdg_wm_base_interface, 3, &wmBaseImpl, bind<&xdg_wm_base_interface>);
    if (serverDecorations)
        global(&zxdg_decoration_manager_v1_interface, 1, &decorationManagerImpl, bind<&zxdg_decoration_manager_v1_interface>);
    if (withManager)
        m_manager = global(&lumen_glass_manager_v1_interface, 2, &managerImpl, bind<&lumen_glass_manager_v1_interface>);
    wl_display_add_protocol_logger(m_display, [](void* data, wl_protocol_logger_type type, const wl_protocol_logger_message*) {
        static_cast<Mock*>(data)->counted += type == WL_PROTOCOL_LOGGER_REQUEST;
    }, this);
    if (pipe(m_stop))
        qFatal("no pipe");
    m_thread = std::thread([this] {
        auto* loop = wl_display_get_event_loop(m_display);
        pollfd fds[]{{wl_event_loop_get_fd(loop), POLLIN, 0}, {m_stop[0], POLLIN, 0}};
        while (poll(fds, 2, -1) >= 0 && !fds[1].revents) {
            const std::lock_guard lock(m_lock);
            wl_event_loop_dispatch(loop, 0);
            wl_display_flush_clients(m_display);
        }
    });
}

Mock::~Mock() {
    (void)!write(m_stop[1], "", 1);
    m_thread.join();
    wl_display_destroy_clients(m_display);
    wl_display_destroy(m_display);
}

std::optional<Mock::Surface> Mock::find(bool popup) {
    const std::lock_guard lock(m_lock);
    for (auto it = surfaces.rbegin(); it != surfaces.rend(); ++it)
        if (it->second.mapped && it->second.role && it->second.popup == popup)
            return it->second;
    return std::nullopt;
}

std::optional<Mock::Surface> Mock::last(bool popup) {
    const std::lock_guard lock(m_lock);
    for (auto it = surfaces.rbegin(); it != surfaces.rend(); ++it)
        if (it->second.commits && it->second.popup == popup)
            return it->second;
    return std::nullopt;
}

int Mock::requests() {
    const std::lock_guard lock(m_lock);
    return counted;
}

void Mock::revoke(uint32_t reason) {
    set([&] {
        for (auto& [key, s] : surfaces)
            if (s.lumen && !s.glass.isEmpty()) {
                s.glass.clear();
                lumen_glass_surface_v1_send_revoked(s.lumen, reason);
            }
        wl_display_flush_clients(m_display);
    });
}

void Mock::addManager() {
    set([&] {
        m_manager = wl_global_create(m_display, &lumen_glass_manager_v1_interface, 2, const_cast<void*>(static_cast<const void*>(&managerImpl)), bind<&lumen_glass_manager_v1_interface>);
        wl_display_flush_clients(m_display);
    });
}

void Mock::removeManager() {
    set([&] {
        wl_global_remove(m_manager); // leaked: a bind may be on its way
        for (auto& [key, s] : surfaces)
            if (s.lumen && !s.glass.isEmpty()) {
                s.glass.clear();
                lumen_glass_surface_v1_send_revoked(s.lumen, LUMEN_GLASS_SURFACE_V1_REASON_REVOKED_CONFIG);
            }
        wl_display_flush_clients(m_display);
    });
}

void Mock::configure(QSize size, bool fullscreen) {
    set([&] {
        for (auto& [key, s] : surfaces)
            if (s.mapped && s.role && !s.popup) {
                wl_array states;
                wl_array_init(&states);
                if (fullscreen)
                    *static_cast<uint32_t*>(wl_array_add(&states, sizeof(uint32_t))) = XDG_TOPLEVEL_STATE_FULLSCREEN;
                xdg_toplevel_send_configure(s.role, size.width(), size.height(), &states);
                xdg_surface_send_configure(s.xdg, ++m_serial);
                wl_array_release(&states);
            }
        wl_display_flush_clients(m_display);
    });
}
