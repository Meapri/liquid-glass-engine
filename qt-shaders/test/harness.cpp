// Offscreen GPU checks for the LumenGlass shaders and LumenPhysics.qml. Run through run.sh.
//   harness <directory of the scenes> <qsb dir> <png dir> [--es]
#include <QtCore>
#include <QtGui>
#include <QtQml>
#include <QtQuick>
#include <rhi/qrhi.h>
#include <cmath>
#include <functional>

static int failures = 0;
static void check(bool ok, const QString &what)
{
    printf("%s  %s\n", ok ? "PASS" : "FAIL", qPrintable(what));
    fflush(stdout);
    failures += !ok;
}

struct Frame { // RGBA float, premultiplied, top row first
    int w = 0, h = 0;
    QList<float> px;
    const float *at(int x, int y) const { return px.constData() + 4 * (y * w + x); }
    QImage image() const
    {
        QImage out(w, h, QImage::Format_RGBA8888_Premultiplied);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w * 4; ++x)
                out.scanLine(y)[x] = uchar(std::lround(std::clamp(px[4 * y * w + x], 0.f, 1.f) * 255));
        return out;
    }
};

class Stage
{
public:
    static constexpr qreal dpr = 1.5;
    explicit Stage(const QString &qml) : window(&control)
    {
        QQmlComponent component(&engine, QUrl::fromLocalFile(qml));
        root.reset(qobject_cast<QQuickItem *>(component.create()));
        if (!root)
            qFatal("%s", qPrintable(component.errorString()));
        window.setColor(Qt::transparent);
        root->setParentItem(window.contentItem());
        const QSizeF size = root->size();
        window.setGeometry(0, 0, int(size.width()), int(size.height()));
        window.contentItem()->setSize(size);
        if (!control.initialize())
            qFatal("no QRhi");
        pixels = (size * dpr).toSize();
    }
    ~Stage() { release(); root.reset(); control.invalidate(); }

    Frame render(bool precise = false)
    {
        if (!texture || precise != isPrecise)
            allocate(precise);
        control.polishItems();
        control.beginFrame();
        control.sync();
        control.render();
        QRhiReadbackResult result;
        auto *batch = control.rhi()->nextResourceUpdateBatch();
        batch->readBackTexture({texture.get()}, &result);
        control.commandBuffer()->resourceUpdate(batch);
        control.endFrame();
        control.rhi()->finish();
        Frame f{pixels.width(), pixels.height(), {}};
        f.px.resize(4 * f.w * f.h);
        const bool flip = control.rhi()->isYUpInFramebuffer();
        for (int y = 0; y < f.h; ++y) {
            const qsizetype row = 4 * f.w * qsizetype(flip ? f.h - 1 - y : y);
            for (int i = 0; i < 4 * f.w; ++i)
                f.px[4 * f.w * y + i] = precise ? reinterpret_cast<const float *>(result.data.constData())[row + i]
                                                : uchar(result.data[row + i]) / 255.f;
        }
        return f;
    }
    // Applies the properties, restores the ones of the previous shot
    Frame shot(const QVariantMap &props, bool precise = false)
    {
        for (auto [k, v] : std::as_const(saved).asKeyValueRange())
            if (!props.contains(k))
                root->setProperty(qPrintable(k), v);
        saved.clear();
        QVariantMap all = props;
        all["precise"] = precise;
        for (auto [k, v] : all.asKeyValueRange()) {
            if (!defaults.contains(k))
                defaults[k] = root->property(qPrintable(k));
            saved[k] = defaults[k];
            if (!root->setProperty(qPrintable(k), v))
                qFatal("no property %s", qPrintable(k));
        }
        render(precise); // the first frame creates and fills the capture
        return render(precise);
    }

    QQmlEngine engine;
    QQuickRenderControl control;
    QQuickWindow window;
    std::unique_ptr<QQuickItem> root;
    QSize pixels;

private:
    void release() { window.setRenderTarget({}); pass.reset(); target.reset(); depth.reset(); texture.reset(); }
    void allocate(bool precise)
    {
        release();
        isPrecise = precise;
        QRhi *rhi = control.rhi();
        texture.reset(rhi->newTexture(precise ? QRhiTexture::RGBA32F : QRhiTexture::RGBA8, pixels, 1,
                                      QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
        depth.reset(rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil, pixels));
        if (!texture->create() || !depth->create())
            qFatal("no render target");
        QRhiTextureRenderTargetDescription desc{QRhiColorAttachment(texture.get())};
        desc.setDepthStencilBuffer(depth.get());
        target.reset(rhi->newTextureRenderTarget(desc));
        pass.reset(target->newCompatibleRenderPassDescriptor());
        target->setRenderPassDescriptor(pass.get());
        target->create();
        auto quick = QQuickRenderTarget::fromRhiRenderTarget(target.get());
        quick.setDevicePixelRatio(dpr);
        window.setRenderTarget(quick);
    }
    bool isPrecise = false;
    QVariantMap saved, defaults;
    std::unique_ptr<QRhiTexture> texture;
    std::unique_ptr<QRhiRenderBuffer> depth;
    std::unique_ptr<QRhiTextureRenderTarget> target;
    std::unique_ptr<QRhiRenderPassDescriptor> pass;
};

static double decode(double c) { return c <= .04045 ? c / 12.92 : std::pow((c + .055) / 1.055, 2.4); }
static double luma(double r, double g, double b) { return .2126 * decode(r) + .7152 * decode(g) + .0722 * decode(b); }
static double luma(const QColor &c) { return luma(c.redF(), c.greenF(), c.blueF()); }
static double ratio(double a, double b) { return (std::max(a, b) + .05) / (std::min(a, b) + .05); }

// Largest channel difference, over the pixels `where` accepts
static double diff(const Frame &a, const Frame &b, const std::function<bool(int, int)> &where = {})
{
    double most = 0;
    for (int y = 0; y < a.h; ++y)
        for (int x = 0; x < a.w; ++x)
            if (!where || where(x, y))
                for (int c = 0; c < 4; ++c)
                    most = std::max(most, double(std::abs(a.at(x, y)[c] - b.at(x, y)[c])));
    return most;
}

struct Lab {
    Stage stage;
    QString qsb, out;
    QUrl shader(const QString &name) const { return QUrl::fromLocalFile(qsb + "/" + name + ".frag.qsb"); }

    // At least `inset` px inside full coverage
    static bool covered(const Frame &layer, int x, int y, int inset = 2)
    {
        for (int j = -inset; j <= inset; ++j)
            for (int i = -inset; i <= inset; ++i) {
                const int u = x + i, v = y + j;
                if (u < 0 || v < 0 || u >= layer.w || v >= layer.h || layer.at(u, v)[3] < .999f)
                    return false;
            }
        return true;
    }

    void reference()
    {
        struct Case { const char *name, *ref; QVariantMap extra; };
        const Case cases[] = {{"lumen_refract", "ref1", {}}, {"lumen_refract_achromatic", "ref1a", {}},
            {"lumen_morph", "ref3", {{"capsules", true}}}, {"lumen_overlay", "ref2", {{"zeroTap", true}, {"scrim", .5}}}};
        for (const Case &c : cases) {
            double worst = 0;
            for (const char *mode : {"light", "dark"})
                for (const char *bg : {"white", "black", "stripes", "noise"}) {
                    QVariantMap p{{"mode", mode}, {"backdropKind", bg}, {"neutral", true}, {"layerOnly", true}, {"alpha", .627}};
                    p.insert(c.extra);
                    p["shader"] = shader(c.name);
                    const Frame a = stage.shot(p);
                    p["shader"] = shader(c.ref);
                    worst = std::max(worst, diff(a, stage.shot(p)));
                }
            check(worst * 255 < 1.5, QString("%1, neutral extension vs optics_reference: max %2/255").arg(c.name).arg(worst * 255, 0, 'f', 0));
        }
    }

    void contrast()
    {
        struct Backdrop { const char *kind; const char *flat; };
        const Backdrop backdrops[] = {{"white", ""}, {"black", ""}, {"stripes", ""}, {"noise", ""}, {"page", ""},
            {"flat", "#000000"}, {"flat", "#ff00cc"}, {"flat", "#00ff80"}, {"flat", "#808080"}};
        for (const char *name : {"lumen_refract", "lumen_refract_achromatic", "lumen_morph"})
            for (bool zinc : {false, true})
                for (const char *mode : {"light", "dark"}) {
                    double primary = 99, secondary = 99;
                    QStringList each;
                    for (const Backdrop &b : backdrops) {
                        double p0 = 99, s0 = 99;
                        for (int tier : {1, 2})
                            for (double pointer : {0., .12}) {
                                QVariantMap p{{"shader", shader(name)}, {"mode", mode}, {"tier", tier}, {"zinc", zinc},
                                    {"backdropKind", b.kind}, {"layerOnly", true}, {"pointer", pointer},
                                    {"capsules", QString(name) == "lumen_morph"}};
                                if (*b.flat)
                                    p["flatColor"] = QColor(b.flat);
                                const Frame f = stage.shot(p);
                                const double ink = luma(stage.root->property("ink").value<QColor>());
                                const double sec = luma(stage.root->property("secondary").value<QColor>());
                                for (int y = 0; y < f.h; ++y)
                                    for (int x = 0; x < f.w; ++x)
                                        if (covered(f, x, y)) {
                                            const float *c = f.at(x, y);
                                            const double l = luma(c[0], c[1], c[2]);
                                            p0 = std::min(p0, ratio(ink, l));
                                            s0 = std::min(s0, ratio(sec, l));
                                        }
                            }
                        each << QString("%1 %2/%3").arg(*b.flat ? b.flat : b.kind).arg(p0, 0, 'f', 2).arg(s0, 0, 'f', 2);
                        primary = std::min(primary, p0);
                        secondary = std::min(secondary, s0);
                    }
                    check(primary >= 7 && secondary >= 4.5, QString("%1 contrast, %2 %3: min %4 primary, %5 secondary  [%6]")
                        .arg(name, zinc ? "Theme.qml" : "#6750a4", mode).arg(primary, 0, 'f', 3).arg(secondary, 0, 'f', 3).arg(each.join(", ")));
                }
        // The overlay cannot see the page: measured with its scrim, composited on the worst extreme
        for (const char *mode : {"light", "dark"}) {
            double worst = 99, second = 99;
            const bool light = QString(mode) == "light";
            const Frame f = stage.shot({{"shader", shader("lumen_overlay")}, {"mode", mode}, {"zeroTap", true},
                {"scrim", .72}, {"backdropKind", light ? "black" : "white"}, {"flatColor", QColor(Qt::black)}});
            const double ink = luma(stage.root->property("ink").value<QColor>());
            for (int y = 45; y < f.h - 45; ++y)
                for (int x = 60; x < f.w - 60; ++x)
                {
                    const double l = luma(f.at(x, y)[0], f.at(x, y)[1], f.at(x, y)[2]);
                    worst = std::min(worst, ratio(ink, l));
                    second = std::min(second, ratio(luma(stage.root->property("secondary").value<QColor>()), l));
                }
            check(worst >= 7 && second >= 4.5, QString("lumen_overlay %1 over the opposite extreme, scrim .72: %2 primary, %3 secondary").arg(mode).arg(worst, 0, 'f', 2).arg(second, 0, 'f', 2));
        }
    }

    void premultiplied()
    {
        double most = -1;
        bool finite = true;
        for (const char *name : {"lumen_refract", "lumen_refract_achromatic", "lumen_morph", "lumen_overlay"})
            for (const char *mode : {"light", "dark"})
                for (const char *bg : {"white", "black", "noise"})
                    for (double alpha : {1., .627})
                        for (bool precise : {true, false}) {
                            const Frame f = stage.shot({{"shader", shader(name)}, {"mode", mode}, {"backdropKind", bg}, {"tier", 0},
                                {"alpha", alpha}, {"layerOnly", true}, {"pointer", .12}, {"nudge", QVector2D(.375f, .499f)},
                                {"zeroTap", QString(name) == "lumen_overlay"}, {"capsules", QString(name) == "lumen_morph"}}, precise);
                            for (qsizetype i = 0; i < f.px.size(); i += 4)
                                for (int c = 0; c < 3; ++c) {
                                    finite &= std::isfinite(f.px[i + c]) && f.px[i + c] >= 0;
                                    most = std::max(most, double(f.px[i + c] - f.px[i + 3]));
                                }
                        }
        check(finite && most <= 1e-6, QString("premultiplied: finite, >= 0, max(rgb - a) = %1").arg(most));
    }

    // Largest change per step while a parameter sweeps. Halving the step halves it, unless there is a jump.
    double sweepRatio(QVariantMap p, const char *key, double from, double to, int steps, double *coarse)
    {
        double m[2] = {0, 0};
        for (int pass = 0; pass < 2; ++pass) {
            const int n = steps << pass;
            Frame last;
            for (int i = 0; i <= n; ++i) {
                p[key] = from + (to - from) * i / n;
                Frame f = stage.shot(p, true);
                if (i)
                    m[pass] = std::max(m[pass], diff(f, last));
                last = std::move(f);
            }
        }
        *coarse = m[0];
        return m[1] / m[0];
    }

    void optics()
    {
        // Straight edge of a large bevel on black and white bars, no finish
        const QVariantMap base{{"backdropKind", "bars"}, {"tier", 1}, {"neutral", true}, {"guard", false}, {"layerOnly", true}};
        auto with = [&](const QString &name, QVariantMap extra) {
            QVariantMap p = base;
            p.insert(extra);
            p["shader"] = shader(name);
            return p;
        };
        double coarse = 0;
        double r = sweepRatio(with("lumen_refract", {}), "blue", .02, .30, 40, &coarse);
        check(r < .65, QString("dispersion fades in without a step: step/2 changes the image %1x as much (max %2 per step)").arg(r, 0, 'f', 2).arg(coarse, 0, 'f', 3));
        r = sweepRatio(with("control_hard_split", {}), "blue", .02, .30, 40, &coarse);
        check(r > .8, QString("control, the same shader with a hard 0.5 px threshold does jump: %1x (max %2)").arg(r, 0, 'f', 2).arg(coarse, 0, 'f', 3));
        r = sweepRatio(with("lumen_refract", {{"blue", 0.}}), "height0", .02, .80, 80, &coarse);
        check(r < .65, QString("refraction grows from zero without a step: %1x (max %2 per step)").arg(r, 0, 'f', 2).arg(coarse, 0, 'f', 3));

        const Frame split = stage.shot(with("lumen_refract", {})), plain = stage.shot(with("lumen_refract_achromatic", {}));
        const Frame flat = stage.shot(with("lumen_refract", {{"height0", 0.}}));
        const double bevel = 14 * Stage::dpr;
        // Inset from the box: a lower bound of the depth everywhere, corners included
        auto depth = [&](int x, int y) {
            return std::min(split.w / 2. - 24 - std::abs(x + .5 - split.w / 2.), split.h / 2. - 24 - std::abs(y + .5 - split.h / 2.));
        };
        const double radius = 24 * Stage::dpr;
        auto center = [&](int x, int y) { return depth(x, y) > bevel + .16 * radius + 1; };
        auto bevelBand = [&](int x, int y) { return depth(x, y) > 0 && depth(x, y) < bevel; };
        const char *tiers[] = {"Clear", "Balanced", "Focused"};
        for (int tier : {0, 1, 2}) {
            double fringe[2] = {0, 0};
            int i = 0;
            for (const char *name : {"lumen_refract", "lumen_refract_achromatic"}) {
                const Frame f = stage.shot(with(name, {{"tier", tier}}));
                for (int y = 0; y < f.h; ++y)
                    for (int x = 0; x < f.w; ++x)
                        if (covered(f, x, y, 1))
                            fringe[i] = std::max(fringe[i], double(std::abs(f.at(x, y)[0] - f.at(x, y)[2])));
                ++i;
            }
            const QString text = QString("%1 prism on black and white bars: max |R-B| %2/255 (achromatic build %3/255)")
                .arg(tiers[tier]).arg(fringe[0] * 255, 0, 'f', 0).arg(fringe[1] * 255, 0, 'f', 0);
            if (tier == 1)
                check(fringe[0] * 255 > 20 && fringe[1] * 255 < 2, text);
            else
                printf("INFO  %s\n", qPrintable(text));
        }
        for (int tier : {0, 1, 2}) {
            const Frame f = stage.shot(with("lumen_refract", {{"tier", tier}, {"blue", .30}}));
            double fringe = 0;
            for (qsizetype i = 0; i < f.px.size(); i += 4)
                fringe = std::max(fringe, double(std::abs(f.px[i] - f.px[i + 2])));
            printf("INFO  %s with optical.y at its .30 limit: max |R-B| %.0f/255\n", tiers[tier], fringe * 255);
        }
        check(diff(split, plain, center) == 0 && diff(split, flat, center) == 0, "flat center: no prism, no displacement, bit-identical to flat glass");
        check(diff(split, flat, bevelBand) > .2, QString("bevel bends the backdrop: max change %1").arg(diff(split, flat, bevelBand), 0, 'f', 2));
    }

    void morph()
    {
        const QVariantMap base{{"shader", shader("lumen_morph")}, {"capsules", true}, {"layerOnly", true}, {"tier", 0},
                               {"guard", false}, {"support", 18.}};
        auto at = [&](double gap, bool precise = false, const char *bg = "white") {
            QVariantMap p = base;
            p["gap"] = gap;
            p["backdropKind"] = bg;
            return stage.shot(p, precise);
        };
        // The bridge closes at K/3 = 6 dp. Look at the middle column.
        auto neck = [](const Frame &f) { float a = 0; for (int y = 0; y < f.h; ++y) a = std::max(a, f.at(f.w / 2, y)[3]); return a; };
        const float open = neck(at(8)), closed = neck(at(4));
        check(open < .3 && closed > .999, QString("bridge: middle coverage %1 at 8 dp gap, %2 at 4 dp (closes at 6)").arg(open, 0, 'f', 2).arg(closed, 0, 'f', 2));
        QVariantMap p = base;
        p["backdropKind"] = "white";
        double coarse = 0;
        const double r = sweepRatio(p, "gap", 10, -10, 40, &coarse);
        check(r < .65, QString("merging moves without a jump: step/2 changes the image %1x (max %2 per 0.5 dp)").arg(r, 0, 'f', 2).arg(coarse, 0, 'f', 3));
        // Slide the group under the pixel grid in 1/8 and 1/16 px steps. A seam is a step in the
        // shading at some position, and would not shrink with the step.
        p["backdropKind"] = "black";
        for (double gap : {4., 0.}) {
            p["gap"] = gap;
            const double q = sweepRatio(p, "slide", 0, 4, 32, &coarse);
            check(q < .65, QString("no seam at %1 dp gap: step/2 changes the shading %2x (max %3 per 1/8 px)").arg(gap).arg(q, 0, 'f', 2).arg(coarse, 0, 'f', 3));
        }
        p["gap"] = -8;
        p["support"] = 0;
        const double seam = sweepRatio(p, "slide", 0, 4, 32, &coarse);
        check(seam > .8, QString("control, a plain min() does leave one: %1x (max %2)").arg(seam, 0, 'f', 2).arg(coarse, 0, 'f', 3));
        double mirror = 0;
        for (double gap : {4., 0., -8.}) {
            const Frame f = at(gap, true);
            for (int y = 0; y < f.h; ++y)
                for (int x = 0; x < f.w; ++x)
                    mirror = std::max(mirror, 0.0 + std::abs(f.at(x, y)[3] - f.at(f.w - 1 - x, y)[3]));
        }
        check(mirror < 1e-4, QString("the union is symmetric: max coverage difference %1").arg(mirror));
    }

    // Montage at physical resolution, plus a 4x crop of one edge
    void sheets()
    {
        auto save = [&](const QString &name, const QList<QList<QImage>> &rows, int zoom = 1) {
            int w = 0, h = 0;
            for (const auto &row : rows) {
                int rw = 0;
                for (const auto &i : row) rw += i.width() * zoom + 8;
                w = std::max(w, rw);
                h += row[0].height() * zoom + 8;
            }
            QImage sheet(w + 8, h + 8, QImage::Format_RGB32);
            sheet.fill(QColor("#7f7f86"));
            QPainter p(&sheet);
            int y = 8;
            for (const auto &row : rows) {
                int x = 8;
                for (const auto &i : row) {
                    p.drawImage(QRect(x, y, i.width() * zoom, i.height() * zoom), i);
                    x += i.width() * zoom + 8;
                }
                y += row[0].height() * zoom + 8;
            }
            p.end();
            check(sheet.save(out + "/" + name), out + "/" + name);
        };
        const QStringList backdrops{"white", "black", "stripes", "page"};
        for (const char *name : {"lumen_refract", "lumen_refract_achromatic", "lumen_overlay"}) {
            QList<QList<QImage>> rows;
            for (const char *mode : {"light", "dark"}) {
                rows << QList<QImage>{};
                for (const QString &bg : backdrops)
                    rows.last() << stage.shot({{"shader", shader(name)}, {"mode", mode}, {"backdropKind", bg}, {"label", true},
                        {"zeroTap", QString(name) == "lumen_overlay"}}).image();
            }
            save(QString(name) + ".png", rows);
        }
        QList<QList<QImage>> rows;
        for (const char *mode : {"light", "dark"})
            for (const char *bg : {"white", "black", "stripes"}) {
                rows << QList<QImage>{};
                for (double gap : {10., 7., 5., 2., -8.})
                    rows.last() << stage.shot({{"shader", shader("lumen_morph")}, {"mode", mode}, {"backdropKind", bg}, {"tier", 0},
                        {"guard", false}, {"capsules", true}, {"gap", gap}}).image();
            }
        save("lumen_morph.png", rows);
        rows.clear();
        for (const char *name : {"lumen_refract", "lumen_refract_achromatic"}) {
            rows << QList<QImage>{};
            for (const char *bg : {"bars", "stripes", "page"})
                rows.last() << stage.shot({{"shader", shader(name)}, {"backdropKind", bg}, {"tier", 1}, {"neutral", true}, {"guard", false}})
                                   .image().copy(18, 18, 110, 80);
        }
        save("bevel_4x.png", rows, 4);
    }

    // OpenGL ES runs the ESSL 100 variant, which has no prism, written first by a separate process
    void probes(bool es)
    {
        const QString tag = es ? "es" : "gl";
        // No text: the two platform plugins hint glyphs differently
        for (const char *name : {"lumen_refract", "lumen_refract_achromatic", "lumen_morph", "lumen_overlay"})
            stage.shot({{"shader", shader(name)}, {"backdropKind", "noise"}, {"capsules", QString(name) == "lumen_morph"},
                {"zeroTap", QString(name) == "lumen_overlay"}, {"layerOnly", true}}).image().save(qsb + "/" + tag + "_" + name + ".png");
        if (es)
            return;
        for (const char *name : {"lumen_refract", "lumen_refract_achromatic", "lumen_morph", "lumen_overlay"}) {
            const bool achromatic = QString(name).startsWith("lumen_refract");
            const QImage a(qsb + "/gl_" + (achromatic ? "lumen_refract_achromatic" : name) + ".png"), b(qsb + "/es_" + name + ".png");
            if (b.isNull()) {
                printf("SKIP  %s on OpenGL ES\n", name);
                continue;
            }
            int most = 0, count = 0;
            for (int y = 0; y < a.height(); ++y)
                for (int x = 0; x < a.width(); ++x) {
                    const QRgb p = a.pixel(x, y), q = b.pixel(x, y);
                    const int d = std::max({std::abs(qRed(p) - qRed(q)), std::abs(qGreen(p) - qGreen(q)), std::abs(qBlue(p) - qBlue(q)), std::abs(qAlpha(p) - qAlpha(q))});
                    most = std::max(most, d);
                    count += d > 2;
                }
            check(count < a.width() * a.height() / 100, QString("%1, ESSL 100 vs desktop GLSL: max %2/255, %3 pixels over 2/255").arg(name).arg(most).arg(count));
        }
    }
};

static void physics(const QString &dir)
{
    Stage stage(dir + "/PhysicsScene.qml");
    auto *lumen = stage.root->property("physics").value<QObject *>();
    auto *drop = stage.root->property("toggle").value<QObject *>();
    auto num = [](QObject *o, const char *k) { return o->property(k).toDouble(); };
    auto advance = [&](QPointF s, double target, double k, double c, double dt) {
        QPointF r;
        QMetaObject::invokeMethod(lumen, "advance", Q_RETURN_ARG(QPointF, r), Q_ARG(double, s.x()), Q_ARG(double, s.y()),
                                  Q_ARG(double, target), Q_ARG(double, k), Q_ARG(double, c), Q_ARG(double, dt));
        return r;
    };

    // The closed form against a fine RK4 integration, and against itself at other frame rates
    double error = 0, split = 0;
    const double presets[][2] = {{2304, 72}, {1936, 72}, {1681, 62}, {2116, 80}, {1296, 56}, {1024, 52}};
    for (const auto &[k, c] : presets) {
        double x = 0, v = 300;
        const double h = 1e-5;
        auto f = [&](double x, double v) { return -c * v - k * (x - 100); };
        for (int i = 0; i < 5000; ++i) {
            const double k1 = v, l1 = f(x, v), k2 = v + h / 2 * l1, l2 = f(x + h / 2 * k1, k2);
            const double k3 = v + h / 2 * l2, l3 = f(x + h / 2 * k2, k3), k4 = v + h * l3, l4 = f(x + h * k3, k4);
            x += h / 6 * (k1 + 2 * k2 + 2 * k3 + k4);
            v += h / 6 * (l1 + 2 * l2 + 2 * l3 + l4);
        }
        const QPointF once = advance({0, 300}, 100, k, c, .05);
        error = std::max({error, std::abs(once.x() - x), std::abs(once.y() - v) / 1000});
        QPointF many(0, 300);
        for (int i = 0; i < 6; ++i)
            many = advance(many, 100, k, c, .05 / 6);
        split = std::max(split, std::abs(many.x() - once.x()));
    }
    check(error < 1e-6 && split < 1e-9, QString("advance() is exact: %1 dp from RK4, %2 dp between 20 and 120 Hz").arg(error).arg(split));

    // Deterministic settle: step() by hand at three rates. Longest travel of each preset.
    struct Run { const char *name; double from, to, width; };
    for (const Run &r : {Run{"toggle", 17, 37, 26}, Run{"slider", 20, 220, 28}, Run{"segment", 40, 240, 96}, Run{"segment", 40, 440, 96}})
        for (double hz : {60., 120.}) {
            auto *d = stage.root->property(r.name).value<QObject *>();
            const QSizeF rest = d->property("restSize").toSizeF();
            d->setProperty("target", r.from);
            QMetaObject::invokeMethod(d, "snap");
            d->setProperty("target", r.to);
            d->setProperty("restSize", QSizeF(r.width, rest.height()));
            QMetaObject::invokeMethod(d, "tap");
            int n = 0;
            double before = 0, widthBefore = 0, stretched = 0, areaError = 0, liftPeak = 0;
            const QVariantList spec = lumen->property("drops").value<QJSValue>().property(r.name).toVariant().toList();
            while (d->property("running").toBool() && n < 1000) {
                // Where this step lands, which is what a snap would skip over
                const QVariantList spring = lumen->property("springs").value<QJSValue>().property(r.name).toVariant().toList();
                before = std::abs(advance({num(d, "position"), num(d, "velocity")}, r.to, spring[0].toDouble(), spring[1].toDouble(), 1 / hz).x() - r.to);
                const QSizeF s = d->property("size").toSizeF();
                const double p = std::clamp(num(d, "lift"), 0., 1.04);
                const double w = num(qvariant_cast<QObject *>(d->property("internalState")), "width");
                const double area = (w + p * spec[0].toDouble()) * (rest.height() + p * spec[1].toDouble());
                areaError = std::max(areaError, std::abs(s.width() * s.height() / area - 1));
                stretched = std::max(stretched, s.width() / (w + p * spec[0].toDouble()) - 1);
                liftPeak = std::max(liftPeak, p);
                QMetaObject::invokeMethod(d, "step", Q_ARG(double, 1 / hz));
                widthBefore = std::abs(w - r.width);
                ++n;
            }
            const bool exact = num(d, "position") == r.to && num(d, "velocity") == 0 && num(d, "lift") == 0
                            && d->property("size").toSizeF() == QSizeF(r.width, rest.height());
            check(exact && n / hz <= .3334 && areaError < 1e-9 && (before < .05 || n / hz >= .32),
                  QString("%1 %2 dp at %3 Hz: exact rest after %4 ms, snapped from %5 dp (width %9 a frame earlier), stretch %6%, lift %7, area error %8")
                      .arg(r.name).arg(r.to - r.from).arg(hz).arg(1000 * n / hz, 0, 'f', 0).arg(before, 0, 'f', 4)
                      .arg(100 * stretched, 0, 'f', 1).arg(liftPeak, 0, 'f', 2).arg(areaError, 0, 'g', 1).arg(widthBefore, 0, 'f', 4));
            d->setProperty("restSize", rest);
            QMetaObject::invokeMethod(d, "snap");
        }

    // Pointer: drag at 600 dp/s, hold, release, on a hand-fed clock
    QMetaObject::invokeMethod(drop, "press", Q_ARG(double, 17.));
    const double t0 = double(QDateTime::currentMSecsSinceEpoch());
    for (int i = 1; i <= 25; ++i) {
        QMetaObject::invokeMethod(drop, "dragTo", Q_ARG(double, 17 + 4.8 * i), Q_ARG(QVariant, t0 + 8 * i));
        QMetaObject::invokeMethod(drop, "step", Q_ARG(double, .008));
    }
    const double v = num(drop, "velocity");
    const QSizeF s = drop->property("size").toSizeF();
    check(std::abs(v - 600) < 12 && std::abs(s.width() * s.height() - 38 * 28) < 2 && s.width() > 43,
          QString("drag at 600 dp/s: velocity %1, droplet %2 x %3 (still: 38 x 28)").arg(v, 0, 'f', 1).arg(s.width(), 0, 'f', 2).arg(s.height(), 0, 'f', 2));
    int n = 0;
    for (; drop->property("running").toBool() && n < 1000; ++n)
        QMetaObject::invokeMethod(drop, "step", Q_ARG(double, .008));
    check(num(drop, "lift") == 1 && num(drop, "position") == 137 && drop->property("size").toSizeF() == QSizeF(38, 28),
          QString("held still: sleeps lifted after %1 ms, 38 x 28").arg(n * 8));
    drop->setProperty("target", 17);
    QMetaObject::invokeMethod(drop, "release");
    QMetaObject::invokeMethod(drop, "step", Q_ARG(double, .100));
    check(!drop->property("running").toBool() && num(drop, "position") == 17 && num(drop, "lift") == 0, "a 100 ms frame gap snaps and stops");
    lumen->setProperty("reduceMotion", true);
    drop->setProperty("target", 37);
    check(!drop->property("running").toBool() && num(drop, "position") == 37, "reduced motion jumps without a frame");
    lumen->setProperty("reduceMotion", false);

    // Real clock and real rendering
    int scene = 0;
    QObject::connect(&stage.control, &QQuickRenderControl::sceneChanged, [&] { ++scene; });
    QObject::connect(&stage.control, &QQuickRenderControl::renderRequested, [&] { ++scene; });
    auto *frames = qvariant_cast<QObject *>(drop->property("frames"));
    int ticks = 0;
    QObject counter;
    struct Tick : QObject {};
    auto spin = [&](int ms) { QEventLoop loop; QTimer::singleShot(ms, &loop, &QEventLoop::quit); loop.exec(); };
    stage.render();
    spin(200);
    QMetaObject::invokeMethod(drop, "tap"); // wakes after a pause: must integrate, not snap
    drop->setProperty("target", 17);
    QElapsedTimer clock;
    clock.start();
    qint64 rested = -1;
    int last = frames->property("currentFrame").toInt();
    double liftPeak = 0;
    while (clock.elapsed() < 1000 && rested < 0) {
        spin(4);
        const int now = frames->property("currentFrame").toInt();
        liftPeak = std::max(liftPeak, num(drop, "lift"));
        if (now > last) { ticks += now - last; last = now; stage.render(); }
        if (!drop->property("running").toBool()) rested = clock.elapsed();
    }
    check(rested > 100 && rested < 400 && liftPeak > .8, QString("real clock: %1 frames, at rest after %2 ms, lift peaked at %3").arg(ticks).arg(rested).arg(liftPeak, 0, 'f', 2));
    stage.render();
    spin(50);
    scene = 0;
    last = frames->property("currentFrame").toInt();
    int triggered = 0;
    for (const char *name : {"toggle", "slider", "segment"}) {
        auto *f = qvariant_cast<QObject *>(stage.root->property(name).value<QObject *>()->property("frames"));
        triggered += f->property("running").toBool();
    }
    spin(3000);
    check(scene == 0 && triggered == 0 && frames->property("currentFrame").toInt() == last,
          QString("3 s at rest: %1 clock ticks, %2 scene changes or render requests").arg(frames->property("currentFrame").toInt() - last).arg(scene));
}

int main(int argc, char **argv)
{
    const bool es = argc > 4 && !qstrcmp(argv[4], "--es");
    if (es) {
        QSurfaceFormat f;
        f.setRenderableType(QSurfaceFormat::OpenGLES);
        f.setVersion(3, 0);
        QSurfaceFormat::setDefaultFormat(f);
    }
    QGuiApplication app(argc, argv);
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    const QString dir = argv[1];
    Lab lab{Stage(dir + "/GlassScene.qml"), argv[2], argv[3]};
    printf("GPU   %s\n", lab.stage.control.rhi()->driverInfo().deviceName.constData());
    lab.probes(es);
    if (es)
        return 0;
    lab.reference();
    lab.contrast();
    lab.premultiplied();
    lab.optics();
    lab.morph();
    lab.sheets();
    physics(dir);
    printf("%d failed\n", failures);
    return failures != 0;
}
