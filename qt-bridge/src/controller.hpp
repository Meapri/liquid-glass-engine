#pragma once

#include <QByteArray>
#include <QList>
#include <QMutex>
#include <QObject>
#include <QPointer>
#include <QQuickWindow>

#include <atomic>
#include <optional>

struct lumen_glass_surface_v1;
struct wl_callback;
struct wl_surface;
class LumenGlassRegion;
class LumenGlassWindow;

// One per QQuickWindow. Decides on the GUI thread, snapshots geometry while the
// GUI thread is blocked for scene synchronization, and writes the requests from
// afterRendering, right before Qt commits that same frame.
class GlassController : public QObject {
    Q_OBJECT
public:
    enum class State { Idle, Preparing, Active, Fallback };

    static GlassController* forWindow(QQuickWindow* window);
    ~GlassController() override;

    void add(LumenGlassRegion* region);
    void remove(LumenGlassRegion* region);
    void add(LumenGlassWindow* facade);
    void remove(LumenGlassWindow* facade);

    void request();   // coalesced: at most one queued evaluation, any thread
    void syncNow();   // evaluate now and lift a clear() or rejection latch
    void suspend();   // return to the Qt fallback until resume() or syncNow()
    void resume();

    bool available() const;
    bool active() const { return m_state == State::Active; }
    QString status() const;
    QString lastError() const { return m_lastError; }
    int cardCount() const { return m_cardCount; }

Q_SIGNALS:
    void changed();

private Q_SLOTS:
    void detach();

private:
    struct Batch {
        uint32_t phase = 0;
        int width = 0, height = 0;
        QByteArray cards{};         // 32 bytes each, in paint order
        QList<uint32_t> profiles{};  // parallel to cards
        QByteArray palette{};
        bool followUp = false;      // needs another frame after this one
        qsizetype count() const { return profiles.size(); }
        uint32_t id(qsizetype i) const;
        bool sameContent(const Batch& o) const;
        QByteArray key() const;     // identity of the request without geometry
    };

    explicit GlassController(QQuickWindow* window);

    void bind();
    void evaluate();
    void step();
    Batch build(bool activeOnly, QList<LumenGlassRegion*>* members = nullptr) const;
    std::optional<Batch> due(const Batch& want) const; // requires m_lock
    void setState(State state, const QList<LumenGlassRegion*>& members = {});
    void setError(const QString& error);
    void fail(const QString& error);
    void send(const Batch& batch);                     // requires m_lock

    void onBeforeSynchronizing();
    void onAfterRendering();
    void onVisibleChanged(bool visible);
    bool eventFilter(QObject* object, QEvent* event) override;

    static void onPrepared(void*, lumen_glass_surface_v1*, uint32_t hi, uint32_t lo);
    static void onActive(void*, lumen_glass_surface_v1*, uint32_t hi, uint32_t lo);
    static void onRejected(void*, lumen_glass_surface_v1*, uint32_t hi, uint32_t lo, uint32_t reason);
    static void onRevoked(void*, lumen_glass_surface_v1*, uint32_t reason);
    static void onFrameDone(void*, wl_callback*, uint32_t);

    // GUI thread. The render thread reads these only while the GUI is blocked.
    QQuickWindow* const m_window;
    QPointer<QObject> m_platformWindow;
    QList<LumenGlassRegion*> m_regions;
    QList<LumenGlassWindow*> m_facades;
    State m_state = State::Idle;
    bool m_suspended = false;
    std::optional<QByteArray> m_refused; // Batch::key() of the refused request
    QString m_lastError;
    int m_cardCount = 0;
    std::atomic_bool m_requested = false;

    // Shared with the render thread.
    mutable QMutex m_lock;
    wl_surface* m_surface = nullptr;
    lumen_glass_surface_v1* m_glass = nullptr;
    std::optional<Batch> m_pending; // staged at sync, written before the commit
    Batch m_last;                   // last request written
    quint64 m_serial = 0;           // last serial used, never reset
    quint64 m_clearSerial = 0;      // replies up to here belong to the past
    bool m_prepareSent = false;
    bool m_serverHolds = false;     // the compositor has cards from us
    QList<wl_callback*> m_callbacks;
};
