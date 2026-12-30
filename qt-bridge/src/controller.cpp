#include "controller.hpp"

#include <QHash>
#include <QMutexLocker>
#include <QPlatformSurfaceEvent>
#include <qpa/qplatformwindow.h>
#include <qpa/qplatformwindow_p.h>

#include <algorithm>
#include <cstring>

#include "items.hpp"
#include "lumen-glass-v1-client-protocol.h"
#include "manager.hpp"
#include "wire.hpp"

using WaylandWindow = QNativeInterface::Private::QWaylandWindow;

namespace {

QHash<QQuickWindow*, GlassController*>& controllers() {
    static QHash<QQuickWindow*, GlassController*> map;
    return map;
}

QString reasonText(uint32_t reason) {
    switch (reason) {
    case LUMEN_GLASS_SURFACE_V1_REASON_OK: return QStringLiteral("ok");
    case LUMEN_GLASS_SURFACE_V1_REASON_STALE: return QStringLiteral("stale");
    case LUMEN_GLASS_SURFACE_V1_REASON_INVALID: return QStringLiteral("invalid");
    case LUMEN_GLASS_SURFACE_V1_REASON_UNAVAILABLE: return QStringLiteral("unavailable");
    case LUMEN_GLASS_SURFACE_V1_REASON_OVER_BUDGET: return QStringLiteral("over_budget");
    case LUMEN_GLASS_SURFACE_V1_REASON_REVOKED_CONFIG: return QStringLiteral("revoked_config");
    case LUMEN_GLASS_SURFACE_V1_REASON_REVOKED_SURFACE: return QStringLiteral("revoked_surface");
    }
    return QStringLiteral("reason %1").arg(reason);
}

// True when Qt Quick paints a before b.
bool paintsBefore(const QQuickItem* a, const QQuickItem* b) {
    const auto path = [](const QQuickItem* item) {
        QList<const QQuickItem*> out;
        for (; item; item = item->parentItem())
            out.prepend(item);
        return out;
    };
    const auto pa = path(a), pb = path(b);
    qsizetype i = 0;
    while (i < pa.size() && i < pb.size() && pa[i] == pb[i])
        ++i;
    if (i == pa.size()) // a is an ancestor: only a negative z child goes below it
        return i < pb.size() && pb[i]->z() >= 0;
    if (i == pb.size())
        return pa[i]->z() < 0;
    if (pa[i]->z() != pb[i]->z())
        return pa[i]->z() < pb[i]->z();
    if (i == 0)
        return false;
    const auto siblings = pa[i - 1]->childItems();
    return siblings.indexOf(pa[i]) < siblings.indexOf(pb[i]);
}

} // namespace

uint32_t GlassController::Batch::id(qsizetype i) const {
    const auto* p = reinterpret_cast<const uchar*>(cards.constData()) + i * lumen::wire::cardBytes;
    return p[0] | p[1] << 8 | p[2] << 16 | uint32_t{p[3]} << 24;
}

bool GlassController::Batch::sameContent(const Batch& o) const {
    return phase == o.phase && width == o.width && height == o.height && cards == o.cards
        && profiles == o.profiles && palette == o.palette;
}

QByteArray GlassController::Batch::key() const {
    QByteArray out = palette + '\0';
    for (qsizetype i = 0; i < count(); ++i) {
        const auto* record = cards.constData() + i * lumen::wire::cardBytes;
        // Key on card id, low-byte style (excluding invAlpha in byte 29), and profile.
        out.append(record, 4).append(record[28]).append(char(profiles[i]));
    }
    return out;
}

GlassController* GlassController::forWindow(QQuickWindow* window) {
    auto*& slot = controllers()[window];
    if (!slot)
        slot = new GlassController(window);
    return slot;
}

GlassController::GlassController(QQuickWindow* window) : QObject(window), m_window(window) {
    auto* manager = GlassManager::instance();
    connect(manager, &GlassManager::added, this, [this] {
        Q_EMIT changed();
        request();
    });
    connect(manager, &GlassManager::removed, this, [this] {
        const bool wasActive = active();
        detach();
        // The manager still exists here, so report the loss once it is gone.
        QMetaObject::invokeMethod(this, &GlassController::changed, Qt::QueuedConnection);
        if (wasActive)
            m_window->update();
    });
    connect(window, &QWindow::visibleChanged, this, &GlassController::onVisibleChanged);
    // Qt polishes first, so geometry is final in afterAnimating (GUI thread).
    connect(window, &QQuickWindow::afterAnimating, this, &GlassController::step);
    connect(window, &QQuickWindow::beforeSynchronizing, this, &GlassController::onBeforeSynchronizing, Qt::DirectConnection);
    connect(window, &QQuickWindow::afterRendering, this, &GlassController::onAfterRendering, Qt::DirectConnection);
    window->installEventFilter(this);
}

GlassController::~GlassController() {
    controllers().remove(m_window);
    detach();
}

void GlassController::add(LumenGlassRegion* region) {
    m_regions.append(region);
    request();
}

void GlassController::remove(LumenGlassRegion* region) {
    m_regions.removeOne(region);
    region->setActive(false);
    request();
}

void GlassController::add(LumenGlassWindow* facade) {
    m_facades.append(facade);
    request();
}

void GlassController::remove(LumenGlassWindow* facade) {
    m_facades.removeOne(facade);
    request();
}

bool GlassController::available() const { return GlassManager::instance()->handle(); }

QString GlassController::status() const {
    if (!available())
        return QStringLiteral("unavailable");
    switch (m_state) {
    case State::Idle: return QStringLiteral("idle");
    case State::Preparing: return QStringLiteral("preparing");
    case State::Active: return QStringLiteral("active");
    case State::Fallback: return QStringLiteral("fallback");
    }
    Q_UNREACHABLE_RETURN({});
}

void GlassController::request() {
    if (!m_requested.exchange(true))
        QMetaObject::invokeMethod(this, &GlassController::evaluate, Qt::QueuedConnection);
}

void GlassController::evaluate() {
    m_requested = false;
    step();
    bool needsFrame;
    {
        QMutexLocker lock(&m_lock);
        const auto next = due(build(active()));
        needsFrame = m_glass && next.has_value()
            && (!m_pending || !next->sameContent(*m_pending));
    }
    if (needsFrame)
        m_window->update();
}

void GlassController::syncNow() {
    m_suspended = false;
    m_refused.reset();
    evaluate();
}

void GlassController::suspend() {
    m_suspended = true;
    request();
}

void GlassController::resume() {
    m_suspended = false;
    m_refused.reset();
    request();
}

// ---- Surface lifetime ----

void GlassController::bind() {
    if (m_glass || !available() || !m_window->isExposed() || !m_window->handle())
        return;
    auto* native = m_window->nativeInterface<WaylandWindow>();
    wl_surface* surface = native ? native->surface() : nullptr;
    if (!surface)
        return;
    if (!m_window->handle()->frameMargins().isNull()) {
        setError(QStringLiteral("decorated windows are not supported"));
        return;
    }
    if (m_platformWindow != native) {
        m_platformWindow = native;
        // Qt emits this before it destroys the wl_surface. String based, so the
        // plugin does not link against Qt's versioned private symbols.
        connect(native, SIGNAL(surfaceRoleDestroyed()), this, SLOT(detach()));
        connect(native, SIGNAL(surfaceDestroyed()), this, SLOT(detach()));
    }
    static constexpr lumen_glass_surface_v1_listener listener{&onPrepared, &onActive, &onRejected, &onRevoked};
    auto* glass = lumen_glass_manager_v1_get_surface(GlassManager::instance()->handle(), surface);
    lumen_glass_surface_v1_add_listener(glass, &listener, this);
    QMutexLocker lock(&m_lock);
    m_surface = surface;
    m_glass = glass;
}

void GlassController::detach() {
    {
        QMutexLocker lock(&m_lock);
        m_pending.reset();
        for (auto* callback : std::as_const(m_callbacks))
            wl_callback_destroy(callback);
        m_callbacks.clear();
        if (m_glass)
            lumen_glass_surface_v1_destroy(m_glass);
        m_glass = nullptr;
        m_surface = nullptr;
        m_prepareSent = m_serverHolds = false;
    }
    m_refused.reset();
    setState(State::Idle);
}

void GlassController::onVisibleChanged(bool visible) {
    if (visible)
        return;
    {
        // Qt unmaps next with a null buffer commit, which carries this clear.
        QMutexLocker lock(&m_lock);
        m_pending.reset();
        if (m_glass && m_serverHolds)
            send({.phase = LUMEN_GLASS_SURFACE_V1_PHASE_CLEAR});
    }
    setState(State::Idle);
}

bool GlassController::eventFilter(QObject* object, QEvent* event) {
    if (event->type() == QEvent::PlatformSurface
        && static_cast<QPlatformSurfaceEvent*>(event)->surfaceEventType()
            == QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed)
        detach();
    return QObject::eventFilter(object, event);
}

// ---- Decisions, GUI thread ----

GlassController::Batch GlassController::build(bool activeOnly, QList<LumenGlassRegion*>* members) const {
    Batch out;
    const auto* handle = m_window->handle();
    if (!handle || m_suspended
        || std::ranges::any_of(m_facades, [](const auto* f) { return !f->isGlassEnabled(); }))
        return out;

    struct Entry {
        const QQuickItem* item;
        LumenGlassRegion* region;
        lumen::wire::CardWords words;
    };
    // Qt logical px to wl_surface logical px. Differs from 1 only with QT_SCALE_FACTOR.
    const qreal scale = m_window->devicePixelRatio() / handle->devicePixelRatio();
    QList<Entry> entries;
    for (auto* region : m_regions) {
        if (activeOnly && !region->isActive())
            continue;
        if (const auto card = region->card(m_window, scale))
            entries.append({region->source(), region, *card});
    }
    if (entries.size() > 1)
        std::ranges::stable_sort(entries, [](const Entry& a, const Entry& b) { return paintsBefore(a.item, b.item); });

    out.width = handle->geometry().width();
    out.height = handle->geometry().height();
    out.palette = m_facades.isEmpty() ? QByteArray() : m_facades.first()->paletteRevision().toUtf8();
    out.cards.resize(entries.size() * qsizetype(lumen::wire::cardBytes));
    auto* bytes = reinterpret_cast<uchar*>(out.cards.data());
    for (const auto& entry : std::as_const(entries)) {
        lumen::wire::store(entry.words, bytes);
        bytes += lumen::wire::cardBytes;
        out.profiles.append(uint32_t(entry.region->material()));
        if (members)
            members->append(entry.region);
    }
    return out;
}

// The request this frame has to carry, if any.
std::optional<GlassController::Batch> GlassController::due(const Batch& want) const {
    Batch next = want;
    switch (m_state) {
    case State::Active:
        if (want.count()) {
            next.phase = LUMEN_GLASS_SURFACE_V1_PHASE_ACTIVATE;
            if (m_serverHolds && next.sameContent(m_last))
                return std::nullopt;
            return next;
        }
        break;
    case State::Preparing:
        if (m_prepareSent)
            return std::nullopt;
        if (!m_serverHolds) {
            next.phase = LUMEN_GLASS_SURFACE_V1_PHASE_PREPARE;
            return want.count() ? std::optional(next) : std::nullopt;
        }
        break;
    case State::Idle:
    case State::Fallback:
        break;
    }
    if (!m_serverHolds)
        return std::nullopt;
    return Batch{.phase = LUMEN_GLASS_SURFACE_V1_PHASE_CLEAR, .followUp = m_state != State::Idle && m_state != State::Fallback};
}

void GlassController::step() {
    bind();
    if (!m_glass) {
        setState(State::Idle);
        return;
    }
    QList<LumenGlassRegion*> members;
    const Batch want = build(false, &members);
    if (m_cardCount != want.count()) {
        m_cardCount = int(want.count());
        Q_EMIT changed();
    }

    if (!want.count()) {
        m_refused.reset();
        setState(State::Idle);
        return;
    }
    if (want.count() > qsizetype(lumen::wire::maxCards)) {
        m_refused = want.key();
        setError(QStringLiteral("more than 64 cards on one surface"));
        setState(State::Fallback);
        return;
    }
    // A refused list is never retried by itself. Moving or resizing the same
    // cards does not count as a new list.
    if (m_state == State::Idle || (m_state == State::Fallback && m_refused != want.key())) {
        {
            QMutexLocker lock(&m_lock);
            m_prepareSent = false;
        }
        setState(State::Preparing);
        return;
    }
    if (m_state == State::Active)
        setState(State::Active, members);
}

void GlassController::setState(State state, const QList<LumenGlassRegion*>& members) {
    const bool stateChanged = m_state != state;
    m_state = state;
    const auto regions = m_regions; // handlers may add or remove regions
    for (auto* region : regions)
        if (m_regions.contains(region))
            region->setActive(state == State::Active && members.contains(region));
    if (stateChanged)
        Q_EMIT changed();
}

void GlassController::setError(const QString& error) {
    if (m_lastError == error)
        return;
    m_lastError = error;
    Q_EMIT changed();
}

void GlassController::fail(const QString& error) {
    const bool wasActive = active();
    {
        QMutexLocker lock(&m_lock);
        m_pending.reset();
        m_refused = m_last.key();
    }
    setError(error);
    setState(State::Fallback);
    if (wasActive)
        m_window->update(); // one frame that paints the Qt plate again
}

// ---- Frame, render thread ----

void GlassController::onBeforeSynchronizing() {
    QMutexLocker lock(&m_lock);
    m_pending.reset();
    if (!m_glass)
        return;
    const Batch want = build(m_state == State::Active);
    m_pending = due(want);
    if (m_state == State::Active && !want.count())
        request(); // became ineligible after step(), settle the state next
}

void GlassController::onAfterRendering() {
    QMutexLocker lock(&m_lock);
    if (m_pending && m_glass)
        send(*m_pending);
    m_pending.reset();
}

// Writes requests only. Qt's own commit of the current frame applies them.
void GlassController::send(const Batch& batch) {
    // One-shot marker the compositor uses to find this commit again.
    static constexpr wl_callback_listener listener{&onFrameDone};
    auto* callback = wl_surface_frame(m_surface);
    wl_callback_add_listener(callback, &listener, this);
    m_callbacks.append(callback);

    for (qsizetype i = 0; i < batch.count(); ++i)
        lumen_glass_surface_v1_set_profile(m_glass, batch.id(i), batch.profiles[i], batch.palette.constData());

    ++m_serial;
    wl_array cards{};
    cards.size = cards.alloc = size_t(batch.cards.size());
    cards.data = const_cast<char*>(batch.cards.constData());
    lumen_glass_surface_v1_replace(m_glass, lumen::wire::high(m_serial), lumen::wire::low(m_serial),
                                   batch.phase, batch.width, batch.height, &cards);
    m_last = batch;
    const bool clear = batch.phase == LUMEN_GLASS_SURFACE_V1_PHASE_CLEAR;
    m_serverHolds = !clear;
    if (clear)
        m_clearSerial = m_serial;
    if (batch.phase == LUMEN_GLASS_SURFACE_V1_PHASE_PREPARE)
        m_prepareSent = true;
    if (batch.followUp)
        request();
}

// ---- Compositor events, GUI thread ----

void GlassController::onPrepared(void* data, lumen_glass_surface_v1*, uint32_t hi, uint32_t lo) {
    auto* self = static_cast<GlassController*>(data);
    {
        QMutexLocker lock(&self->m_lock);
        if (self->m_state != State::Preparing || !self->m_prepareSent
            || self->m_last.phase != LUMEN_GLASS_SURFACE_V1_PHASE_PREPARE
            || lumen::wire::join(hi, lo) != self->m_serial)
            return;
    }
    QList<LumenGlassRegion*> members;
    if (!self->build(false, &members).count()) {
        self->request();
        return;
    }
    self->setError({});
    self->setState(State::Active, members);
    self->m_window->update(); // the next frame omits the plate and activates
}

void GlassController::onActive(void*, lumen_glass_surface_v1*, uint32_t, uint32_t) {
    // Confirmation only. Ownership already moved with the activating commit.
}

void GlassController::onRejected(void* data, lumen_glass_surface_v1*, uint32_t hi, uint32_t lo, uint32_t reason) {
    auto* self = static_cast<GlassController*>(data);
    {
        QMutexLocker lock(&self->m_lock);
        if (lumen::wire::join(hi, lo) <= self->m_clearSerial)
            return;
        if (self->m_state == State::Preparing && !self->m_prepareSent)
            return; // about a handshake that was already abandoned
        // A refused update leaves the last good list on screen: clear it.
        // A refused prepare left nothing behind.
        if (self->m_state == State::Preparing)
            self->m_serverHolds = false;
    }
    if (self->m_state == State::Preparing || self->m_state == State::Active)
        self->fail(QStringLiteral("rejected: ") + reasonText(reason));
}

void GlassController::onRevoked(void* data, lumen_glass_surface_v1*, uint32_t reason) {
    auto* self = static_cast<GlassController*>(data);
    {
        QMutexLocker lock(&self->m_lock);
        self->m_serverHolds = false;
    }
    if (self->m_state == State::Preparing || self->m_state == State::Active)
        self->fail(QStringLiteral("revoked: ") + reasonText(reason));
}

void GlassController::onFrameDone(void* data, wl_callback* callback, uint32_t) {
    auto* self = static_cast<GlassController*>(data);
    QMutexLocker lock(&self->m_lock);
    self->m_callbacks.removeOne(callback);
    wl_callback_destroy(callback);
}
