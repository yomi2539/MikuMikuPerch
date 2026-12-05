// SPDX-License-Identifier: GPL-3.0-only
#include "WindowSurfaces.hpp"
#include <QGuiApplication>
#include <QScreen>
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
#include <QtGui/qscreen_platform.h>
#endif
#define WIN32_LEAN_AND_MEAN
#include <cwchar>
#include <dwmapi.h>
#include <shellapi.h>
#include <windows.h>

namespace mmp::qtapp
{
namespace
{
QRect logicalFrame(HWND hwnd, const RECT &frame)
{
    const HMONITOR handle = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitor{sizeof(monitor)};
    if (!handle || !GetMonitorInfoW(handle, &monitor))
        return {};
    const auto screens = QGuiApplication::screens();
    QScreen *screen = nullptr;
    const QPoint nativeOrigin(monitor.rcMonitor.left, monitor.rcMonitor.top);
    for (auto *candidate : screens)
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        const auto *native = candidate->nativeInterface<QNativeInterface::QWindowsScreen>();
        if (native && native->handle() == handle)
        {
            screen = candidate;
            break;
        }
#endif
        // On Windows Qt keeps screen origins in the native virtual-desktop layout.
        // This also handles Qt versions and virtual monitors without a native handle.
        if (candidate->geometry().topLeft() == nativeOrigin)
            screen = candidate;
    }
    if (!screen && screens.size() == 1)
        screen = screens.front();
    if (!screen)
        return {};
    const auto origin = screen->geometry().topLeft();
    const auto dpr = screen->devicePixelRatio();
    return {origin.x() + qRound((frame.left - nativeOrigin.x()) / dpr),
            origin.y() + qRound((frame.top - nativeOrigin.y()) / dpr),
            qRound((frame.right - frame.left) / dpr), qRound((frame.bottom - frame.top) / dpr)};
}
class WindowsSurfaces final : public WindowSurfaces
{
    static BOOL CALLBACK covering(HWND hwnd, LPARAM result)
    {
        if (!IsWindowVisible(hwnd) || IsIconic(hwnd) || hwnd == GetShellWindow() ||
            hwnd == GetDesktopWindow())
            return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == GetCurrentProcessId() ||
            (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & (WS_EX_TRANSPARENT | WS_EX_NOACTIVATE)))
            return TRUE;
        if (IsZoomed(hwnd) && (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CAPTION) == WS_CAPTION)
            return TRUE;
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
            cloaked)
            return TRUE;
        wchar_t name[128]{};
        GetClassNameW(hwnd, name, 128);
        for (const auto *shell : {L"Progman", L"WorkerW", L"Shell_TrayWnd",
                                  L"Shell_SecondaryTrayWnd", L"CEF-OSC-WIDGET"})
            if (std::wcscmp(name, shell) == 0)
                return TRUE;
        RECT r{};
        MONITORINFO info{sizeof(info)};
        const auto monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL);
        if (!monitor || !GetWindowRect(hwnd, &r) || !GetMonitorInfoW(monitor, &info))
            return TRUE;
        const auto &screen = info.rcMonitor;
        if (r.left > screen.left || r.top > screen.top || r.right < screen.right ||
            r.bottom < screen.bottom)
            return TRUE;
        *reinterpret_cast<bool *>(result) = true;
        return FALSE;
    }
    static BOOL CALLBACK collect(HWND hwnd, LPARAM data)
    {
        if (!IsWindowVisible(hwnd) || IsIconic(hwnd) || GetAncestor(hwnd, GA_ROOT) != hwnd ||
            (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW))
            return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == GetCurrentProcessId())
            return TRUE;
        BOOL cloaked = FALSE;
        if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
            cloaked)
            return TRUE;
        wchar_t name[128]{};
        GetClassNameW(hwnd, name, 128);
        for (const wchar_t *shell : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd", L"Progman",
                                     L"WorkerW", L"Windows.UI.Core.CoreWindow"})
            if (std::wcscmp(shell, name) == 0)
                return TRUE;
        RECT frame{};
        if ((FAILED(
                 DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof(frame))) ||
             IsRectEmpty(&frame)) &&
            !GetWindowRect(hwnd, &frame))
            return TRUE;
        const QRect logical = logicalFrame(hwnd, frame);
        if (logical.isValid())
            reinterpret_cast<QList<WindowSurface> *>(data)->push_back(
                {QString::number(reinterpret_cast<quintptr>(hwnd)), logical,
                 hwnd == GetForegroundWindow()});
        return TRUE;
    }

  public:
    bool fullScreenActive() override
    {
        DWORD pid = 0;
        if (const auto front = GetForegroundWindow())
            GetWindowThreadProcessId(front, &pid);
        if (pid == GetCurrentProcessId())
            return false;
        QUERY_USER_NOTIFICATION_STATE state{};
        if (FAILED(SHQueryUserNotificationState(&state)))
            return false;
        if (state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_PRESENTATION_MODE)
            return true;
        if (state != QUNS_BUSY)
            return false;
        bool found = false;
        EnumWindows(covering, reinterpret_cast<LPARAM>(&found));
        return found;
    }
    int idleSeconds() override
    {
        LASTINPUTINFO input{sizeof(input)};
        return GetLastInputInfo(&input) ? int((GetTickCount() - input.dwTime) / 1000) : -1;
    }
    QList<WindowSurface> snapshot() override
    {
        QList<WindowSurface> result;
        EnumWindows(collect, reinterpret_cast<LPARAM>(&result));
        return result;
    }
};
} // namespace
bool WindowSurfaces::setX11InputRegion(QWindow &, const QRegion &, bool)
{
    return false;
}
void WindowSurfaces::waitForX11FrameSize(QWindow &)
{
}
std::unique_ptr<WindowSurfaces> WindowSurfaces::create(const QString &)
{
    return std::make_unique<WindowsSurfaces>();
}
} // namespace mmp::qtapp
