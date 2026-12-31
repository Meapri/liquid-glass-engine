#pragma once

#include <QProxyStyle>

class GlassTracker;

// Fusion. Where the compositor has put glass behind a menu, its panel, frame
// and highlight fit the glass; everything else is Fusion's own.
class LumenGlassStyle : public QProxyStyle {
    Q_OBJECT
public:
    LumenGlassStyle();
    ~LumenGlassStyle() override;

    using QProxyStyle::polish;
    using QProxyStyle::unpolish;
    void polish(QWidget* widget) override;
    void unpolish(QWidget* widget) override;
    void drawPrimitive(PrimitiveElement element, const QStyleOption* option, QPainter* painter, const QWidget* widget) const override;
    void drawControl(ControlElement element, const QStyleOption* option, QPainter* painter, const QWidget* widget) const override;

private:
    GlassTracker* const m_tracker;
};
