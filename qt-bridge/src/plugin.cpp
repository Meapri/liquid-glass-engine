#include <QQmlExtensionPlugin>

#include "items.hpp"

class LumenGlassPlugin : public QQmlExtensionPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QQmlExtensionInterface_iid)
public:
    void registerTypes(const char* uri) override {
        qmlRegisterType<LumenGlassRegion>(uri, 1, 0, "LumenGlassRegion");
        qmlRegisterType<LumenGlassWindow>(uri, 1, 0, "LumenGlassWindow");
    }
};

#include "plugin.moc"
