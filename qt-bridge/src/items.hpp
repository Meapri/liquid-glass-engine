#pragma once

#include <QList>
#include <QMetaObject>
#include <QPointer>
#include <QQuickItem>

#include <optional>

#include "controller.hpp"
#include "wire.hpp"

// Declares one glass card. Dropped into a card item it covers that item. With a
// size of its own (anchors or width/height) it covers itself instead.
class LumenGlassRegion : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(QQuickItem* target READ target WRITE setTarget NOTIFY targetChanged)
    Q_PROPERTY(qreal radius READ radius WRITE setRadius NOTIFY radiusChanged)
    Q_PROPERTY(int material READ material WRITE setMaterial NOTIFY materialChanged)
    Q_PROPERTY(bool hasInk READ hasInk WRITE setHasInk NOTIFY hasInkChanged)
    Q_PROPERTY(bool lightMode READ lightMode WRITE setLightMode NOTIFY lightModeChanged)
    Q_PROPERTY(bool active READ isActive NOTIFY activeChanged)
    Q_PROPERTY(uint cardId READ cardId CONSTANT)
public:
    enum Material {
        ClearLiquid = lumen::wire::ClearLiquid,
        BalancedOptical = lumen::wire::BalancedOptical,
        FocusedSheet = lumen::wire::FocusedSheet
    };
    Q_ENUM(Material)

    explicit LumenGlassRegion(QQuickItem* parent = nullptr);
    ~LumenGlassRegion() override;

    QQuickItem* target() const { return m_target; }
    void setTarget(QQuickItem* target);
    qreal radius() const { return m_radius; }
    void setRadius(qreal radius);
    int material() const { return m_material; }
    void setMaterial(int material);
    bool hasInk() const { return m_hasInk; }
    void setHasInk(bool hasInk);
    bool lightMode() const { return m_lightMode; }
    void setLightMode(bool lightMode);
    bool isActive() const { return m_active; }
    void setActive(bool active);
    uint cardId() const { return m_id; }

    const QQuickItem* source() const;
    // Empty unless the compositor may own this card right now.
    std::optional<lumen::wire::CardWords> card(const QQuickWindow* window, qreal scale) const;

Q_SIGNALS:
    void targetChanged();
    void radiusChanged();
    void materialChanged();
    void hasInkChanged();
    void lightModeChanged();
    void activeChanged();

protected:
    void itemChange(ItemChange change, const ItemChangeData& data) override;

private:
    void attach(QQuickWindow* window);
    void rewatch();
    void touch();

    QPointer<GlassController> m_controller;
    QPointer<QQuickItem> m_target;
    QList<QMetaObject::Connection> m_watchConnections;
    bool m_hasTarget = false;
    qreal m_radius = 16;
    int m_material = BalancedOptical;
    bool m_hasInk = true;
    bool m_lightMode = false;
    bool m_active = false;
    const uint m_id;
};

// Window-level state and controls. Optional: regions work without it.
class LumenGlassWindow : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(bool available READ isAvailable NOTIFY availableChanged)
    Q_PROPERTY(bool active READ isActive NOTIFY activeChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
    Q_PROPERTY(int cardCount READ cardCount NOTIFY cardCountChanged)
    // Shadows Item.enabled on purpose: disabling input must not drop the glass.
    Q_PROPERTY(bool enabled READ isGlassEnabled WRITE setGlassEnabled NOTIFY enabledChanged)
    Q_PROPERTY(QString paletteRevision READ paletteRevision WRITE setPaletteRevision NOTIFY paletteRevisionChanged)
public:
    explicit LumenGlassWindow(QQuickItem* parent = nullptr);
    ~LumenGlassWindow() override;

    bool isAvailable() const { return m_available; }
    bool isActive() const { return m_active; }
    QString status() const { return m_status; }
    QString lastError() const { return m_lastError; }
    int cardCount() const { return m_cardCount; }
    bool isGlassEnabled() const { return m_enabled; }
    void setGlassEnabled(bool enabled);
    QString paletteRevision() const { return m_paletteRevision; }
    void setPaletteRevision(const QString& revision);

    // Registers or updates the card for target. The returned region is owned here.
    Q_INVOKABLE LumenGlassRegion* registerCard(QQuickItem* target, qreal radius, int material, bool hasInk, bool lightMode);
    Q_INVOKABLE void unregisterCard(QQuickItem* target);
    Q_INVOKABLE void syncNow();
    Q_INVOKABLE void clear();

Q_SIGNALS:
    void availableChanged();
    void activeChanged();
    void statusChanged();
    void lastErrorChanged();
    void cardCountChanged();
    void enabledChanged();
    void paletteRevisionChanged();

protected:
    void itemChange(ItemChange change, const ItemChangeData& data) override;

private:
    void attach(QQuickWindow* window);
    void refresh();

    QPointer<GlassController> m_controller;
    QHash<QQuickItem*, LumenGlassRegion*> m_cards;
    bool m_available = false;
    bool m_active = false;
    QString m_status;
    QString m_lastError;
    int m_cardCount = 0;
    bool m_enabled = true;
    QString m_paletteRevision;
};
