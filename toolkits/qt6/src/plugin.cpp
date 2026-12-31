#include <QStylePlugin>

#include "style.hpp"

class LumenGlassPlugin : public QStylePlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QStyleFactoryInterface_iid FILE "lumen-glass.json")
public:
    QStyle* create(const QString& key) override {
        return key.compare(QLatin1String("lumen-glass"), Qt::CaseInsensitive) == 0 ? new LumenGlassStyle : nullptr;
    }
};

#include "plugin.moc"
