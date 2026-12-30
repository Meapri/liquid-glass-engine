#include "items.hpp"

#include <QTransform>
#include <QtQml/qqmlinfo.h>

#include <cmath>
#include <utility>

#include "manager.hpp"

namespace {

template <typename T>
bool assign(T& field, const T& value) {
    if (field == value)
        return false;
    field = value;
    return true;
}

uint nextId() {
    static uint id = 0; // GUI thread only
    return ++id ? id : ++id;
}

} // namespace

LumenGlassRegion::LumenGlassRegion(QQuickItem* parent) : QQuickItem(parent), m_id(nextId()) {
    attach(window()); // itemChange is not virtual yet inside QQuickItem's constructor
    rewatch();
}

LumenGlassRegion::~LumenGlassRegion() {
    if (m_controller)
        m_controller->remove(this);
}

void LumenGlassRegion::touch() {
    if (m_controller)
        m_controller->request();
}

void LumenGlassRegion::setTarget(QQuickItem* target) {
    m_hasTarget = target;
    if (m_target == target)
        return;
    m_target = target;
    rewatch();
    Q_EMIT targetChanged();
    touch();
}

void LumenGlassRegion::setRadius(qreal radius) {
    if (!assign(m_radius, radius))
        return;
    Q_EMIT radiusChanged();
    touch();
}

void LumenGlassRegion::setMaterial(int material) {
    if (!assign(m_material, material))
        return;
    if (!lumen::wire::validMaterial(material))
        qmlWarning(this) << "unknown material " << material << ", the Qt fallback stays";
    Q_EMIT materialChanged();
    touch();
}

void LumenGlassRegion::setHasInk(bool hasInk) {
    if (!assign(m_hasInk, hasInk))
        return;
    Q_EMIT hasInkChanged();
    touch();
}

void LumenGlassRegion::setLightMode(bool lightMode) {
    if (!assign(m_lightMode, lightMode))
        return;
    Q_EMIT lightModeChanged();
    touch();
}

void LumenGlassRegion::setActive(bool active) {
    if (assign(m_active, active))
        Q_EMIT activeChanged();
}

const QQuickItem* LumenGlassRegion::source() const {
    if (m_hasTarget)
        return m_target;
    return width() > 0 && height() > 0 ? this : parentItem();
}

std::optional<lumen::wire::CardWords> LumenGlassRegion::card(const QQuickWindow* window, qreal scale) const {
    const auto* item = source();
    if (!item || item->window() != window || !item->isVisible() || !isVisible())
        return std::nullopt;
    qreal opacity = item == this ? 1 : this->opacity();
    for (const auto* p = item; p; p = p->parentItem())
        opacity *= p->opacity();
    if (!std::isfinite(opacity) || opacity <= 0.01)
        return std::nullopt;

    bool ok = false;
    const QTransform t = item->itemTransform(nullptr, &ok);
    constexpr qreal eps = 1e-6;
    const bool upright = std::abs(t.m12()) < eps && std::abs(t.m21()) < eps;
    const bool quarterTurn = std::abs(t.m11()) < eps && std::abs(t.m22()) < eps;
    if (!ok || !t.isAffine() || !(upright || quarterTurn))
        return std::nullopt; // a rotated card has no axis-aligned box
    const QRectF box = item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
    const qreal shrink = std::min(std::hypot(t.m11(), t.m12()), std::hypot(t.m21(), t.m22()));
    return lumen::wire::encode({.id = m_id,
                                .x = box.x() * scale,
                                .y = box.y() * scale,
                                .w = box.width() * scale,
                                .h = box.height() * scale,
                                .radius = m_radius * shrink * scale,
                                .material = m_material,
                                .style = lumen::wire::styleOf(m_hasInk, m_lightMode),
                                .opacity = opacity});
}

void LumenGlassRegion::rewatch() {
    for (const auto& conn : std::as_const(m_watchConnections))
        disconnect(conn);
    m_watchConnections.clear();

    auto watchItem = [this](const QQuickItem* item) {
        if (!item)
            return;
        m_watchConnections.append(connect(item, &QQuickItem::opacityChanged, this, &LumenGlassRegion::touch));
        m_watchConnections.append(connect(item, &QQuickItem::visibleChanged, this, &LumenGlassRegion::touch));
        m_watchConnections.append(connect(item, &QQuickItem::scaleChanged, this, &LumenGlassRegion::touch));
        m_watchConnections.append(connect(item, &QQuickItem::xChanged, this, &LumenGlassRegion::touch));
        m_watchConnections.append(connect(item, &QQuickItem::yChanged, this, &LumenGlassRegion::touch));
        m_watchConnections.append(connect(item, &QQuickItem::widthChanged, this, &LumenGlassRegion::touch));
        m_watchConnections.append(connect(item, &QQuickItem::heightChanged, this, &LumenGlassRegion::touch));
        m_watchConnections.append(connect(item, &QQuickItem::zChanged, this, &LumenGlassRegion::touch));
        m_watchConnections.append(connect(item, &QQuickItem::rotationChanged, this, &LumenGlassRegion::touch));
        m_watchConnections.append(connect(item, &QQuickItem::parentChanged, this, [this] {
            rewatch();
            touch();
        }));
    };

    watchItem(this);
    const QQuickItem* item = source();
    if (m_hasTarget && m_target)
        m_watchConnections.append(connect(m_target, &QObject::destroyed, this, [this] {
            rewatch();
            touch();
        }));
    for (const QQuickItem* p = item; p; p = p->parentItem()) {
        if (p == this)
            continue;
        watchItem(p);
    }
}

void LumenGlassRegion::attach(QQuickWindow* window) {
    if (m_controller)
        m_controller->remove(this);
    m_controller = window ? GlassController::forWindow(window) : nullptr;
    if (m_controller)
        m_controller->add(this);
}

void LumenGlassRegion::itemChange(ItemChange change, const ItemChangeData& data) {
    if (change == ItemSceneChange) {
        attach(data.window);
        rewatch();
    } else if (change == ItemParentHasChanged) {
        rewatch();
        touch();
    }
    QQuickItem::itemChange(change, data);
}

LumenGlassWindow::LumenGlassWindow(QQuickItem* parent) : QQuickItem(parent) { attach(window()); }

LumenGlassWindow::~LumenGlassWindow() {
    if (m_controller)
        m_controller->remove(this);
}

void LumenGlassWindow::setGlassEnabled(bool enabled) {
    if (!assign(m_enabled, enabled))
        return;
    Q_EMIT enabledChanged();
    if (m_controller)
        m_controller->resume();
}

void LumenGlassWindow::setPaletteRevision(const QString& revision) {
    if (!assign(m_paletteRevision, revision))
        return;
    Q_EMIT paletteRevisionChanged();
    if (m_controller)
        m_controller->request();
}

LumenGlassRegion* LumenGlassWindow::registerCard(QQuickItem* target, qreal radius, int material, bool hasInk, bool lightMode) {
    if (!target) {
        qmlWarning(this) << "registerCard needs a target item";
        return nullptr;
    }
    auto*& region = m_cards[target];
    if (!region) {
        region = new LumenGlassRegion(this);
        region->setTarget(target);
        connect(target, &QObject::destroyed, region, [this, target] { unregisterCard(target); });
    }
    region->setRadius(radius);
    region->setMaterial(material);
    region->setHasInk(hasInk);
    region->setLightMode(lightMode);
    if (m_controller)
        m_controller->resume();
    return region;
}

void LumenGlassWindow::unregisterCard(QQuickItem* target) {
    if (auto* region = m_cards.take(target)) {
        region->setParentItem(nullptr);
        region->deleteLater();
    }
}

void LumenGlassWindow::syncNow() {
    if (m_controller)
        m_controller->syncNow();
}

void LumenGlassWindow::clear() {
    const auto targets = m_cards.keys();
    for (auto* target : targets)
        unregisterCard(target);
    if (m_controller)
        m_controller->suspend();
}

void LumenGlassWindow::attach(QQuickWindow* window) {
    if (m_controller) {
        m_controller->disconnect(this);
        m_controller->remove(this);
    }
    m_controller = window ? GlassController::forWindow(window) : nullptr;
    if (m_controller) {
        m_controller->add(this);
        connect(m_controller, &GlassController::changed, this, &LumenGlassWindow::refresh);
    }
    refresh();
}

void LumenGlassWindow::refresh() {
    const auto* c = m_controller.data();
    const bool available = GlassManager::instance()->handle();
    const bool availableDiffers = assign(m_available, available);
    const bool activeDiffers = assign(m_active, c && c->active());
    const bool statusDiffers = assign(m_status, c ? c->status() : available ? QStringLiteral("idle") : QStringLiteral("unavailable"));
    const bool errorDiffers = assign(m_lastError, c ? c->lastError() : QString());
    const bool countDiffers = assign(m_cardCount, c ? c->cardCount() : 0);
    if (availableDiffers)
        Q_EMIT availableChanged();
    if (activeDiffers)
        Q_EMIT activeChanged();
    if (statusDiffers)
        Q_EMIT statusChanged();
    if (errorDiffers)
        Q_EMIT lastErrorChanged();
    if (countDiffers)
        Q_EMIT cardCountChanged();
}

void LumenGlassWindow::itemChange(ItemChange change, const ItemChangeData& data) {
    if (change == ItemSceneChange)
        attach(data.window);
    QQuickItem::itemChange(change, data);
}
