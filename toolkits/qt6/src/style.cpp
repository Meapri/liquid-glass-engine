#include "style.hpp"

#include <QPainter>
#include <QStyleOptionMenuItem>

#include "tracker.hpp"

LumenGlassStyle::LumenGlassStyle() : QProxyStyle(QStringLiteral("Fusion")), m_tracker(GlassTracker::acquire()) {}

LumenGlassStyle::~LumenGlassStyle() { GlassTracker::release(); }

void LumenGlassStyle::polish(QWidget* widget) {
    QProxyStyle::polish(widget);
    m_tracker->polish(widget);
}

void LumenGlassStyle::unpolish(QWidget* widget) {
    m_tracker->unpolish(widget);
    QProxyStyle::unpolish(widget);
}

void LumenGlassStyle::drawPrimitive(PrimitiveElement element, const QStyleOption* option, QPainter* painter, const QWidget* widget) const {
    // The compositor draws both, with round corners.
    if ((element == PE_PanelMenu || element == PE_FrameMenu) && m_tracker->onGlass(widget))
        return;
    QProxyStyle::drawPrimitive(element, option, painter, widget);
}

void LumenGlassStyle::drawControl(ControlElement element, const QStyleOption* option, QPainter* painter, const QWidget* widget) const {
    const auto* item = element == CE_MenuItem ? qstyleoption_cast<const QStyleOptionMenuItem*>(option) : nullptr;
    if (item && item->menuItemType != QStyleOptionMenuItem::Separator && (item->state & State_Selected) && (item->state & State_Enabled)
        && m_tracker->onGlass(widget)) {
        // Fusion's bar would reach into the corners. A pill in the same color, then Fusion without its own.
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(Qt::NoPen);
        painter->setBrush(item->palette.highlight());
        painter->drawRoundedRect(QRectF(item->rect).adjusted(3, 1, -3, -1), 8, 8);
        painter->restore();
        QStyleOptionMenuItem label(*item);
        label.palette.setBrush(QPalette::Highlight, Qt::transparent);
        QProxyStyle::drawControl(element, &label, painter, widget);
        return;
    }
    QProxyStyle::drawControl(element, option, painter, widget);
}
