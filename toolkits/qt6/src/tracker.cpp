#include "tracker.hpp"

#include <QAbstractItemView>
#include <QBackingStore>
#include <QChildEvent>
#include <QCoreApplication>
#include <QDockWidget>
#include <QMainWindow>
#include <QMenu>
#include <QPaintEngine>
#include <QPaintEvent>
#include <QPainter>
#include <QScrollArea>
#include <QWindow>
#include <qpa/qplatformwindow.h>

#include <algorithm>
#include <utility>

namespace {

GlassTracker* s_tracker = nullptr;
int s_users = 0;

// A sidebar that is smaller is being animated away.
constexpr int smallest = 24;

QDockWidget* dockAround(QWidget* widget) {
    for (QWidget* w = widget; w && !w->isWindow(); w = w->parentWidget())
        if (auto* dock = qobject_cast<QDockWidget*>(w))
            return dock;
    return nullptr;
}

// Of what is in a sidebar, only plain background gives way. Fields, buttons,
// text editors and scroll bars stay what they are.
bool isBackground(const QWidget* w) {
    if (qobject_cast<const QDockWidget*>(w))
        return true;
    if (!w->autoFillBackground())
        return false;
    if (const auto* area = qobject_cast<const QAbstractScrollArea*>(w->parentWidget()); area && area->viewport() == w)
        return qobject_cast<const QAbstractItemView*>(area) || qobject_cast<const QScrollArea*>(area);
    return w->backgroundRole() == QPalette::Window;
}

bool drawsWithGpu(const QWidget* w) {
    return w->inherits("QOpenGLWidget") || w->inherits("QQuickWidget") || w->inherits("QRhiWidget") || w->inherits("QVideoWidget");
}

lumen::wire::Style inkOf(const QWidget* w) {
    return w->palette().color(QPalette::WindowText).lightnessF() > 0.5 ? lumen::wire::Style::LightInk : lumen::wire::Style::DarkInk;
}

} // namespace

GlassTracker* GlassTracker::acquire() {
    if (!s_users++)
        s_tracker = new GlassTracker;
    return s_tracker;
}

void GlassTracker::release() {
    if (!--s_users)
        delete std::exchange(s_tracker, nullptr);
}

GlassTracker::GlassTracker() = default;

GlassTracker::~GlassTracker() {
    // The windows stay, so each needs a frame without glass first.
    m_closing = true;
    if (!QCoreApplication::closingDown())
        for (auto it = m_surfaces.cbegin(); it != m_surfaces.cend(); ++it)
            if (auto* top = static_cast<QWidget*>(it.key()); top->isVisible() && it.value()->state() == GlassSurface::State::Active)
                top->repaint();
    qDeleteAll(std::exchange(m_surfaces, {}));
}

// ---- what there is ---------------------------------------------------------

void GlassTracker::polish(QWidget* widget) {
    if (drawsWithGpu(widget)) {
        QWidget* top = widget->window();
        m_excluded.insert(top);
        connect(top, &QObject::destroyed, this, &GlassTracker::forget, Qt::UniqueConnection);
        changed(widget);
    }
    if (auto* dock = qobject_cast<QDockWidget*>(widget)) {
        if (!m_docks.contains(dock)) {
            m_docks.append(dock);
            const auto update = [this, dock] { changed(dock); };
            connect(dock, &QObject::destroyed, this, &GlassTracker::forget, Qt::UniqueConnection);
            connect(dock, &QDockWidget::visibilityChanged, this, update);
            connect(dock, &QDockWidget::topLevelChanged, this, update);
            connect(dock, &QDockWidget::dockLocationChanged, this, update);
        }
        adopt(dock);
    } else if (qobject_cast<QMenu*>(widget) || qobject_cast<QMainWindow*>(widget)) {
        widget->installEventFilter(this);
    } else if (dockAround(widget)) {
        widget->installEventFilter(this);
    }
}

void GlassTracker::unpolish(QWidget* widget) {
    widget->removeEventFilter(this);
    if (auto* dock = qobject_cast<QDockWidget*>(widget)) {
        dock->disconnect(this);
        m_docks.removeOne(dock);
        changed(dock);
    }
}

void GlassTracker::forget(QObject* widget) {
    delete m_surfaces.take(widget);
    m_ids.remove(widget);
    m_excluded.remove(widget);
    m_docks.removeOne(static_cast<QDockWidget*>(widget));
}

void GlassTracker::adopt(QWidget* inside) {
    inside->installEventFilter(this);
    const auto children = inside->findChildren<QWidget*>();
    for (auto* child : children)
        if (!child->isWindow())
            child->installEventFilter(this);
}

uint32_t GlassTracker::idOf(QWidget* widget) {
    auto& id = m_ids[widget];
    if (!id) {
        id = ++m_lastId;
        connect(widget, &QObject::destroyed, this, &GlassTracker::forget, Qt::UniqueConnection);
    }
    return id;
}

GlassSurface* GlassTracker::surfaceOf(QWidget* top, bool create) {
    auto* surface = m_surfaces.value(top);
    if (!surface && create) {
        surface = new GlassSurface(m_bridge, top, [this, top] { return frameOf(top); }, [this, top] { repaint(top); });
        m_surfaces.insert(top, surface);
        connect(top, &QObject::destroyed, this, &GlassTracker::forget, Qt::UniqueConnection);
    }
    return surface;
}

// The glass this window should have now.
GlassFrame GlassTracker::frameOf(QWidget* top) {
    GlassFrame frame;
    const QWindow* window = top->windowHandle();
    const QPlatformWindow* platform = window ? window->handle() : nullptr;
    if (m_closing || !platform || !top->isVisible() || top->isFullScreen() || window->surfaceType() != QSurface::RasterSurface
        || !window->mask().isEmpty() || m_excluded.contains(top) || !top->palette().brush(QPalette::Window).isOpaque())
        return frame;
    // Qt's logical pixels are those of the surface unless QT_SCALE_FACTOR says otherwise.
    const double scale = window->devicePixelRatio() / platform->devicePixelRatio();
    const QMargins margins = platform->frameMargins();
    frame.surface = platform->geometry().size().grownBy(margins);
    const auto add = [&](QWidget* widget, const QRect& rect, double radius) {
        frame.add({.id = idOf(widget), .x = rect.x() * scale + margins.left(), .y = rect.y() * scale + margins.top(),
                   .w = rect.width() * scale, .h = rect.height() * scale, .radius = radius * scale, .style = inkOf(widget)});
    };
    if (qobject_cast<const QMenu*>(top)) {
        add(top, top->rect(), menuRadius);
        return frame;
    }
    const auto* main = qobject_cast<const QMainWindow*>(top);
    if (!main)
        return frame;
    for (auto* dock : std::as_const(m_docks)) {
        if (dock->parentWidget() != main || !dock->isVisible() || dock->isFloating() || dock->internalWinId())
            continue;
        const auto area = main->dockWidgetArea(dock);
        if (area == Qt::LeftDockWidgetArea || area == Qt::RightDockWidgetArea)
            if (const QRect rect = dock->geometry() & top->rect(); std::min(rect.width(), rect.height()) >= smallest)
                add(dock, rect, 0); // one behind another tab lies outside
    }
    return frame;
}

void GlassTracker::repaint(QWidget* top) {
    if (qobject_cast<const QMenu*>(top)) {
        top->update();
        return;
    }
    // An update of the dock does not reach the opaque widgets in it.
    for (auto* dock : std::as_const(m_docks)) {
        if (dock->parentWidget() != top || !dock->isVisible())
            continue;
        dock->update();
        const auto children = dock->findChildren<QWidget*>();
        for (auto* child : children)
            if (isBackground(child))
                child->update();
    }
}

// ---- what happens ----------------------------------------------------------

void GlassTracker::changed(QWidget* widget) {
    if (auto* surface = surfaceOf(widget->window()))
        surface->schedule();
}

bool GlassTracker::eventFilter(QObject* object, QEvent* event) {
    if (!object->isWidgetType())
        return false;
    auto* widget = static_cast<QWidget*>(object);
    const bool isTop = widget->isWindow();
    auto* dock = qobject_cast<QDockWidget*>(widget);
    switch (event->type()) {
    case QEvent::Paint:
        paint(widget, static_cast<QPaintEvent*>(event));
        break;
    case QEvent::UpdateRequest:
        if (auto* surface = isTop ? surfaceOf(widget) : nullptr)
            surface->frame();
        break;
    case QEvent::Show:
        if (isTop && !dock) {
            // A window without a dock gets nothing, not even an alpha channel.
            if (qobject_cast<QMenu*>(widget) ? !widget->testAttribute(Qt::WA_StyleSheetTarget) : !!widget->findChild<QDockWidget*>())
                surfaceOf(widget, true)->attach();
        } else if (dock) {
            adopt(dock);
            changed(dock);
        }
        break;
    case QEvent::Move:
    case QEvent::Resize:
    case QEvent::PaletteChange:
        if (dock || isTop) {
            if (surfaceOf(widget->window()))
                widget->update(); // the new cards belong to the frame that shows them
            changed(widget);
        }
        break;
    case QEvent::Hide:
    case QEvent::ParentChange:
    case QEvent::WindowStateChange:
        if (dock || isTop)
            changed(widget);
        break;
    case QEvent::ChildAdded:
    case QEvent::ChildPolished:
        if (auto* child = qobject_cast<QWidget*>(static_cast<QChildEvent*>(event)->child()); child && !child->isWindow() && dockAround(widget))
            adopt(child);
        break;
    default:
        break;
    }
    return false;
}

// Runs before the widget paints itself, after Qt has filled its background.
void GlassTracker::paint(QWidget* widget, const QPaintEvent* event) {
    if (m_painting == widget)
        m_painting = nullptr;
    QWidget* top = widget->window();
    auto* surface = surfaceOf(top);
    if (!surface || !top->backingStore())
        return;
    const bool isMenu = widget == top && qobject_cast<QMenu*>(widget);
    QWidget* owner = isMenu ? widget : dockAround(widget);
    if (!isMenu && (!owner || !isBackground(widget)))
        return;
    QPainter painter(widget);
    const auto* device = painter.paintEngine()->paintDevice();
    if (device != top->backingStore()->paintDevice())
        return; // a picture of the widget, not the window
    const bool alpha = device->devType() == QInternal::Image && static_cast<const QImage*>(device)->hasAlphaChannel();
    if (!surface->paint(alpha) || !surface->covers(idOf(owner)))
        return;
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    for (const QRect& rect : event->region())
        painter.fillRect(rect, Qt::transparent);
    if (isMenu)
        m_painting = widget;
}
