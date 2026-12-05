// SPDX-License-Identifier: GPL-3.0-only
#include "DesktopToolsHotkey.hpp"
#include <QAbstractNativeEventFilter>
#include <QGuiApplication>
#ifdef Q_OS_WIN
#include <windows.h>
#elif defined(Q_OS_LINUX)
#include <QDBusInterface>
#include <QDBusMetaType>
#include <QDBusReply>
#include <xcb/xcb.h>
#endif

namespace mmp::qtapp
{
QKeySequence albumShortcut(int encoded)
{
    if (!encoded)
        return {};
    int key = encoded & 255;
    if (key >= 0x70 && key <= 0x87)
        key = Qt::Key_F1 + key - 0x70;
    auto mods = Qt::NoModifier;
    Qt::KeyboardModifiers flags(mods);
    if (encoded & 0x100)
        flags |= Qt::ShiftModifier;
    if (encoded & 0x200)
        flags |= Qt::ControlModifier;
    if (encoded & 0x400)
        flags |= Qt::AltModifier;
    return QKeySequence(QKeyCombination(flags, static_cast<Qt::Key>(key)));
}
int encodeAlbumShortcut(const QKeySequence &sequence)
{
    if (sequence.isEmpty())
        return 0;
    if (sequence.count() != 1)
        return -1;
    const auto combo = sequence[0];
    int key = combo.key();
    if (key >= Qt::Key_F1 && key <= Qt::Key_F24)
        key = 0x70 + key - Qt::Key_F1;
    else if (!(key >= 'A' && key <= 'Z') && !(key >= '0' && key <= '9'))
        return -1;
    const auto mods = combo.keyboardModifiers();
    if (mods & Qt::MetaModifier)
        return -1;
    return key | ((mods & Qt::ShiftModifier) ? 0x100 : 0) |
           ((mods & Qt::ControlModifier) ? 0x200 : 0) | ((mods & Qt::AltModifier) ? 0x400 : 0);
}

#ifdef Q_OS_LINUX
class ShortcutListener final : public QObject
{
    Q_OBJECT
  public:
    std::function<void()> callback;
  public Q_SLOTS:
    void pressed(const QString &component, const QString &action, qlonglong)
    {
        if (component == "MikuMikuPerch" && action == "albumCapture")
            callback();
    }
};
#endif
struct AlbumHotkey::Impl : QAbstractNativeEventFilter
{
    std::function<void()> callback;
    int encoded = 0;
#ifdef Q_OS_LINUX
    const QStringList action{"MikuMikuPerch", "albumCapture", "MikuMikuPerch",
                             "拍下这一刻"};
    ShortcutListener listener;
    QDBusConnection bus = QDBusConnection::sessionBus();
    bool kde = false;
    xcb_connection_t *xcb = nullptr;
    xcb_window_t root = 0;
    xcb_keycode_t keycode = 0;
    int mods = 0;
#endif
    explicit Impl(std::function<void()> cb) : callback(std::move(cb))
    {
        qApp->installNativeEventFilter(this);
#ifdef Q_OS_LINUX
        listener.callback = callback;
#endif
    }
    ~Impl() override
    {
        release();
        qApp->removeNativeEventFilter(this);
    }
    void release()
    {
#ifdef Q_OS_WIN
        if (encoded)
            UnregisterHotKey(nullptr, 0x4d50);
#elif defined(Q_OS_LINUX)
        if (kde)
        {
            QDBusInterface service("org.kde.kglobalaccel", "/kglobalaccel", "org.kde.KGlobalAccel",
                                   bus);
            bus.disconnect("org.kde.kglobalaccel", {}, "org.kde.kglobalaccel.Component",
                           "globalShortcutPressed", &listener,
                           SLOT(pressed(QString, QString, qlonglong)));
            service.call("unRegister", action);
            kde = false;
        }
        if (keycode)
        {
            for (int locks : {0, 2, 16, 18})
                xcb_ungrab_key(xcb, keycode, root, mods | locks);
            xcb_flush(xcb);
            keycode = 0;
        }
#endif
        encoded = 0;
    }
    bool assign(int value)
    {
        if (value == encoded)
            return true;
        release();
        if (!value)
            return true;
#ifdef Q_OS_WIN
        UINT mods = MOD_NOREPEAT;
        if (value & 0x100)
            mods |= MOD_SHIFT;
        if (value & 0x200)
            mods |= MOD_CONTROL;
        if (value & 0x400)
            mods |= MOD_ALT;
        if (!RegisterHotKey(nullptr, 0x4d50, mods, UINT(value & 255)))
            return false;
#elif defined(Q_OS_LINUX)
        if (qEnvironmentVariable("XDG_CURRENT_DESKTOP")
                .split(':')
                .contains("KDE", Qt::CaseInsensitive))
        {
            QDBusInterface service("org.kde.kglobalaccel", "/kglobalaccel", "org.kde.KGlobalAccel",
                                   bus);
            if (service.isValid())
            {
                qDBusRegisterMetaType<QList<int>>();
                service.call("doRegister", action);
                const int key = albumShortcut(value)[0].toCombined();
                const QDBusReply<QList<int>> reply = service.call(
                    "setShortcut", action, QVariant::fromValue(QList<int>{key}), uint(6));
                if (reply.isValid() && reply.value().contains(key))
                {
                    kde = bus.connect("org.kde.kglobalaccel", {}, "org.kde.kglobalaccel.Component",
                                      "globalShortcutPressed", &listener,
                                      SLOT(pressed(QString, QString, qlonglong)));
                    if (kde)
                    {
                        encoded = value;
                        return true;
                    }
                }
                service.call("unRegister", action);
                return false;
            }
        }
#if QT_CONFIG(xcb)
        auto *platform = qApp->nativeInterface<QNativeInterface::QX11Application>();
        if (!platform)
            return false;
        xcb = platform->connection();
        const auto *setup = xcb_get_setup(xcb);
        root = xcb_setup_roots_iterator(setup).data->root;
        const int count = setup->max_keycode - setup->min_keycode + 1;
        auto *mapping = xcb_get_keyboard_mapping_reply(
            xcb, xcb_get_keyboard_mapping(xcb, setup->min_keycode, count), nullptr);
        if (!mapping)
            return false;
        const auto *symbols = xcb_get_keyboard_mapping_keysyms(mapping);
        const int vk = value & 255;
        const xcb_keysym_t sym =
            vk >= 0x70 && vk <= 0x87 ? 0xffbe + unsigned(vk - 0x70) : unsigned(vk);
        for (int i = 0; i < count && !keycode; ++i)
            for (int k = 0; k < mapping->keysyms_per_keycode; ++k)
                if (symbols[i * mapping->keysyms_per_keycode + k] == sym)
                {
                    keycode = setup->min_keycode + i;
                    break;
                }
        free(mapping);
        if (!keycode)
            return false;
        mods = ((value & 0x100) ? XCB_MOD_MASK_SHIFT : 0) |
               ((value & 0x200) ? XCB_MOD_MASK_CONTROL : 0) |
               ((value & 0x400) ? XCB_MOD_MASK_1 : 0);
        for (int locks : {0, 2, 16, 18})
        {
            auto req = xcb_grab_key_checked(xcb, false, root, mods | locks, keycode,
                                            XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
            if (auto *error = xcb_request_check(xcb, req))
            {
                free(error);
                release();
                return false;
            }
        }
#else
        return false;
#endif
#else
        return false;
#endif
        encoded = value;
        return true;
    }
    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *) override
    {
#ifdef Q_OS_WIN
        auto *msg = static_cast<MSG *>(message);
        if (msg->message == WM_HOTKEY && msg->wParam == 0x4d50)
        {
            callback();
            return true;
        }
#elif defined(Q_OS_LINUX)
        if (keycode && eventType == "xcb_generic_event_t")
        {
            auto *event = static_cast<xcb_key_press_event_t *>(message);
            if ((event->response_type & 0x7f) == XCB_KEY_PRESS && event->detail == keycode &&
                (event->state & ~18) == mods)
            {
                callback();
                return true;
            }
        }
#endif
        return false;
    }
};
AlbumHotkey::AlbumHotkey(std::function<void()> cb) : d(std::make_unique<Impl>(std::move(cb)))
{
}
AlbumHotkey::~AlbumHotkey() = default;
bool AlbumHotkey::set(int encoded)
{
    return d->assign(encoded);
}
} // namespace mmp::qtapp
#ifdef Q_OS_LINUX
#include "DesktopToolsHotkey.moc"
#endif
