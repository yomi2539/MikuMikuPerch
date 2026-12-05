// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QList>
#include <QRect>
#include <QString>
#include <memory>
#include <optional>

class QRegion;
class QWindow;

namespace mmp::qtapp
{
// Bounds are the visible outer frame in Qt global, device-independent coordinates.
struct WindowSurface
{
    QString id;
    QRect frame;
    bool active;
    bool fullscreen = false;
};
class WindowSurfaces
{
  public:
    virtual ~WindowSurfaces() = default;
    virtual bool fullScreenActive()
    {
        const auto frames = snapshot();
        for (const auto &w : frames)
            if (w.active && w.fullscreen)
                return true;
        return false;
    }
    virtual int idleSeconds()
    {
        return -1;
    } // -1 when the compositor does not expose idle time
    virtual QList<WindowSurface> snapshot() = 0; // ordinary visible windows, front to back
    virtual bool nativeBridgeLoaded() const
    {
        return false;
    }
    virtual std::optional<QRect> nativeFrame() const
    {
        return {};
    }
    virtual std::optional<QPoint> nativeCursor() const
    {
        return {};
    }
    virtual void suppressNativePet(bool)
    {
    }
    virtual void setNativePosition(QPoint, bool, bool)
    {
    }
    static bool setX11InputRegion(QWindow &, const QRegion &, bool newWindow);
    static void waitForX11FrameSize(QWindow &);
    static std::unique_ptr<WindowSurfaces> create(const QString &nativeTitle = {});
};
} // namespace mmp::qtapp
