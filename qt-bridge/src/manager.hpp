#pragma once

#include <QObject>

struct lumen_glass_manager_v1;
struct wl_registry;

// Process-wide binding of lumen_glass_manager_v1 on Qt's own wl_display.
// Everything lives on the default queue, so Qt dispatches it on the GUI thread.
class GlassManager : public QObject {
    Q_OBJECT
public:
    static GlassManager* instance();

    lumen_glass_manager_v1* handle() const { return m_manager; }

Q_SIGNALS:
    void added();
    void removed(); // emitted while the manager proxy is still valid

private:
    GlassManager();
    void drop();
    static void onGlobal(void*, wl_registry*, uint32_t name, const char* interface, uint32_t version);
    static void onGlobalRemove(void*, wl_registry*, uint32_t name);

    wl_registry* m_registry = nullptr;
    lumen_glass_manager_v1* m_manager = nullptr;
    uint32_t m_name = 0;
};
