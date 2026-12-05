// SPDX-License-Identifier: GPL-3.0-only
#include "WindowSurfaces.hpp"
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusInterface>
#include <QDBusObjectPath>
#include <QDBusReply>
#include <QDBusServiceWatcher>
#include <QDBusVariant>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegion>
#include <QScreen>
#include <QTemporaryFile>
#include <QThread>
#include <QUuid>
#include <QWindow>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <sys/uio.h>
#include <xcb/xcb.h>
#include <xcb/xcbext.h>

namespace
{
// Convert from one output's native geometry to the same output's Qt logical geometry.
// Origins are mapped separately so mixed scaling and negative monitor origins work.
QRect onScreen(const QRectF &frame, const QRectF &source, const QRect &screen)
{
    const qreal scaleX = screen.width() / source.width(),
                scaleY = screen.height() / source.height();
    return {screen.x() + qRound((frame.x() - source.x()) * scaleX),
            screen.y() + qRound((frame.y() - source.y()) * scaleY), qRound(frame.width() * scaleX),
            qRound(frame.height() * scaleY)};
}
template <class T> auto xReply(T *ptr)
{
    return std::unique_ptr<T, decltype(&std::free)>(ptr, std::free);
}
} // namespace
namespace mmp::qtapp
{
class KWinSurfaces final : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.mikumiku.perch.WindowSurfaces")
  public:
    bool ready = false;
    QList<WindowSurface> frames;

    bool loaded = false, topmost = true, dragging = false, suppressed = false;
    std::optional<QPoint> desired, cursor;
    std::optional<QRect> actual;

    explicit KWinSurfaces(const QString &nativeTitle)
    {
        if (!qEnvironmentVariable("XDG_CURRENT_DESKTOP")
                 .split(':')
                 .contains("KDE", Qt::CaseInsensitive) ||
            qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY") || !bus.isConnected())
            return;
        if (!bus.registerObject(path, this, QDBusConnection::ExportScriptableSlots))
            return;
        // KWin loads JavaScript by pathname. Keep a private temporary file for this instance only.
        QFile source(":/perch/WindowSurfacesKWin.js");
        if (!source.open(QFile::ReadOnly) || !script.open())
            return;
        QByteArray prefix =
            "const nativeTitle=" +
            QJsonDocument(QJsonArray{nativeTitle}).toJson(QJsonDocument::Compact) + "[0];\n" +
            "const petPid=" + QByteArray::number(QCoreApplication::applicationPid()) +
            ",busName='" + bus.baseService().toLatin1() + "',objectPath='" + path.toLatin1() +
            "',scriptName='" + name.toLatin1() + "';\n";
        if (script.write(prefix + source.readAll()) < 0 || !script.flush())
            return;
        script.close();
        auto *watch = new QDBusServiceWatcher("org.kde.KWin", bus,
                                              QDBusServiceWatcher::WatchForOwnerChange, this);
        connect(watch, &QDBusServiceWatcher::serviceOwnerChanged, this,
                [this](const QString &, const QString &, const QString &owner) {
                    ready = false;
                    loaded = false;
                    frames.clear();
                    actual.reset();
                    cursor.reset();
                    if (!owner.isEmpty())
                        start();
                });
        start();
    }
    ~KWinSurfaces() override
    {
        if (loaded)
        {
            QDBusInterface manager("org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting", bus);
            manager.setTimeout(1000);
            manager.call("unloadScript", name);
        }
        bus.unregisterObject(path);
    }
  public Q_SLOTS:
    Q_SCRIPTABLE QString placement(const QString &json)
    {
        const auto a = QJsonDocument::fromJson(json.toUtf8()).array();
        if (a.size() != 11)
            return {};
        QScreen *screen = nullptr;
        for (auto *candidate : QGuiApplication::screens())
            if (candidate->name() == a[4].toString())
                screen = candidate;
        if (!screen && QGuiApplication::screens().size() == 1)
            screen = QGuiApplication::primaryScreen();
        if (!screen)
            return {};
        const QRectF source(a[5].toDouble(), a[6].toDouble(), a[7].toDouble(), a[8].toDouble());
        if (!source.isValid())
            return {};
        const auto logical = screen->geometry();
        actual =
            onScreen(QRectF(a[0].toDouble(), a[1].toDouble(), a[2].toDouble(), a[3].toDouble()),
                     source, logical);
        cursor =
            onScreen(QRectF(a[9].toDouble(), a[10].toDouble(), 1, 1), source, logical).topLeft();
        if (!desired)
            return {};
        // Native Qt and KWin use compositor logical units. Account for an application's
        // explicit scale-factor override relative to the output containing the pet.
        const auto x = source.x() + (desired->x() - logical.x()) * source.width() / logical.width();
        const auto y =
            source.y() + (desired->y() - logical.y()) * source.height() / logical.height();
        return QString::fromUtf8(QJsonDocument(QJsonArray{x, y, topmost, dragging, suppressed})
                                     .toJson(QJsonDocument::Compact));
    }
    Q_SCRIPTABLE void updateFrames(const QString &json)
    {
        const auto records = QJsonDocument::fromJson(json.toUtf8());
        if (!records.isArray())
            return;
        frames.clear();
        for (const auto &value : records.array())
        {
            const auto data = value.toArray();
            if (data.size() != 12)
                continue;
            const QRectF frame(data[1].toDouble(), data[2].toDouble(), data[3].toDouble(),
                               data[4].toDouble());
            const QRectF output(data[7].toDouble(), data[8].toDouble(), data[9].toDouble(),
                                data[10].toDouble());
            if (!frame.isValid() || !output.isValid())
                continue;
            for (auto *screen : QGuiApplication::screens())
            {
                if (screen->name() == data[6].toString() || QGuiApplication::screens().size() == 1)
                {
                    frames.push_back({data[0].toString(),
                                      onScreen(frame, output, screen->geometry()), data[5].toBool(),
                                      data[11].toBool()});
                    break;
                }
            }
        }
        ready = true;
    }

  private:
    QDBusConnection bus = QDBusConnection::sessionBus();
    const QString name = "perch_" + QUuid::createUuid().toString(QUuid::Id128);
    const QString path = "/perch/" + name;
    QTemporaryFile script;
    void start()
    {
        QDBusInterface manager("org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting", bus);
        manager.setTimeout(1000);
        const QDBusReply<int> id = manager.call("loadScript", script.fileName(), name);
        if (!id.isValid() || id.value() < 0)
            return;
        loaded = true;
        QDBusInterface instance("org.kde.KWin", QString("/Scripting/Script%1").arg(id.value()),
                                "org.kde.kwin.Script", bus);
        // Confirm startup before the temporary interface is destroyed. KWin sends its
        // frame and placement notifications asynchronously after evaluating the script.
        instance.setTimeout(3000);
        const QDBusReply<void> started = instance.call("run");
        if (!started.isValid())
        {
            manager.call("unloadScript", name);
            loaded = false;
        }
    }
};

class LinuxSurfaces final : public WindowSurfaces
{
    KWinSurfaces kwin;
    xcb_connection_t *xcb = nullptr;
    xcb_window_t root = XCB_WINDOW_NONE;
    QHash<QByteArray, xcb_atom_t> atoms;
    QString loginSession;
    bool checkedSession = false;
    int x11IdleSeconds() const
    {
        // XScreenSaverQueryInfo's fixed wire format (X11 MIT-SCREEN-SAVER 1.1).
        static xcb_extension_t saver{"MIT-SCREEN-SAVER", 0};
        if (!root)
            return -1;
        const auto *extension = xcb_get_extension_data(xcb, &saver);
        if (!extension || !extension->present)
            return -1;
        struct Request
        {
            uint8_t major, minor;
            uint16_t length;
            uint32_t drawable;
        } data{0, 0, 0, root};
        static const xcb_protocol_request_t request{2, &saver, 1, 0};
        iovec parts[4]{};
        parts[2] = {&data, sizeof(data)};
        const auto serial = xcb_send_request(xcb, XCB_REQUEST_CHECKED, parts + 2, &request);
        const auto reply =
            xReply(static_cast<uint32_t *>(xcb_wait_for_reply(xcb, serial, nullptr)));
        return reply ? int(reply.get()[4] / 1000) : -1;
    }

    xcb_atom_t atom(const char *name)
    {
        if (const auto it = atoms.constFind(name); it != atoms.cend())
            return it.value();
        const auto reply = xReply(
            xcb_intern_atom_reply(xcb, xcb_intern_atom(xcb, 0, std::strlen(name), name), nullptr));
        return atoms.insert(name, reply ? reply->atom : xcb_atom_t(XCB_ATOM_NONE)).value();
    }
    QList<uint32_t> property(xcb_window_t win, const char *key, xcb_atom_t type)
    {
        const auto request = xcb_get_property(xcb, 0, win, atom(key), type, 0, 65536);
        const auto reply = xReply(xcb_get_property_reply(xcb, request, nullptr));
        if (!reply || reply->format != 32 || !reply->value_len)
            return {};
        const auto *p = static_cast<const uint32_t *>(xcb_get_property_value(reply.get()));
        return {p, p + reply->value_len};
    }
    QRect frame(xcb_window_t win)
    {
        const auto origin = xReply(xcb_translate_coordinates_reply(
            xcb, xcb_translate_coordinates(xcb, win, root, 0, 0), nullptr));
        const auto size = xReply(xcb_get_geometry_reply(xcb, xcb_get_geometry(xcb, win), nullptr));
        if (!origin || !size)
            return {};
        QRect pixels(origin->dst_x, origin->dst_y, size->width, size->height);
        const auto extents = property(win, "_NET_FRAME_EXTENTS", XCB_ATOM_CARDINAL);
        if (extents.size() == 4)
            pixels.adjust(-int(extents[0]), -int(extents[2]), int(extents[1]), int(extents[3]));
        for (auto *screen : QGuiApplication::screens())
        {
            const QRect logical = screen->geometry();
            const QRect native(logical.topLeft(), logical.size() * screen->devicePixelRatio());
            if (native.contains(pixels.center()))
                return onScreen(pixels, native, logical);
        }
        return {};
    }

  public:
    explicit LinuxSurfaces(const QString &title) : kwin(title)
    {
        if (QGuiApplication::platformName() != "xcb")
            return;
        int screen = 0;
        xcb = xcb_connect(nullptr, &screen);
        if (xcb_connection_has_error(xcb))
            return;
        auto roots = xcb_setup_roots_iterator(xcb_get_setup(xcb));
        while (screen-- > 0 && roots.rem)
            xcb_screen_next(&roots);
        if (roots.rem)
            root = roots.data->root;
    }
    ~LinuxSurfaces() override
    {
        if (xcb)
            xcb_disconnect(xcb);
    }
    bool nativeBridgeLoaded() const override
    {
        return kwin.loaded;
    }
    std::optional<QRect> nativeFrame() const override
    {
        return kwin.actual;
    }
    std::optional<QPoint> nativeCursor() const override
    {
        return kwin.cursor;
    }
    void suppressNativePet(bool value) override
    {
        kwin.suppressed = value;
    }
    void setNativePosition(QPoint p, bool topmost, bool dragging) override
    {
        kwin.desired = p;
        kwin.topmost = topmost;
        kwin.dragging = dragging;
    }
    int idleSeconds() override
    {
        if (!kwin.ready)
            return x11IdleSeconds();
        // On Wayland use the session's global idle hint, which includes native clients.
        // XWayland's XScreenSaver extension sees only the X clients' keyboard events.
        auto bus = QDBusConnection::systemBus();
        if (!checkedSession)
        {
            checkedSession = true;
            QDBusInterface manager("org.freedesktop.login1", "/org/freedesktop/login1",
                                   "org.freedesktop.login1.Manager", bus);
            manager.setTimeout(150);
            const QDBusReply<QDBusObjectPath> session =
                manager.call("GetSessionByPID", uint(QCoreApplication::applicationPid()));
            if (session.isValid())
                loginSession = session.value().path();
        }
        if (loginSession.isEmpty())
            return -1;
        QDBusInterface properties("org.freedesktop.login1", loginSession,
                                  "org.freedesktop.DBus.Properties", bus);
        properties.setTimeout(150);
        const QDBusReply<QDBusVariant> hint =
            properties.call("Get", "org.freedesktop.login1.Session", "IdleHint");
        return hint.isValid() ? (hint.value().variant().toBool() ? 300 : 0) : -1;
    }
    QList<WindowSurface> snapshot() override
    {
        if (kwin.ready)
            return kwin.frames;
        QList<WindowSurface> result;
        if (!root)
            return result;
        auto windows = property(root, "_NET_CLIENT_LIST_STACKING", XCB_ATOM_WINDOW);
        if (windows.empty())
        {
            // A plain X server without an EWMH window manager has direct top-level children.
            const auto tree = xReply(xcb_query_tree_reply(xcb, xcb_query_tree(xcb, root), nullptr));
            if (!tree)
                return result;
            const auto *children = xcb_query_tree_children(tree.get());
            windows =
                QList<uint32_t>(children, children + xcb_query_tree_children_length(tree.get()));
        }
        auto active = property(root, "_NET_ACTIVE_WINDOW", XCB_ATOM_WINDOW).value(0);
        if (!active)
        {
            const auto focus =
                xReply(xcb_get_input_focus_reply(xcb, xcb_get_input_focus(xcb), nullptr));
            if (focus)
                active = focus->focus;
        }
        const auto desktop = property(root, "_NET_CURRENT_DESKTOP", XCB_ATOM_CARDINAL).value(0);
        for (auto it = windows.crbegin(); it != windows.crend(); ++it)
        {
            const auto win = *it;
            const auto attr = xReply(
                xcb_get_window_attributes_reply(xcb, xcb_get_window_attributes(xcb, win), nullptr));
            if (!attr || attr->override_redirect || attr->map_state != XCB_MAP_STATE_VIEWABLE)
                continue;
            if (property(win, "_NET_WM_PID", XCB_ATOM_CARDINAL).value(0) ==
                QCoreApplication::applicationPid())
                continue;
            const auto types = property(win, "_NET_WM_WINDOW_TYPE", XCB_ATOM_ATOM);
            if (!types.empty() && !types.contains(atom("_NET_WM_WINDOW_TYPE_NORMAL")) &&
                !types.contains(atom("_NET_WM_WINDOW_TYPE_DIALOG")))
                continue;
            const auto states = property(win, "_NET_WM_STATE", XCB_ATOM_ATOM);
            if (states.contains(atom("_NET_WM_STATE_HIDDEN")))
                continue;
            const auto winDesktop =
                property(win, "_NET_WM_DESKTOP", XCB_ATOM_CARDINAL).value(0, desktop);
            if (winDesktop != UINT32_MAX && winDesktop != desktop)
                continue;
            const auto bounds = frame(win);
            if (bounds.isValid())
                result.push_back({QString::number(win), bounds, win == active,
                                  states.contains(atom("_NET_WM_STATE_FULLSCREEN"))});
        }
        return result;
    }
};
bool WindowSurfaces::setX11InputRegion(QWindow &window, const QRegion &region, bool newWindow)
{
#if QT_CONFIG(xcb)
    const auto *native = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    if (!native)
        return false;
    auto *connection = native->connection();
    static xcb_extension_t shape{"SHAPE", 0};
    static const bool supportsInputShape = [connection] {
        const auto *extension = xcb_get_extension_data(connection, &shape);
        if (!extension || !extension->present)
            return false;
        // SHAPE QueryVersion. Input shapes were added in version 1.1.
        uint32_t header = 0;
        iovec parts[4]{};
        parts[2] = {&header, sizeof(header)};
        const xcb_protocol_request_t request{2, &shape, 0, 0};
        const auto serial = xcb_send_request(connection, XCB_REQUEST_CHECKED, parts + 2, &request);
        const auto reply = xReply(static_cast<uint16_t *>(xcb_wait_for_reply(connection, serial, nullptr)));
        return reply && (reply.get()[4] > 1 || (reply.get()[4] == 1 && reply.get()[5] >= 1));
    }();
    if (!supportsInputShape)
        return false;

    const auto id = xcb_window_t(window.winId());
    if (newWindow && window.format().hasAlpha())
    {
        // X11 can present the resized window before Qt repaints. Keep the old
        // pixels aligned to the soles and fill any new space with transparency.
        const uint32_t attributes[]{0, XCB_GRAVITY_SOUTH};
        xcb_change_window_attributes(connection, id, XCB_CW_BACK_PIXEL | XCB_CW_BIT_GRAVITY, attributes);
    }

    const qreal scale = window.devicePixelRatio();
    QList<xcb_rectangle_t> rectangles;
    rectangles.reserve(region.rectCount());
    for (const QRect &rect : region)
    {
        const int left = qRound(rect.x() * scale);
        const int top = qRound(rect.y() * scale);
        const int right = qRound((rect.x() + rect.width()) * scale);
        const int bottom = qRound((rect.y() + rect.height()) * scale);
        if (right > left && bottom > top)
            rectangles.append({int16_t(left), int16_t(top), uint16_t(right - left), uint16_t(bottom - top)});
    }

    // SHAPE Rectangles with destination ShapeInput. Qt's X11 setMask changes
    // ShapeBounding and clips both the QWidget backing store and the X window.
    constexpr uint8_t shapeSet = 0, shapeInput = 2;
    struct Request
    {
        uint8_t major, minor;
        uint16_t length;
        uint8_t operation, kind, ordering, pad;
        xcb_window_t window;
        int16_t x, y;
    } data{0, 0, 0, shapeSet, shapeInput, XCB_CLIP_ORDERING_UNSORTED, 0, id, 0, 0};
    static_assert(sizeof(data) == 16);
    const xcb_protocol_request_t request{4, &shape, 1, 1};
    iovec parts[6]{};
    parts[2] = {&data, sizeof(data)};
    parts[4] = {rectangles.data(), size_t(rectangles.size()) * sizeof(xcb_rectangle_t)};
    xcb_send_request(connection, 0, parts + 2, &request);
    xcb_flush(connection);
    return true;
#else
    Q_UNUSED(window)
    Q_UNUSED(region)
    Q_UNUSED(newWindow)
    return false;
#endif
}

void WindowSurfaces::waitForX11FrameSize(QWindow &window)
{
#if QT_CONFIG(xcb)
    const auto *native = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    if (!native || !window.isExposed()) return;

    auto *connection = native->connection();
    const auto id = xcb_window_t(window.winId());
    const QSize expected = window.size() * window.devicePixelRatio();
    QElapsedTimer elapsed;
    elapsed.start();
    // Configure requests can go through the window manager. Wait for the new
    // drawable size before Qt paints a frame laid out for that size.
    do
    {
        const auto geometry = xReply(xcb_get_geometry_reply(connection, xcb_get_geometry(connection, id), nullptr));
        if (!geometry || (geometry->width == expected.width() && geometry->height == expected.height()))
            return;
        QThread::msleep(1);
    } while (elapsed.elapsed() < 80);
#else
    Q_UNUSED(window)
#endif
}

std::unique_ptr<WindowSurfaces> WindowSurfaces::create(const QString &nativeTitle)
{
    return std::make_unique<LinuxSurfaces>(nativeTitle);
}
} // namespace mmp::qtapp
#include "WindowSurfacesLinux.moc"
