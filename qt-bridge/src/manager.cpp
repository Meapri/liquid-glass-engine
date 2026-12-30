#include "manager.hpp"

#include <QCoreApplication>
#include <QGuiApplication>
#include <qguiapplication_platform.h>

#include <cstring>

#include "lumen-glass-v1-client-protocol.h"

GlassManager* GlassManager::instance() {
    // Never deleted: proxies must not be touched once Qt has closed the display.
    static auto* self = new GlassManager;
    return self;
}

GlassManager::GlassManager() {
    // The surface lookup goes through a private Qt vtable.
    if (qstrcmp(qVersion(), QT_VERSION_STR) != 0) {
        qWarning("LumenGlass was built for Qt %s but runs on %s: rebuild qt-bridge", QT_VERSION_STR, qVersion());
        return;
    }
    auto* native = qGuiApp ? qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>() : nullptr;
    wl_display* display = native ? native->display() : nullptr;
    if (!display)
        return;
    static constexpr wl_registry_listener listener{&onGlobal, &onGlobalRemove};
    m_registry = wl_display_get_registry(display);
    wl_registry_add_listener(m_registry, &listener, this);
    connect(qGuiApp, &QCoreApplication::aboutToQuit, this, [this] {
        drop();
        wl_registry_destroy(m_registry);
        m_registry = nullptr;
    }, Qt::SingleShotConnection);
}

void GlassManager::drop() {
    if (!m_manager)
        return;
    Q_EMIT removed();
    lumen_glass_manager_v1_destroy(m_manager);
    m_manager = nullptr;
}

void GlassManager::onGlobal(void* data, wl_registry* registry, uint32_t name, const char* interface, uint32_t) {
    auto* self = static_cast<GlassManager*>(data);
    if (self->m_manager || std::strcmp(interface, lumen_glass_manager_v1_interface.name) != 0)
        return;
    self->m_name = name;
    self->m_manager = static_cast<lumen_glass_manager_v1*>(
        wl_registry_bind(registry, name, &lumen_glass_manager_v1_interface, 1));
    Q_EMIT self->added();
}

void GlassManager::onGlobalRemove(void* data, wl_registry*, uint32_t name) {
    auto* self = static_cast<GlassManager*>(data);
    if (self->m_manager && self->m_name == name)
        self->drop();
}
