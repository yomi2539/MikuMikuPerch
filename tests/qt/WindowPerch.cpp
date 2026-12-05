// SPDX-License-Identifier: GPL-3.0-only
#include "Character.hpp"
#include "DesktopPet.hpp"
#include "pmx/OriginalModel.hpp"
#include <QAction>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <dwmapi.h>
#include <windows.h>
#endif
#ifdef Q_OS_LINUX
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDBusVirtualObject>
#include <QJsonArray>
#include <QJsonDocument>
#endif
#include <QApplication>
#include <QCursor>
#include <QElapsedTimer>
#include <QFile>
#include <QMenu>
#include <QMouseEvent>
#include <QProcess>
#include <QScopeGuard>
#include <QScreen>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QThread>
#include <QTimer>
#include <QWindow>
#include <cstdio>
#include <stdexcept>

namespace
{
// Observe what the real, still-running PMX backend receives while riding and falling.
class MotionObservation final : public mmp::OriginalModelBackend
{
    std::shared_ptr<mmp::OriginalModelBackend> backend;

  public:
    explicit MotionObservation(std::shared_ptr<mmp::OriginalModelBackend> actual)
        : backend(std::move(actual))
    {
    }
    bool rodeDownAndRight = false, fell = false;
    void setRootMotion(mmp::Vec3 velocity, mmp::Vec3 acceleration) override
    {
        rodeDownAndRight |= velocity.x > .01f && velocity.y < -.01f;
        fell |= acceleration.y == -98.f;
        backend->setRootMotion(velocity, acceleration);
    }
    void setGround(bool enabled, float height) override
    {
        backend->setGround(enabled, height);
    }
    void setFilter(int strength) override
    {
        backend->setFilter(strength);
    }
    void setPhysicsQuality(int fps, int iterations) override
    {
        backend->setPhysicsQuality(fps, iterations);
    }
    void resetPhysics() override
    {
        backend->resetPhysics();
    }
    void evaluate(mmp::Scene &scene, const mmp::RigPose &pose, double t, bool physics) override
    {
        backend->evaluate(scene, pose, t, physics);
    }
};
void require(bool condition, const char *reason)
{
    if (!condition)
        throw std::runtime_error(reason);
}
void waitFor(const std::function<bool()> &check, const char *reason, int timeout = 5000)
{
    QElapsedTimer clock;
    clock.start();
    while (clock.elapsed() < timeout)
    {
        QApplication::processEvents(QEventLoop::AllEvents, 25);
        if (check())
            return;
        QThread::msleep(10);
    }
    throw std::runtime_error(reason);
}
void writeFile(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    require(file.open(QFile::WriteOnly | QFile::Truncate), "cannot write test message");
    require(file.write(bytes) == bytes.size(), "incomplete test message");
}
QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QFile::ReadOnly) ? file.readAll() : QByteArray{};
}

#ifdef Q_OS_LINUX
// Keep native window placement and compositor confirmation independent of the pet.
class NativeTarget final : public QDBusVirtualObject
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    QDBusInterface manager{"org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting", bus};
    QString name;
    QRect desired;
    unsigned generation = 0;

  public:
    QRect actual;
    explicit NativeTarget(const QString &folder)
    {
        const auto pid = QCoreApplication::applicationPid();
        name = QString("perch_fixture_%1").arg(pid);
        require(bus.registerVirtualObject("/target", this),
                "cannot register compositor fixture receiver");
        const auto script = folder + "/target.js";
        const auto js = QStringLiteral(R"JS(
            const timer=new QTimer();let busy=false,last=-1,checkedAt=0;
            timer.timeout.connect(()=>{
                if(Date.now()-checkedAt>5000){checkedAt=Date.now();callDBus("org.freedesktop.DBus","/org/freedesktop/DBus","org.freedesktop.DBus","NameHasOwner","%2",owner=>{
                    if(!owner){timer.stop();callDBus("org.kde.KWin","/Scripting","org.kde.kwin.Scripting","unloadScript","perch_fixture_%1");}
                });}
                if(busy)return;
                const w=workspace.windowList().find(w=>w.pid===%1 && (w.captionNormal==="Perch integration target %1" || w.caption==="Perch integration target %1"));
                if(!w)return;
                const f=w.frameGeometry;busy=true;
                callDBus("%2","/target","org.perch.Fixture","sync",JSON.stringify([f.x,f.y,f.width,f.height]),text=>{
                    busy=false;
                    const a=JSON.parse(text);
                    if(a.length===0 || (a[4]===last && f.x===a[0] && f.y===a[1] && f.width===a[2] && f.height===a[3]))return;
                    w.minimized=false;
                    w.frameGeometry={x:a[0],y:a[1],width:a[2],height:a[3]};
                    workspace.activeWindow=w;
                    const g=w.frameGeometry;
                    if(g.x===a[0] && g.y===a[1] && g.width===a[2] && g.height===a[3])last=a[4];
                });
            });
            timer.start(50);
        )JS")
                            .arg(pid)
                            .arg(bus.baseService());
        writeFile(script, js.toUtf8());
        const QDBusReply<int> id = manager.call("loadScript", script, name);
        require(id.isValid() && id.value() >= 0, "cannot load KWin fixture script");
        QDBusInterface instance("org.kde.KWin", QString("/Scripting/Script%1").arg(id.value()),
                                "org.kde.kwin.Script", bus);
        const QDBusReply<void> started = instance.call("run");
        require(started.isValid(), "KWin did not run native target fixture");
    }
    ~NativeTarget() override
    {
        manager.call("unloadScript", name);
        bus.unregisterObject("/target");
    }
    QString introspect(const QString &) const override
    {
        return QStringLiteral(
            R"XML(<interface name="org.perch.Fixture"><method name="sync"><arg type="s" direction="in"/><arg type="s" direction="out"/></method></interface>)XML");
    }
    bool handleMessage(const QDBusMessage &message, const QDBusConnection &connection) override
    {
        if (message.member() != "sync" || message.arguments().size() != 1)
            return false;
        const auto a =
            QJsonDocument::fromJson(message.arguments().front().toString().toUtf8()).array();
        if (a.size() >= 4)
            actual = {a[0].toInt(), a[1].toInt(), a[2].toInt(), a[3].toInt()};
        QJsonArray request;
        if (desired.isValid())
            request = {desired.x(), desired.y(), desired.width(), desired.height(),
                       int(generation)};
        connection.send(message.createReply(
            QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact))));
        return true;
    }
    void position(const QRect &frame)
    {
        desired = frame;
        ++generation;
    }
};
#endif
QRect initialFrame(const QRect &area)
{
    return {area.x() + std::min(220, area.width() / 5),
            area.y() + std::min(350, area.height() * 2 / 5), std::min(450, area.width() / 2),
            std::min(210, area.height() / 3)};
}
QRect movedFrame(const QRect &initial)
{
    return initial.adjusted(initial.width() * 8 / 45, initial.height() * 3 / 14,
                            -initial.width() * 2 / 45, -initial.height() / 14);
}
QRect actualTargetFrame(QWidget &window, const QRect &placed)
{
#ifdef Q_OS_WIN
    // Measure from the target's client origin. This is independent of the pet's
    // monitor enumeration and includes DWM's visible frame on scaled displays.
    const auto hwnd = reinterpret_cast<HWND>(window.winId());
    RECT frame{};
    if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof(frame))) ||
        IsRectEmpty(&frame))
        GetWindowRect(hwnd, &frame);
    POINT client{};
    if (!IsRectEmpty(&frame) && ClientToScreen(hwnd, &client))
    {
        const auto origin = window.mapToGlobal(QPoint(0, 0));
        const auto dpr = window.devicePixelRatioF();
        return {origin.x() + qRound((frame.left - client.x) / dpr),
                origin.y() + qRound((frame.top - client.y) / dpr),
                qRound((frame.right - frame.left) / dpr), qRound((frame.bottom - frame.top) / dpr)};
    }
#endif
    return QGuiApplication::platformName().startsWith("wayland") ? placed : window.frameGeometry();
}
QRect reportedFrame(const QString &folder)
{
    const auto values = readFile(folder + "/frame").split(' ');
    if (values.size() != 4)
        return {};
    return {values[0].toInt(), values[1].toInt(), values[2].toInt(), values[3].toInt()};
}
// A separate process is important: the pet excludes all its own dialogs and windows.
int runTarget(QApplication &app, const QString &folder)
{
    QWidget target;
    target.setWindowTitle(QStringLiteral("Perch integration target %1").arg(app.applicationPid()));
    target.setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
#ifdef Q_OS_WIN
    // CI may have a foreground console which cannot grant keyboard focus. Keep the
    // actual external test target visible above that console even in that case.
    target.setWindowFlag(Qt::WindowStaysOnTopHint);
#endif
    QRect initial = initialFrame(app.primaryScreen()->availableGeometry());
    if (qEnvironmentVariableIsSet("PERCH_TEST_LOW_CENTER"))
    {
        const int center = qEnvironmentVariableIntValue("PERCH_TEST_LOW_CENTER");
        initial =
            QRect(center - 150, app.primaryScreen()->availableGeometry().bottom() - 121, 300, 120);
    }
    target.setGeometry(initial);
    target.show();
    target.raise();
    target.activateWindow();
    QWidget overlay(&target, Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
                                 Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput);
    overlay.setAttribute(Qt::WA_ShowWithoutActivating);
    QTimer poll;
    QByteArray last, reportedStage;
    QRect lastReported;
    bool placed = false;
    auto requested = initial;
#ifdef Q_OS_LINUX
    std::unique_ptr<NativeTarget> native;
    if (app.platformName().startsWith("wayland"))
        native = std::make_unique<NativeTarget>(folder);
#endif
    auto position = [&](const QRect &g) {
        requested = g;
#ifdef Q_OS_LINUX
        if (native)
        {
            // A Wayland client requests its exact fixture size through size hints;
            // the compositor still supplies the actual frame used by the assertions.
            target.setFixedSize(g.size());
            native->position(g);
            return;
        }
#endif
        target.setGeometry(g);
    };
    QObject::connect(&poll, &QTimer::timeout, [&] {
        if (!placed && target.windowHandle()->isExposed())
        {
            position(initial);
            target.raise();
            target.activateWindow();
#ifdef Q_OS_WIN
            SetForegroundWindow(reinterpret_cast<HWND>(target.winId()));
            writeFile(folder + "/hwnd", QByteArray::number(quintptr(target.winId())));
#endif
            placed = true;
        }
        const auto cmd = readFile(folder + "/command");
        if (!cmd.isEmpty() && cmd != last)
        {
            last = cmd;
#ifdef Q_OS_LINUX
            if (native && (cmd == "fullscreen" || cmd == "minimize" || cmd == "close"))
                native->position({});
#endif
            if (cmd == "fullscreen")
            {
                target.showFullScreen();
                target.raise();
                target.activateWindow();
            }
            if (cmd == "windowed")
            {
                target.showNormal();
                position(movedFrame(initial));
                target.activateWindow();
            }
            if (cmd == "overlay")
            {
                overlay.setGeometry(target.screen()->geometry());
                overlay.show();
            }
            if (cmd == "no-overlay")
                overlay.hide();
            if (cmd == "move")
                position(movedFrame(initial));
            if (cmd == "minimize")
            {
                target.showMinimized();
                // Bare Xvfb has no window manager to unmap iconic windows.
                if (app.platformName() == "xcb")
                    QTimer::singleShot(350, &target, [&target] {
                        if (target.isMinimized() && target.windowHandle()->isExposed())
                            target.hide();
                    });
            }
            if (cmd == "restore")
            {
                target.showNormal();
                position(movedFrame(initial));
                target.activateWindow();
            }
            if (cmd == "close")
                target.close();
        }
        if (placed && target.isVisible() && (last == "move" || target.windowHandle()->isExposed()))
        {
            auto g = actualTargetFrame(target, requested);
#ifdef Q_OS_LINUX
            if (native)
            {
                g = native->actual;
                if (!g.isValid() ||
                    ((last.isEmpty() || last == "move" || last == "restore") && g != requested))
                    return;
            }
#endif
            if (g != lastReported || reportedStage != last)
            {
                qInfo() << "external test target" << app.platformName() << last << g << "requested"
                        << requested;
                lastReported = g;
                reportedStage = last;
            }
            writeFile(folder + "/frame",
                      QByteArray::number(g.x()) + " " + QByteArray::number(g.y()) + " " +
                          QByteArray::number(g.width()) + " " + QByteArray::number(g.height()));
            writeFile(folder + "/visible", last.isEmpty() ? QByteArray("ready") : last);
        }
    });
    poll.start(35);
    return app.exec();
}
} // namespace

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    try
    {
        const auto args = app.arguments();
        if (args.size() == 3 && args[1] == "--target")
            return runTarget(app, args[2]);
        require(args.size() == 3, "usage: window-perch-test PROFILE SHADERS");
        QTemporaryDir temp;
        require(temp.isValid(), "cannot create temporary directory");
        const std::filesystem::path path(args[1].toStdU16String());
        auto character = std::shared_ptr<mmp::Character>(
            mmp::qtapp::openOriginalModel(path));
        std::shared_ptr<MotionObservation> observed;
        if (auto state = character->CurrentState(); state->original)
        {
            observed = std::make_shared<MotionObservation>(state->original);
            state->original = observed;
        }
        mmp::qtapp::DesktopPet pet(character, args[2].toStdU16String(), [] {});
        pet.show();
        // CI desktops can already be idle for a long time; keep the mascot awake
        // so automatic perching is not blocked by dozing.
        pet.setPetOptions(pet.height(), 60,
                          pet.windowFlags().testFlag(Qt::WindowStaysOnTopHint),
                          character->PhysicsEnabled(), true, true, true, true);
        auto *sit = pet.findChild<QAction *>("sitOnWindow");
        auto *hang = pet.findChild<QAction *>("hangOnWindow");
        require(sit && hang, "pet menu lacks actions to sit and hang on an external window");
        auto *automatic = pet.findChild<QAction *>("petAutoPerch");
        require(automatic && automatic->isChecked(), "automatic window perching is off at startup");
        auto *walk = pet.findChild<QAction *>("petAutoWalk");
        walk->setChecked(false);
        QProcess target;
        QStringList childArgs{"--target", temp.path()};
        const auto platform = qEnvironmentVariable("PERCH_TEST_TARGET_PLATFORM");
        if (!platform.isEmpty())
            childArgs << "-platform" << platform;
        target.setProcessChannelMode(QProcess::ForwardedChannels);
        target.start(app.applicationFilePath(), childArgs);
        require(target.waitForStarted(), "target window did not start");
#ifdef Q_OS_WIN
        AllowSetForegroundWindow(DWORD(target.processId()));
#endif
        waitFor([&] { return readFile(temp.filePath("visible")) == "ready"; },
                "target not visible");
        const QRect area = app.primaryScreen()->availableGeometry();
        QRect initial;
        waitFor(
            [&] {
                initial = reportedFrame(temp.path());
                return initial.isValid();
            },
            "external window has no visible frame");
        QRect moved;
        const int floor = area.bottom() + 1 - pet.height();
        auto isTarget = [&] {
#ifdef Q_OS_WIN
            return pet.onWindow() &&
                   pet.supportWindowId().toLatin1() == readFile(temp.filePath("hwnd"));
#else
            return pet.onWindow();
#endif
        };
#ifdef Q_OS_WIN
        {
            auto probe = mmp::qtapp::WindowSurfaces::create();
            const auto id = readFile(temp.filePath("hwnd"));
            const auto hwnd = reinterpret_cast<HWND>(quintptr(id.toULongLong()));
            RECT native{};
            GetWindowRect(hwnd, &native);
            qInfo() << "external HWND" << id << "visible" << IsWindowVisible(hwnd) << "iconic"
                    << IsIconic(hwnd) << "style" << Qt::hex << GetWindowLongPtrW(hwnd, GWL_EXSTYLE)
                    << Qt::dec << "foreground" << quintptr(GetForegroundWindow()) << "native frame"
                    << native.left << native.top << native.right << native.bottom << "available"
                    << area;
            for (auto *screen : app.screens())
                qInfo() << "Qt output" << screen->name() << screen->geometry()
                        << screen->devicePixelRatio();
            for (const auto &w : probe->snapshot())
                qInfo() << "eligible frame" << w.id << w.frame << w.active;
        }
#endif
        const bool travelProof = qEnvironmentVariableIsSet("PERCH_TEST_TRAVEL_PROOF");
        auto opaque = [](const QImage &input) {
            const auto image = input.convertToFormat(QImage::Format_ARGB32);
            int n = 0;
            for (int y = 0; y < image.height(); ++y)
            {
                const auto *r = reinterpret_cast<const QRgb *>(image.constScanLine(y));
                for (int x = 0; x < image.width(); ++x)
                    if (qAlpha(r[x]) >= 240)
                        ++n;
            }
            return n;
        };
        const int normal = travelProof ? opaque(pet.albumFrame()) : 0;
        bool shrank = false;
        waitFor(
            [&] {
                if (travelProof && !pet.onWindow() && opaque(pet.albumFrame()) < normal / 4)
                    shrank = true;
                const auto physical = pet.confirmedGeometry();
                const int anchor = qRound(
                    pet.height() * (pet.activity() == mmp::qtapp::PetActivity::Hang ? .24 : .60));
                return isTarget() && std::abs(physical.y() + anchor - initial.top()) <= 3 &&
                       physical.center().x() >= initial.left() &&
                       physical.center().x() <= initial.right();
            },
            "automatic perching did not reach target", 25000);
        if (travelProof)
            require(shrank, "long window trip did not shrink and reappear");
        sit->trigger();
        waitFor(
            [&] {
                const auto physical = pet.confirmedGeometry();
                return physical == pet.geometry() &&
                       pet.activity() == mmp::qtapp::PetActivity::Sit &&
                       std::abs(physical.y() + qRound(pet.height() * .60) - initial.top()) <= 3 &&
                       pet.inputRegion()
                           .translated(physical.topLeft())
                           .intersects(initial.adjusted(0, 3, 0, 0));
            },
            "sitting legs must extend in front of the window edge");
        if (travelProof && app.platformName() == "xcb")
        {
            const auto leg = pet.inputRegion()
                                 .translated(pet.confirmedGeometry().topLeft())
                                 .intersected(initial.adjusted(0, 2, 0, 0));
            require(!leg.isEmpty(), "no sitting leg to approach");
            const QPoint original = QCursor::pos(), start = pet.pos();
            const auto restore = qScopeGuard([&] { QCursor::setPos(original); });
            QCursor::setPos(leg.begin()->center());
            walk->setChecked(true);
            waitFor([&] { return pet.onWindow() && std::abs(pet.x() - start.x()) >= 4; },
                    "character did not step clear of the pointer");
            walk->setChecked(false);
            sit->trigger();
            waitFor(
                [&] {
                    return pet.activity() == mmp::qtapp::PetActivity::Sit &&
                           pet.confirmedGeometry() == pet.geometry();
                },
                "did not settle after the sidestep");
        }
        if (observed)
            observed->rodeDownAndRight = false;
        const auto before = pet.confirmedGeometry().topLeft();
        writeFile(temp.filePath("command"), "move");
        waitFor(
            [&] {
                moved = reportedFrame(temp.path());
                return readFile(temp.filePath("visible")) == "move" && moved.isValid() &&
                       moved.top() > initial.top() && moved.center().x() > initial.center().x() &&
                       moved.width() < initial.width();
            },
            "external target did not move and resize");
        waitFor(
            [&] {
                const auto physical = pet.confirmedGeometry();
                return physical == pet.geometry() && physical.x() != before.x() &&
                       std::abs(physical.y() - before.y() - (moved.y() - initial.y())) <= 3;
            },
            "pet did not ride the moving and resizing target");
        if (observed)
            waitFor([&] { return observed->rodeDownAndRight; },
                    "moving window did not deliver right/up host-axis inertia");
        hang->trigger();
        waitFor(
            [&] {
                const auto visible = pet.inputRegion().translated(pet.confirmedGeometry().topLeft());
                const QRect target = moved;
                const auto above = visible.intersected(target.translated(0, -target.height()));
                return !above.isEmpty() && above.boundingRect().bottom() >= target.top() - 3 &&
                       !visible.intersects(target);
            },
            "hanging body must be behind the window edge");
        automatic->setChecked(false);
        writeFile(temp.filePath("command"), "minimize");
        waitFor([&] { return pet.confirmedGeometry().y() == floor; },
                "pet did not fall when target was minimized");
        if (observed)
            require(observed->fell, "fall did not deliver the original gravity acceleration");
        writeFile(temp.filePath("command"), "restore");

        waitFor([&] { return readFile(temp.filePath("visible")) == "restore"; },
                "target failed to restore");

        // Drop by the cursor, as when a user holds the character by her head.
        const auto start = pet.rect().center();
        const QPoint release(moved.center().x(), moved.top() + 2);
        QMouseEvent press(QEvent::MouseButtonPress, start,
                          pet.confirmedGeometry().topLeft() + start, Qt::LeftButton, Qt::LeftButton,
                          Qt::NoModifier);
        QApplication::sendEvent(&pet, &press);
        QMouseEvent drag(QEvent::MouseMove, release - pet.confirmedGeometry().topLeft(), release,
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&pet, &drag);
        QMouseEvent drop(QEvent::MouseButtonRelease, release - pet.confirmedGeometry().topLeft(),
                         release, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(&pet, &drop);
        waitFor(
            [&] {
                return isTarget() &&
                       std::abs(pet.confirmedGeometry().y() + qRound(pet.height() * .60) -
                                moved.top()) <= 3 &&
                       pet.confirmedGeometry().x() + pet.width() / 2 == release.x();
            },
            "drag and release did not attach pet to external window");
        if (qEnvironmentVariableIsSet("PERCH_TEST_FULLSCREEN"))
        {
            writeFile(temp.filePath("command"), "fullscreen");
            waitFor([&] { return !pet.visibleOnDesktop(); },
                    "active fullscreen application did not hide pet");
            if (app.platformName().startsWith("wayland"))
            {
                const auto rendered = pet.grab().toImage().convertToFormat(QImage::Format_ARGB32);
                require(!pet.inputRegion().intersects(pet.rect()),
                        "suppressed native pet intercepted input");
                for (int y = 0; y < rendered.height(); ++y)
                    for (int x = 0; x < rendered.width(); ++x)
                        require(qAlpha(rendered.pixel(x, y)) == 0,
                                "suppressed native pet still painted visible pixels");
            }
            pet.setStayInFullScreen(true);
            waitFor([&] { return pet.visibleOnDesktop(); },
                    "StayInFullScreen did not keep pet visible");
            pet.setStayInFullScreen(false);
            waitFor([&] { return !pet.visibleOnDesktop(); },
                    "disabling StayInFullScreen did not restore suppression");
            writeFile(temp.filePath("command"), "windowed");
            waitFor([&] { return pet.visibleOnDesktop(); },
                    "pet did not reappear when fullscreen ended");
            writeFile(temp.filePath("command"), "overlay");
            waitFor([&] { return readFile(temp.filePath("visible")) == "overlay"; },
                    "overlay fixture not mapped");
            QElapsedTimer observation;
            observation.start();
            waitFor(
                [&] {
                    require(pet.visibleOnDesktop(),
                            "an inactive input-transparent overlay hid the pet");
                    return observation.elapsed() >= 1000;
                },
                "overlay observation timed out");
            writeFile(temp.filePath("command"), "no-overlay");
            std::puts("fullscreen passed: hide, stay visible override, restore, click-through "
                      "overlay excluded");
        }
        writeFile(temp.filePath("command"), "close");
        waitFor(
            [&] {
                return target.state() == QProcess::NotRunning &&
                       pet.confirmedGeometry().y() == floor;
            },
            "pet did not return to floor after target closed");
        if (travelProof)
        {
            QTemporaryDir low;
            auto env = QProcessEnvironment::systemEnvironment();
            env.insert("PERCH_TEST_LOW_CENTER",
                       QString::number(pet.confirmedGeometry().center().x()));
            target.setProcessEnvironment(env);
            target.start(app.applicationFilePath(), {"--target", low.path()});
            require(target.waitForStarted(), "low window failed to start");
            automatic->setChecked(true);
            bool airborne = false;
            waitFor(
                [&] {
                    airborne |= pet.activity() == mmp::qtapp::PetActivity::Jump;
                    return airborne && pet.onWindow();
                },
                "nearby low window did not use a jump", 14000);
            writeFile(low.filePath("command"), "close");
            waitFor([&] { return target.state() == QProcess::NotRunning; },
                    "low test window did not close");
            std::puts("travel passed: warp shrink and arrival, leg avoidance, ballistic hop");
        }
        std::puts("perching passed: automatic, sit, move/resize, hang, minimize, drag, close");
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
