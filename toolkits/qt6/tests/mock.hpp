#pragma once

#include <QImage>
#include <QList>
#include <QRegion>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

struct wl_client;
struct wl_display;
struct wl_global;
struct wl_resource;

// A compositor with nothing but what Qt needs to show windows and popups. It
// keeps what was committed, pixels included, and answers for the glass.
class Mock {
public:
    using Card = std::array<int32_t, 8>; // id, x, y, w, h, r, power, style
    struct Request {
        uint32_t phase;
        QSize size;
        QList<Card> cards;
        uint64_t serial;
    };
    struct Surface {
        bool popup = false, mapped = false;
        QImage image;            // last commit
        bool hadAlphaChannel = false;
        QRegion opaque;
        QList<Card> glass;       // applied
        QList<Request> requests; // all there ever were
        int commits = 0;         // with a new buffer
        int opaqueFirst = 0;     // of these, before the first glass
        int naked = 0;           // of these, with a transparent pixel and no glass behind it
        // pending
        wl_resource* buffer = nullptr;
        bool attached = false;
        QRegion nextOpaque;
        std::optional<Request> next;
        QList<wl_resource*> callbacks;
        wl_resource *resource = nullptr, *xdg = nullptr, *role = nullptr, *lumen = nullptr;
        QSize popupSize;
        bool configured = false;
    };

    Mock(bool withManager, bool serverDecorations);
    ~Mock();

    // The newest mapped window or popup, copied. Empty optional: none.
    std::optional<Surface> window() { return find(false); }
    std::optional<Surface> popup() { return find(true); }
    std::optional<Surface> last(bool popup); // mapped or not
    int requests(); // of any kind, by all clients
    void revoke(uint32_t reason);
    void addManager();
    void removeManager();
    void configure(QSize size, bool fullscreen);

    // 0: accept. Read under the lock, so set them with set().
    uint32_t rejectPrepare = 0, rejectActivate = 0;
    bool onlyMapped = false; // "unavailable" until a surface is mapped
    void set(const std::function<void()>& change) { const std::lock_guard lock(m_lock); change(); }

    // for the protocol callbacks
    std::map<uint32_t, Surface> surfaces; // by age
    uint32_t born = 0;
    int counted = 0;
    void commit(Surface& s);

private:
    std::optional<Surface> find(bool popup);
    wl_display* m_display;
    wl_global *m_manager = nullptr;
    std::mutex m_lock;
    std::thread m_thread;
    int m_stop[2];
    uint32_t m_serial = 1; // Qt ignores one it has seen
};
