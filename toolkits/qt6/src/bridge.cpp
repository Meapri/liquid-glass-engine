#include "bridge.hpp"

#include <QGuiApplication>
#include <QLoggingCategory>
#include <QSurfaceFormat>
#include <QWindow>
#include <qguiapplication_platform.h>
#include <qpa/qplatformwindow.h>
#include <qpa/qplatformwindow_p.h>

#include <algorithm>
#include <cstring>
#include <dlfcn.h>
#include <utility>
#include <wayland-client.h>

#include "lumen-glass-v1-client.h"

using WaylandWindow = QNativeInterface::Private::QWaylandWindow;

Q_LOGGING_CATEGORY(lcGlass, "lumen.glass", QtWarningMsg)

namespace {

constexpr int maxStrikes = 3;

uint64_t nextSerial() {
    static uint64_t serial = 0;
    return ++serial;
}

// Qt takes the format of the buffers from the widget before it asks the style
// anything, and offers no public way to change it later. Looked up at run time,
// so that a Qt without it means no glass and not a plugin that fails to load.
// QWaylandWindow's first base is the native interface, at the same address.
using SetFormat = void (*)(void* waylandWindow, const QSurfaceFormat&);
SetFormat setFormat() {
    static const auto function = [] {
        void* lib = dlopen("libQt6WaylandClient.so.6", RTLD_NOW | RTLD_NOLOAD);
        return lib ? reinterpret_cast<SetFormat>(dlsym(lib, "_ZN15QtWaylandClient14QWaylandWindow9setFormatERK14QSurfaceFormat")) : nullptr;
    }();
    return function;
}

} // namespace

// ---- the manager -----------------------------------------------------------

WaylandGlassBridge::WaylandGlassBridge() {
    auto* native = qGuiApp ? qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>() : nullptr;
    wl_display* display = native ? native->display() : nullptr;
    if (!display)
        return;
    if (qstrcmp(qVersion(), QT_VERSION_STR) != 0 || !setFormat()) { // private interfaces, see above
        qCWarning(lcGlass, "built for Qt %s, running on %s: no glass until it is rebuilt", QT_VERSION_STR, qVersion());
        return;
    }
    static constexpr wl_registry_listener listener{
        [](void* data, wl_registry* registry, uint32_t name, const char* interface, uint32_t version) {
            auto* self = static_cast<WaylandGlassBridge*>(data);
            if (!self->m_compositor && !std::strcmp(interface, wl_compositor_interface.name)) {
                self->m_compositor = static_cast<wl_compositor*>(wl_registry_bind(registry, name, &wl_compositor_interface, 1));
            } else if (!self->m_manager && !std::strcmp(interface, lumen_glass_manager_v1_interface.name)) {
                self->m_name = name;
                self->m_manager = static_cast<lumen_glass_manager_v1*>(
                    wl_registry_bind(registry, name, &lumen_glass_manager_v1_interface, std::min(version, 2U)));
                Q_EMIT self->added();
            }
        },
        [](void* data, wl_registry*, uint32_t name) {
            auto* self = static_cast<WaylandGlassBridge*>(data);
            if (self->m_manager && self->m_name == name)
                self->drop();
        }};
    // The first window has to know whether there is glass. On a queue of its
    // own, so that no event of Qt is delivered in here.
    wl_event_queue* queue = wl_display_create_queue(display);
    auto* wrapper = static_cast<wl_display*>(wl_proxy_create_wrapper(display));
    wl_proxy_set_queue(reinterpret_cast<wl_proxy*>(wrapper), queue);
    m_registry = wl_display_get_registry(wrapper);
    wl_proxy_wrapper_destroy(wrapper);
    wl_registry_add_listener(m_registry, &listener, this);
    wl_display_roundtrip_queue(display, queue);
    // From here on Qt dispatches all of it, on this thread.
    for (void* proxy : {static_cast<void*>(m_registry), static_cast<void*>(m_compositor), static_cast<void*>(m_manager)})
        if (proxy)
            wl_proxy_set_queue(static_cast<wl_proxy*>(proxy), nullptr);
    wl_display_dispatch_queue_pending(display, queue);
    wl_event_queue_destroy(queue);
    qCDebug(lcGlass) << "manager" << (m_manager ? "found" : "not advertised");
}

WaylandGlassBridge::~WaylandGlassBridge() {
    drop();
    if (m_compositor)
        wl_compositor_destroy(m_compositor);
    if (m_registry)
        wl_registry_destroy(m_registry);
}

void WaylandGlassBridge::drop() {
    if (!m_manager)
        return;
    auto* manager = m_manager;
    Q_EMIT removed();
    m_manager = nullptr;
    lumen_glass_manager_v1_destroy(manager);
}

void GlassFrame::add(const lumen::wire::CardInput& card) {
    const auto words = lumen::wire::encode(card);
    if (!words || ids.size() >= qsizetype(lumen::wire::maxCards))
        return;
    const auto at = cards.size();
    cards.resize(at + qsizetype(lumen::wire::cardBytes));
    lumen::wire::store(*words, reinterpret_cast<unsigned char*>(cards.data() + at));
    ids.append(card.id);
    glass += QRectF(card.x, card.y, card.w, card.h).toAlignedRect();
}

// ---- one window ------------------------------------------------------------

GlassSurface::GlassSurface(WaylandGlassBridge& bridge, QWidget* top, std::function<GlassFrame()> want, std::function<void()> repaint)
    : m_bridge(bridge), m_top(top), m_want(std::move(want)), m_repaint(std::move(repaint)) {
    connect(&bridge, &WaylandGlassBridge::added, this, &GlassSurface::schedule);
    connect(&bridge, &WaylandGlassBridge::removed, this, [this] {
        const bool wasActive = m_state == State::Active;
        detach();
        if (wasActive)
            m_repaint();
    });
}

GlassSurface::~GlassSurface() {
    // The window may live on without this style.
    if (m_window && m_role)
        restore();
    detach();
    release();
}

// What Qt does by itself is right again.
void GlassSurface::release() {
    if (!std::exchange(m_ours, false) || !m_window) // without it the widget may be half gone
        return;
    QWindow* window = m_top->windowHandle();
    if (!window)
        return;
    QSurfaceFormat format = window->requestedFormat();
    format.setAlphaBufferSize(-1);
    window->setFormat(format);
}

void GlassSurface::attach() {
    QWindow* window = m_top->windowHandle();
    QPlatformWindow* platform = window ? window->handle() : nullptr;
    auto* native = platform ? window->nativeInterface<WaylandWindow>() : nullptr;
    if (!m_bridge.manager() || !native || m_window == native)
        return;
    // Windows with transparency of their own look after it themselves, and
    // those with OpenGL or Vulkan in them are composed in another way.
    const bool foreign = !m_ours && platform->format().hasAlpha();
    if (m_top->testAttribute(Qt::WA_TranslucentBackground) || foreign || window->surfaceType() != QSurface::RasterSurface) {
        release();
        return;
    }
    // This gives the buffers an alpha channel and nothing else: without
    // WA_TranslucentBackground Qt keeps painting an opaque window. It only
    // leaves it to declare() to tell the compositor so.
    m_ours = true;
    for (const bool requested : {true, false}) {
        QSurfaceFormat format = requested ? window->requestedFormat() : platform->format();
        format.setAlphaBufferSize(8);
        requested ? window->setFormat(format) : setFormat()(native, format);
    }
    detach();
    if (m_window)
        m_window->disconnect(this);
    m_window = native;
    m_role = false;
    m_opaque = {};
    // By name: the signals themselves are private symbols of Qt.
    connect(native, SIGNAL(surfaceRoleCreated()), this, SLOT(roleCreated()));
    connect(native, SIGNAL(surfaceRoleDestroyed()), this, SLOT(detach()));
    connect(native, SIGNAL(surfaceDestroyed()), this, SLOT(detach()));
    connect(window, &QWindow::visibleChanged, this, &GlassSurface::visibleChanged, Qt::UniqueConnection);
}

void GlassSurface::visibleChanged(bool visible) {
    if (visible || !m_role)
        return;
    restore(); // Qt unmaps next, and that commit carries it
    m_state = State::Idle;
}

void GlassSurface::roleCreated() {
    m_role = true;
    m_drawn = false;
    m_strikes = 0;
    m_refused.clear();
    evaluate(); // with luck the answer is there before the first frame
}

void GlassSurface::detach() {
    if (m_glass)
        lumen_glass_surface_v1_destroy(m_glass);
    m_glass = nullptr;
    m_state = State::Idle;
    m_holds = false;
    m_refused.clear();
    if (sender() == m_window)
        m_role = false;
}

bool GlassSurface::bind() {
    if (m_glass)
        return true;
    if (!m_role || !m_window || !m_bridge.manager())
        return false;
    wl_surface* surface = static_cast<WaylandWindow*>(m_window.data())->surface();
    if (!surface)
        return false;
    static constexpr lumen_glass_surface_v1_listener listener{
        [](void* data, lumen_glass_surface_v1*, uint32_t hi, uint32_t lo) { static_cast<GlassSurface*>(data)->onPrepared(lumen::wire::join(hi, lo)); },
        [](void* data, lumen_glass_surface_v1*, uint32_t hi, uint32_t lo) { static_cast<GlassSurface*>(data)->onActive(lumen::wire::join(hi, lo)); },
        [](void* data, lumen_glass_surface_v1*, uint32_t hi, uint32_t lo, uint32_t reason) {
            static_cast<GlassSurface*>(data)->onRejected(lumen::wire::join(hi, lo), reason);
        },
        [](void* data, lumen_glass_surface_v1*, uint32_t reason) { static_cast<GlassSurface*>(data)->onRevoked(reason); },
        // The ink of an application comes from its palette, not from what is behind it.
        [](void*, lumen_glass_surface_v1*, uint32_t, uint32_t) {}};
    m_glass = lumen_glass_manager_v1_get_surface(m_bridge.manager(), surface);
    lumen_glass_surface_v1_add_listener(m_glass, &listener, this);
    return true;
}

void GlassSurface::schedule() {
    if (std::exchange(m_scheduled, true))
        return;
    QMetaObject::invokeMethod(this, [this] {
        m_scheduled = false;
        evaluate();
    }, Qt::QueuedConnection);
}

// Never changes what is on screen: that is left to the next frame.
void GlassSurface::evaluate() {
    if (!bind())
        return;
    const GlassFrame want = m_want();
    if (want.isEmpty()) {
        if (m_state != State::Active)
            m_state = State::Idle;
        m_refused.clear();
        if (m_holds)
            m_top->update(0, 0, 1, 1); // frame() does the rest
        return;
    }
    switch (m_state) {
    case State::Preparing:
        break;
    case State::Active:
        if (!want.sameAs(m_sent))
            m_repaint();
        break;
    case State::Refused:
        if (m_refused == want.ids)
            break;
        [[fallthrough]];
    case State::Idle:
        m_state = State::Preparing;
        m_early = !m_drawn;
        send(LUMEN_GLASS_SURFACE_V1_PHASE_PREPARE, want);
        break;
    }
}

// The only place that gives up glass by itself. Whatever was see-through is
// marked here and painted in this very frame, whose commit takes the cards away.
void GlassSurface::frame() {
    if (!m_role)
        return;
    if (m_state == State::Active && m_want().isEmpty()) {
        m_state = State::Idle;
        m_repaint();
    }
    if (m_state != State::Active)
        restore();
}

bool GlassSurface::paint(bool bufferHasAlpha) {
    if (!m_role)
        return false;
    if (!std::exchange(m_drawn, true))
        schedule(); // ask again if it was too early before
    if (m_state != State::Active) {
        restore();
        return false;
    }
    if (!bufferHasAlpha) {
        refuse("buffer without alpha");
        return false;
    }
    const GlassFrame want = m_want();
    if (want.isEmpty()) { // opaque on the old glass until frame() clears it
        schedule();
        return false;
    }
    if (!m_holds || !want.sameAs(m_sent)) {
        send(LUMEN_GLASS_SURFACE_V1_PHASE_ACTIVATE, want);
        m_holds = true;
    }
    declare(want.glass);
    return true;
}

// Requests only. The commit Qt makes of the current frame applies them.
void GlassSurface::send(uint32_t phase, const GlassFrame& frame) {
    m_serial = nextSerial();
    wl_array cards{size_t(frame.cards.size()), size_t(frame.cards.size()), const_cast<char*>(frame.cards.constData())};
    lumen_glass_surface_v1_replace(m_glass, lumen::wire::high(m_serial), lumen::wire::low(m_serial), phase,
                                   frame.surface.width(), frame.surface.height(), &cards);
    qCDebug(lcGlass).nospace() << m_top->metaObject()->className() << " phase " << phase << " cards " << frame.ids.size() << " " << frame.glass
                               << " in " << frame.surface;
    m_sent = frame;
}

// Everything of the window but the glass is opaque: nothing behind it has to be
// drawn, and nobody blends or blurs there.
void GlassSurface::declare(const QRegion& glass) {
    const auto* platform = m_top->windowHandle() ? m_top->windowHandle()->handle() : nullptr;
    wl_surface* surface = m_window && platform ? static_cast<WaylandWindow*>(m_window.data())->surface() : nullptr;
    if (!surface || !m_bridge.compositor())
        return;
    const QMargins margins = platform->frameMargins();
    const QRegion opaque = QRegion(QRect({margins.left(), margins.top()}, platform->geometry().size())) - glass;
    if (opaque == m_opaque)
        return;
    m_opaque = opaque;
    wl_region* region = wl_compositor_create_region(m_bridge.compositor());
    for (const QRect& r : opaque)
        wl_region_add(region, r.x(), r.y(), r.width(), r.height());
    wl_surface_set_opaque_region(surface, region);
    wl_region_destroy(region);
}

void GlassSurface::restore() {
    if (std::exchange(m_holds, false) && m_glass) {
        GlassFrame none;
        none.surface = m_sent.surface;
        send(LUMEN_GLASS_SURFACE_V1_PHASE_CLEAR, none);
    }
    declare({});
}

void GlassSurface::refuse(const char* why) {
    qCDebug(lcGlass) << m_top->metaObject()->className() << "stays opaque:" << why;
    m_refused = m_sent.ids;
    m_state = State::Refused;
    m_repaint();
}

// ---- answers ---------------------------------------------------------------

void GlassSurface::onPrepared(uint64_t serial) {
    if (serial != m_serial || m_state != State::Preparing)
        return;
    m_state = State::Active;
    m_repaint();
}

void GlassSurface::onActive(uint64_t) { m_strikes = 0; }

void GlassSurface::onRejected(uint64_t serial, uint32_t reason) {
    if (serial != m_serial)
        return; // there is a newer request already
    if (m_state == State::Preparing) {
        if (m_early && reason == LUMEN_GLASS_SURFACE_V1_REASON_UNAVAILABLE) {
            m_state = State::Idle; // not mapped yet, which may be all that is wrong
            if (m_drawn)
                schedule();
            return;
        }
        refuse("rejected");
    } else if (m_state == State::Active) {
        // A size that no longer fits: the cards before this one are still
        // there, and the next frame brings new ones.
        const bool passing = reason == LUMEN_GLASS_SURFACE_V1_REASON_INVALID || reason == LUMEN_GLASS_SURFACE_V1_REASON_STALE;
        if (passing && ++m_strikes < maxStrikes) {
            m_sent.cards.clear();
            m_repaint();
        } else {
            refuse("rejected while active");
        }
    }
}

void GlassSurface::onRevoked(uint32_t reason) {
    m_holds = false;
    qCDebug(lcGlass) << "revoked" << reason;
    if (m_state != State::Idle)
        refuse("revoked");
}
