// glass_test glass|decorated|scaled|missing|elsewhere
// The plugin in a real Qt application on the Wayland platform, seen from the
// side of the compositor: which requests came, and what is in the pixels.
#include "mock.hpp"

#include <QtTest>
#include <QtWidgets>

static Mock* mock;
static QString mode;
static QStringList warnings;

class QQuickWidget : public QWidget { // only the name counts
    Q_OBJECT
};

enum Phase : uint32_t { Prepare, Activate, Clear };
enum Reason : uint32_t { Invalid = 2, Unavailable = 3, OverBudget = 4, RevokedConfig = 5 };

static int alpha(const QImage& i, QPoint p) { return qAlpha(i.pixel(p)); }
static bool opaque(const QImage& i, QRect r = {}) {
    r = r.isNull() ? i.rect() : r & i.rect();
    for (int y = r.top(); y <= r.bottom(); ++y)
        for (int x = r.left(); x <= r.right(); ++x)
            if (alpha(i, {x, y}) != 255) {
                qInfo("alpha %d at %d,%d of %dx%d", alpha(i, {x, y}), x, y, i.width(), i.height());
                return false;
            }
    return true;
}
static QRect rectOf(const Mock::Card& c) { return {c[1] / 256, c[2] / 256, c[3] / 256, c[4] / 256}; }
static int count(const Mock::Surface& s, uint32_t phase) {
    return int(std::ranges::count(s.requests, phase, &Mock::Request::phase));
}
// Qt attaches an empty buffer to every window it exposes while this is set.
// Applications are to be tested here, not that. Read once, at the first window.
static void asApplication() { qunsetenv("QT_QTESTLIB_RUNNING"); }
static void settle(int ms = 120) { QTest::qWait(ms); }

// Like a file manager: places on the left, a terminal below, files in the middle.
struct Window : QMainWindow {
    QDockWidget *places = new QDockWidget("Places", this), *terminal = new QDockWidget("Terminal", this);
    QListWidget *list = new QListWidget, *files = new QListWidget;
    Window() {
        list->addItems({"Home", "Desktop", "Downloads", "Trash"});
        list->setFrameShape(QFrame::NoFrame);
        list->setCurrentRow(1);
        places->setWidget(list);
        terminal->setWidget(new QPlainTextEdit("$"));
        files->addItems({"a", "b", "c"});
        setCentralWidget(files);
        addToolBar("Main")->addAction("Back");
        addDockWidget(Qt::LeftDockWidgetArea, places);
        addDockWidget(Qt::BottomDockWidgetArea, terminal);
        statusBar()->showMessage("3 files");
        resize(700, 480);
    }
    QRect sidebar() const { return places->geometry(); }
    QRect free() const { // below the items
        const QRect last = list->visualItemRect(list->item(3));
        return QRect(list->viewport()->mapTo(this, last.bottomLeft() + QPoint(0, 4)), places->geometry().bottomRight());
    }
};

struct Menu : QMenu {
    explicit Menu(QWidget* parent) : QMenu(parent) {
        addAction(QIcon::fromTheme("edit-cut"), "Cut")->setShortcut(QKeySequence::Cut);
        addAction("Copy");
        addSeparator();
        addMenu("More")->addAction("Properties");
        setMinimumWidth(180);
    }
};

class GlassTest : public QObject {
    Q_OBJECT

    std::optional<Mock::Surface> glassy() {
        if (!QTest::qWaitFor([] { const auto s = mock->window(); return s && !s->glass.isEmpty(); }, 3000))
            return std::nullopt;
        settle();
        return mock->window();
    }

private Q_SLOTS:
    void init() {
        asApplication();
        warnings.clear();
        mock->set([] { mock->rejectPrepare = mock->rejectActivate = 0; mock->onlyMapped = false; });
        QCOMPARE(qApp->style()->name(), QString("lumen-glass"));
    }
    void cleanup() {
        settle(50);
        QCOMPARE(warnings, QStringList());
    }

    void sidebar() {
        Window w;
        w.show();
        auto s = glassy();
        QVERIFY(s);
        const QRect side = w.sidebar();
        QCOMPARE(s->glass.size(), 1);
        const auto card = s->glass[0];
        QVERIFY(card[0] != 0);
        QCOMPARE(rectOf(card), side);
        QCOMPARE(card[5], 0);
        QCOMPARE(card[6], 4 * 256);
        QCOMPARE(card[7], 2);
        QCOMPARE(s->requests.first().phase, uint32_t(Prepare));
        QCOMPARE(count(*s, Prepare), 1);
        // the glass, and what stands on it
        QVERIFY(w.free().isValid());
        QCOMPARE(alpha(s->image, w.free().center()), 0);
        const QRect row = w.list->visualItemRect(w.list->item(1)).translated(w.list->viewport()->mapTo(&w, QPoint()));
        QCOMPARE(s->image.pixelColor(row.center().x() + 40, row.top() + 3), w.list->palette().color(QPalette::Highlight));
        // nothing else
        for (const QRect& r : QRegion(w.rect()) - side)
            QVERIFY(opaque(s->image, r));
        QCOMPARE(s->opaque, QRegion(w.rect()) - side);
        QCOMPARE(s->naked, 0);

        // the splitter
        for (int width : {180, 220, 260}) {
            w.resizeDocks({w.places}, {width}, Qt::Horizontal);
            settle();
            s = mock->window();
            QCOMPARE(w.places->width(), width);
            QCOMPARE(rectOf(s->glass[0]), w.sidebar());
            QCOMPARE(s->glass[0][0], card[0]);
        }
        w.resize(800, 520);
        settle();
        s = mock->window();
        QCOMPARE(rectOf(s->glass[0]), w.sidebar());
        QCOMPARE(s->requests.last().size, w.size());
        QCOMPARE(count(*s, Prepare), 1);

        // the other side, and one that is no sidebar
        w.addDockWidget(Qt::RightDockWidgetArea, w.places);
        settle();
        QCOMPARE(rectOf(mock->window()->glass[0]), w.sidebar());
        QVERIFY(w.sidebar().x() > 400);
        w.addDockWidget(Qt::BottomDockWidgetArea, w.places);
        settle();
        QVERIFY(mock->window()->glass.isEmpty());
        QVERIFY(opaque(mock->window()->image));
        w.addDockWidget(Qt::LeftDockWidgetArea, w.places);
        QVERIFY(glassy());

        // F9
        w.places->hide();
        settle();
        s = mock->window();
        QCOMPARE(s->requests.last().phase, uint32_t(Clear));
        QVERIFY(s->requests.last().cards.isEmpty());
        QVERIFY(s->glass.isEmpty());
        QVERIFY(opaque(s->image));
        QCOMPARE(s->opaque, QRegion(w.rect()));
        w.places->show();
        QVERIFY(glassy());

        // on its own
        w.places->setFloating(true);
        settle();
        QTRY_VERIFY(opaque(mock->last(false)->image));
        w.places->setFloating(false);
        s = glassy();
        QVERIFY(s);
        QCOMPARE(s->naked, 0);
    }

    void twoSidebars() {
        Window w;
        auto* info = new QDockWidget("Information", &w);
        info->setWidget(new QLabel("photo.jpg"));
        w.addDockWidget(Qt::RightDockWidgetArea, info);
        w.show();
        auto s = glassy();
        QVERIFY(s);
        QCOMPARE(s->glass.size(), 2);
        QVERIFY(s->glass[0][0] != s->glass[1][0]);
        QCOMPARE(rectOf(s->glass[1]), info->geometry());
        info->hide();
        settle();
        s = mock->window();
        QCOMPARE(s->glass.size(), 1);
        QCOMPARE(rectOf(s->glass[0]), w.sidebar());
        QCOMPARE(s->naked, 0);
    }

    void ink() {
        Window w;
        w.show();
        QVERIFY(glassy());
        QPalette dark(QColor(40, 40, 44), QColor(24, 24, 27));
        qApp->setPalette(dark);
        settle();
        QCOMPARE(mock->window()->glass[0][7], 1);
        qApp->setPalette(QPalette(QColor(244, 244, 245), QColor(250, 250, 250)));
        settle();
        QCOMPARE(mock->window()->glass[0][7], 2);
        QCOMPARE(mock->window()->naked, 0);
    }

    void still() {
        Window w;
        w.show();
        auto s = glassy();
        QVERIFY(s);
        settle(700); // the cursor of a text field has nothing to do with it
        int commits = mock->window()->commits, all = mock->requests();
        settle(1000);
        QCOMPARE(mock->window()->commits, commits);
        QCOMPARE(mock->requests(), all);
        const auto before = mock->window()->requests.size();
        for (int i = 0; i < 10; ++i) {
            i % 2 ? w.list->setCurrentRow(i % 4) : w.files->setCurrentRow(i % 3);
            w.places->update();
            settle(30);
        }
        s = mock->window();
        QVERIFY(s->commits > commits);
        QCOMPARE(s->requests.size(), before);
        QCOMPARE(s->naked, 0);
    }

    void menu() {
        Window w;
        w.show();
        QVERIFY(glassy());
        Menu m(&w);
        for (int round = 0; round < 2; ++round) {
            m.popup(w.mapToGlobal(QPoint(300, 100)));
            QTRY_VERIFY(mock->popup() && !mock->popup()->glass.isEmpty());
            settle();
            auto s = mock->popup();
            QCOMPARE(s->glass.size(), 1);
            const auto card = s->glass[0];
            QCOMPARE(rectOf(card), m.rect());
            QCOMPARE(card[5], 12 * 256);
            QCOMPARE(card[6], 4 * 256);
            QCOMPARE(card[7], 2);
            QVERIFY(s->opaque.isEmpty());
            QCOMPARE(alpha(s->image, {0, 0}), 0);
            QCOMPARE(alpha(s->image, {m.width() / 2, 0}), 0);
            if (s->opaqueFirst)
                qInfo("%d opaque frames before the glass", s->opaqueFirst);
            // a highlight that stays out of the corners
            m.setActiveAction(m.actions().first());
            settle();
            s = mock->popup();
            const QRect row = m.actionGeometry(m.actions().first());
            QCOMPARE(s->image.pixelColor(row.right() - 20, row.top() + 3), m.palette().color(QPalette::Highlight));
            QCOMPARE(alpha(s->image, row.topLeft()), 0);
            QCOMPARE(alpha(s->image, row.topRight()), 0);
            QCOMPARE(count(*s, Activate), count(*s, Prepare)); // hovering sends nothing
            m.close();
            settle();
            QVERIFY(!mock->popup());
            s = mock->last(true);
            QCOMPARE(s->requests.last().phase, uint32_t(Clear));
            QVERIFY(s->glass.isEmpty());
            QCOMPARE(s->naked, 0);
        }
    }

    void submenu() {
        Window w;
        w.show();
        QVERIFY(glassy());
        Menu m(&w);
        m.popup(w.mapToGlobal(QPoint(100, 100)));
        QTRY_VERIFY(mock->popup() && !mock->popup()->glass.isEmpty());
        m.setActiveAction(m.actions().last());
        QTest::keyClick(&m, Qt::Key_Right);
        auto* sub = m.actions().last()->menu();
        QTRY_VERIFY(sub->isVisible());
        QTRY_VERIFY(mock->popup() && !mock->popup()->glass.isEmpty() && rectOf(mock->popup()->glass[0]) == sub->rect());
        m.close();
    }

    // Too early is not a refusal.
    void onlyWhenMapped() {
        mock->set([] { mock->onlyMapped = true; });
        Window w;
        w.show();
        auto s = glassy();
        QVERIFY(s);
        QCOMPARE(count(*s, Prepare), 2);
        QCOMPARE(s->naked, 0);
    }

    void refused_data() {
        QTest::addColumn<uint32_t>("reason");
        QTest::newRow("unavailable") << uint32_t(Unavailable);
        QTest::newRow("over budget") << uint32_t(OverBudget);
        QTest::newRow("invalid") << uint32_t(Invalid);
    }
    // To the pixel what Fusion draws, and not asked for again and again.
    void refused() {
        QFETCH(uint32_t, reason);
        const auto picture = [&](bool popup) {
            Window w;
            w.show();
            settle();
            Menu m(&w);
            if (popup) {
                m.popup(w.mapToGlobal(QPoint(300, 100)));
                settle();
                m.setActiveAction(m.actions().first());
            }
            settle(200);
            return *(popup ? mock->popup() : mock->window());
        };
        mock->set([&] { mock->rejectPrepare = reason; });
        const auto window = picture(false), menu = picture(true);
        for (const auto& s : {window, menu}) {
            QVERIFY(opaque(s.image));
            QCOMPARE(s.opaque, QRegion(s.image.rect()));
            QVERIFY(count(s, Prepare) >= 1 && count(s, Prepare) <= 2);
            QCOMPARE(count(s, Activate), 0);
        }
        qApp->setStyle("fusion");
        const auto fusionWindow = picture(false), fusionMenu = picture(true);
        qApp->setStyle("lumen-glass");
        QVERIFY(fusionWindow.requests.isEmpty() && fusionMenu.requests.isEmpty());
        QCOMPARE(window.image, fusionWindow.image);
        QCOMPARE(menu.image, fusionMenu.image);
    }

    void refusedLate() {
        mock->set([] { mock->rejectActivate = OverBudget; });
        Window w;
        w.show();
        QTRY_VERIFY(mock->window() && count(*mock->window(), Activate) == 1);
        settle(300);
        const auto s = mock->window();
        QVERIFY(opaque(s->image));
        QCOMPARE(s->opaque, QRegion(w.rect()));
        QCOMPARE(count(*s, Activate), 1);
        // The refused frame, and what was on its way before the answer came: the
        // protocol cannot tell any earlier.
        QVERIFY(s->naked <= 2);
    }

    void revoked() {
        Window w;
        w.show();
        QVERIFY(glassy());
        mock->revoke(OverBudget);
        settle(300);
        auto s = mock->window();
        QVERIFY(opaque(s->image));
        QCOMPARE(s->opaque, QRegion(w.rect()));
        QCOMPARE(s->requests.last().phase, uint32_t(Activate)); // nothing left to clear
        w.hide();
        w.show();
        QVERIFY(glassy());
    }

    void managerComesAndGoes() {
        Window w;
        w.show();
        QVERIFY(glassy());
        mock->removeManager();
        settle(300);
        QVERIFY(opaque(mock->window()->image));
        QCOMPARE(mock->window()->opaque, QRegion(w.rect()));
        mock->addManager();
        const auto s = glassy();
        QVERIFY(s);
        QCOMPARE(alpha(s->image, w.free().center()), 0);
    }

    void fullscreen() {
        Window w;
        w.show();
        QVERIFY(glassy());
        const QSize size = w.size();
        mock->configure({1000, 700}, true);
        QTRY_VERIFY(w.isFullScreen());
        settle();
        QVERIFY(mock->window()->glass.isEmpty());
        QVERIFY(opaque(mock->window()->image));
        mock->configure(size, false);
        QTRY_VERIFY(!w.isFullScreen());
        const auto s = glassy();
        QVERIFY(s);
        QCOMPARE(rectOf(s->glass[0]), w.sidebar());
        QCOMPARE(s->naked, 0);
    }

    void leftAlone() {
        const auto untouched = [](QWidget& w, bool alphaChannel) {
            w.show();
            settle(250);
            const auto s = mock->window();
            w.hide();
            return s && s->requests.isEmpty() && s->hadAlphaChannel == alphaChannel;
        };
        QMainWindow plain; // no sidebar
        plain.setCentralWidget(new QLabel("plain"));
        QVERIFY(untouched(plain, false));
        QDialog dialog;
        dialog.resize(200, 100);
        QVERIFY(untouched(dialog, false));
        Window own; // its transparency is its own business
        own.setAttribute(Qt::WA_TranslucentBackground);
        own.setAttribute(Qt::WA_NoSystemBackground, false);
        QVERIFY(untouched(own, true));
        Window quick;
        quick.setCentralWidget(new QQuickWidget);
        quick.show();
        settle(250);
        QVERIFY(mock->window()->glass.isEmpty());
        QVERIFY(opaque(mock->window()->image));
    }

    void picture() {
        Window w;
        w.show();
        QVERIFY(glassy());
        QVERIFY(opaque(w.grab().toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied)));
        Menu m(&w);
        m.popup(w.mapToGlobal(QPoint(300, 100)));
        QTRY_VERIFY(mock->popup() && !mock->popup()->glass.isEmpty());
        QVERIFY(opaque(m.grab().toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied)));
    }

    void otherStyle() {
        Window w;
        w.show();
        QVERIFY(glassy());
        qApp->setStyle("fusion");
        settle(300);
        auto s = mock->window();
        QVERIFY(s->glass.isEmpty());
        QVERIFY(opaque(s->image));
        QCOMPARE(s->opaque, QRegion(w.rect()));
        QCOMPARE(s->naked, 0);
        qApp->setStyle("lumen-glass");
        QVERIFY(!w.testAttribute(Qt::WA_TranslucentBackground));
    }
};

// With decorations or a scale factor of Qt's own, surface and window coordinates differ.
class PlaceTest : public QObject {
    Q_OBJECT
private Q_SLOTS:
    void place() {
        asApplication();
        Window w;
        w.show();
        QTRY_VERIFY(mock->window() && !mock->window()->glass.isEmpty());
        settle();
        for (int step = 0; step < 2; ++step) {
            const auto s = mock->window();
            const int scale = mode == "scaled" ? 2 : 1;
            const QPoint offset = mode == "scaled" ? QPoint() : QPoint(w.windowHandle()->frameMargins().left(), w.windowHandle()->frameMargins().top());
            QVERIFY(mode == "scaled" || offset.y() > 0);
            const QRect side(w.sidebar().topLeft() * scale + offset, w.sidebar().size() * scale);
            QCOMPARE(rectOf(s->glass[0]), side);
            QCOMPARE(alpha(s->image, w.free().center() * scale + offset), 0);
            QVERIFY(opaque(s->image, QRect(side.topRight() + QPoint(1, 0), QSize(300 * scale, side.height()))));
            QCOMPARE(s->opaque, QRegion(QRect(offset, w.size() * scale)) - side);
            QCOMPARE(s->requests.last().size, s->image.size());
            w.resize(640, 420);
            settle();
        }
        w.places->hide();
        settle();
        QVERIFY(mock->window()->glass.isEmpty());
        QCOMPARE(warnings, QStringList());
    }
};

class MissingTest : public QObject {
    Q_OBJECT
private Q_SLOTS:
    void nothingHappens() {
        asApplication();
        Window w;
        w.show();
        Menu m(&w);
        QTRY_VERIFY(mock->window());
        settle();
        m.popup(w.mapToGlobal(QPoint(300, 100)));
        QTRY_VERIFY(mock->popup());
        settle();
        for (const auto& s : {*mock->window(), *mock->popup()}) {
            QVERIFY(!s.hadAlphaChannel);
            QCOMPARE(s.opaque, QRegion(s.image.rect()));
        }
        QCOMPARE(warnings, QStringList());
    }
};

// No Wayland at all.
class ElsewhereTest : public QObject {
    Q_OBJECT
private Q_SLOTS:
    void isFusion() {
        QImage pictures[2][2];
        for (int i = 0; i < 2; ++i) {
            qApp->setStyle(i ? "fusion" : "lumen-glass");
            Window w;
            w.show();
            Menu m(&w);
            m.popup({300, 100});
            m.setActiveAction(m.actions().first());
            settle();
            pictures[i][0] = w.grab().toImage();
            pictures[i][1] = m.grab().toImage();
            QVERIFY(!w.windowHandle()->requestedFormat().hasAlpha());
        }
        QCOMPARE(pictures[0][0], pictures[1][0]);
        QCOMPARE(pictures[0][1], pictures[1][1]);
        QCOMPARE(warnings, QStringList());
    }
};

int main(int argc, char** argv) {
    mode = argc > 1 ? argv[1] : "glass";
    QTemporaryDir runtime;
    qputenv("XDG_RUNTIME_DIR", runtime.path().toUtf8());
    for (const char* name : {"QT_QPA_PLATFORMTHEME", "QT_IM_MODULE", "QT_IM_MODULES", "QT_STYLE_OVERRIDE", "QT_SCALE_FACTOR", "DISPLAY", "WAYLAND_SOCKET"})
        qunsetenv(name);
    qputenv("QT_QPA_PLATFORM", mode == "elsewhere" ? "offscreen" : "wayland");
    qputenv("QT_WAYLAND_DECORATION", "bradient");
    if (mode == "scaled")
        qputenv("QT_SCALE_FACTOR", "2");
    Mock compositor(mode != "missing", mode != "decorated");
    mock = &compositor;
    int result = 1;
    {
        QApplication::setDesktopSettingsAware(false);
        QApplication app(argc, argv);
        static QtMessageHandler before;
        before = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext& context, const QString& text) {
            if (type != QtDebugMsg && type != QtInfoMsg)
                warnings.append(text);
            before(type, context, text);
        });
        if (!QApplication::setStyle("lumen-glass"))
            qFatal("no plugin");
        app.setPalette(app.style()->standardPalette());
        argc > 1 ? (argv[1] = argv[0], ++argv, --argc) : 0;
        std::unique_ptr<QObject> test;
        if (mode == "glass")
            test = std::make_unique<GlassTest>();
        else if (mode == "missing")
            test = std::make_unique<MissingTest>();
        else if (mode == "elsewhere")
            test = std::make_unique<ElsewhereTest>();
        else
            test = std::make_unique<PlaceTest>();
        result = QTest::qExec(test.get(), argc, argv);
    }
    return result;
}

#include "glass_test.moc"
