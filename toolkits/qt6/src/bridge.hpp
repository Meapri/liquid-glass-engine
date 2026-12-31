#pragma once

#include <QByteArray>
#include <QObject>
#include <QPointer>
#include <QRegion>
#include <QSize>
#include <QWidget>

#include <cstdint>
#include <functional>

#include "wire.hpp"

struct lumen_glass_manager_v1;
struct lumen_glass_surface_v1;
struct wl_compositor;
struct wl_registry;

// lumen_glass_manager_v1 on Qt's own wl_display, once per process. Without
// Wayland, without the global or with another Qt than the one this was built
// for there is no manager, and nothing else here does anything.
class WaylandGlassBridge : public QObject {
    Q_OBJECT
public:
    WaylandGlassBridge();
    ~WaylandGlassBridge() override;

    lumen_glass_manager_v1* manager() const { return m_manager; }
    wl_compositor* compositor() const { return m_compositor; }

Q_SIGNALS:
    void added();
    void removed(); // the manager proxy is still valid

private:
    void drop();

    wl_registry* m_registry = nullptr;
    wl_compositor* m_compositor = nullptr;
    lumen_glass_manager_v1* m_manager = nullptr;
    uint32_t m_name = 0;
};

// All glass of one window, in wl_surface coordinates.
struct GlassFrame {
    QByteArray cards;   // 32 bytes each
    QList<uint32_t> ids;
    QRegion glass;      // what is not opaque
    QSize surface;

    bool isEmpty() const { return ids.isEmpty(); }
    bool sameAs(const GlassFrame& o) const { return cards == o.cards && surface == o.surface; }
    void add(const lumen::wire::CardInput& card);
};

// The glass of one top-level widget. Its pixels may only be transparent in a
// frame for which paint() returned true: then the compositor has agreed, and
// the cards are part of the same wl_surface.commit.
class GlassSurface : public QObject {
    Q_OBJECT
public:
    enum class State { Idle, Preparing, Active, Refused };

    // `want` tells what should be glass now, `repaint` draws all of that again.
    GlassSurface(WaylandGlassBridge& bridge, QWidget* top, std::function<GlassFrame()> want, std::function<void()> repaint);
    ~GlassSurface() override;

    void attach();                     // before the window is mapped, on every show
    void schedule();                   // something about the glass may have changed
    void frame();                      // before Qt paints a frame and commits it
    bool paint(bool bufferHasAlpha);   // while Qt paints, before it commits
    bool covers(uint32_t id) const { return m_state == State::Active && m_sent.ids.contains(id); }
    State state() const { return m_state; }

private Q_SLOTS:
    void visibleChanged(bool visible);
    void roleCreated();
    void detach();

private:
    bool bind();
    void release();
    void evaluate();
    void send(uint32_t phase, const GlassFrame& frame);
    void declare(const QRegion& glass);
    void restore(); // everything is opaque again, with the next commit
    void refuse(const char* why);
    void onPrepared(uint64_t serial);
    void onActive(uint64_t serial);
    void onRejected(uint64_t serial, uint32_t reason);
    void onRevoked(uint32_t reason);

    WaylandGlassBridge& m_bridge;
    QWidget* const m_top;
    const std::function<GlassFrame()> m_want;
    const std::function<void()> m_repaint;

    QPointer<QObject> m_window; // Qt's Wayland window, once its buffers have alpha
    lumen_glass_surface_v1* m_glass = nullptr;
    State m_state = State::Idle;
    GlassFrame m_sent;          // of the last prepare or activate
    QRegion m_opaque;           // as the compositor knows it
    QList<uint32_t> m_refused;  // not asked for again
    uint64_t m_serial = 0;
    int m_strikes = 0;
    bool m_ours = false;        // the alpha channel is there for the glass
    bool m_role = false;        // has a shell role
    bool m_drawn = false;       // since it has that role
    bool m_early = false;       // the last prepare went out before the first frame
    bool m_holds = false;       // cards were sent and not cleared
    bool m_scheduled = false;
};
