#pragma once

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>

#include "bridge.hpp"

class QDockWidget;
class QPaintEvent;

// Finds the sidebars and menus of this process and keeps their glass where they
// are. All instances of the style share one tracker.
class GlassTracker : public QObject {
    Q_OBJECT
public:
    static constexpr double menuRadius = 12;

    static GlassTracker* acquire();
    static void release();

    void polish(QWidget* widget);
    void unpolish(QWidget* widget);
    // While this menu paints on its glass, and only then.
    bool onGlass(const QWidget* menu) const { return menu && m_painting == menu; }

protected:
    bool eventFilter(QObject* object, QEvent* event) override;

private:
    GlassTracker();
    ~GlassTracker() override;

    GlassFrame frameOf(QWidget* top);
    void repaint(QWidget* top);
    void adopt(QWidget* inside);
    void changed(QWidget* widget);
    void paint(QWidget* widget, const QPaintEvent* event);
    GlassSurface* surfaceOf(QWidget* top, bool create = false);
    uint32_t idOf(QWidget* widget);
    void forget(QObject* widget);

    WaylandGlassBridge m_bridge;
    QHash<QObject*, GlassSurface*> m_surfaces; // by top-level widget
    QHash<QObject*, uint32_t> m_ids;
    QList<QDockWidget*> m_docks;               // in the order they appeared
    QSet<QObject*> m_excluded;                 // windows with video, 3D or QML in them
    const QWidget* m_painting = nullptr;
    uint32_t m_lastId = 0;
    bool m_closing = false;
};
