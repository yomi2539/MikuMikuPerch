// SPDX-License-Identifier: GPL-3.0-only
#include "DesktopPet.hpp"
#include "QtTestSupport.hpp"
#include "pmx/OriginalModel.hpp"
#include <QAction>
#include <QBackingStore>
#include <QEvent>
#include <QTemporaryDir>
#include <QWindow>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <xcb/xcb.h>

using namespace mmp;
using namespace mmp::qtapp;
using namespace perchtest;

namespace
{
class FrameSurfaces final : public WindowSurfaces
{
  public:
    QList<WindowSurface> windows;
    std::unique_ptr<WindowSurfaces> native;

    int idleSeconds() override { return 0; }
    QList<WindowSurface> snapshot() override { return windows; }
    bool nativeBridgeLoaded() const override
    {
        return native && native->nativeBridgeLoaded();
    }
    std::optional<QRect> nativeFrame() const override
    {
        return native ? native->nativeFrame() : std::optional<QRect>{};
    }
    std::optional<QPoint> nativeCursor() const override
    {
        return native ? native->nativeCursor() : std::optional<QPoint>{};
    }
    void suppressNativePet(bool suppressed) override
    {
        if (native) native->suppressNativePet(suppressed);
    }
    void setNativePosition(QPoint position, bool topmost, bool dragging) override
    {
        if (native) native->setNativePosition(position, topmost, dragging);
    }
};

class PaintObserver final : public QObject
{
  public:
    int paints = 0;
    QRegion inputAtPaint;
    std::function<void()> onResize;
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (event->type() == QEvent::Resize && onResize)
            onResize();
        if (event->type() == QEvent::Paint)
        {
            ++paints;
            inputAtPaint = static_cast<DesktopPet *>(object)->inputRegion();
        }
        return false;
    }
};

QImage backingImage(DesktopPet &pet)
{
    require(pet.backingStore(), "desktop pet has no backing store");
    auto *image = dynamic_cast<QImage *>(pet.backingStore()->paintDevice());
    require(image && !image->isNull(), "desktop backing store has no raster image");
    return image->convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

int checkFrame(DesktopPet &pet, const QRegion &input)
{
    // Inspect the backing store, including pixels outside
    // the input region. QWidget::grab() clips those pixels and hides stale frames.
    const auto image = backingImage(pet);
    const auto dpr = image.devicePixelRatio();
    int visible = 0;
    for (int y = 0; y < image.height(); ++y)
    {
        const auto *row = reinterpret_cast<const QRgb *>(image.constScanLine(y));
        for (int x = 0; x < image.width(); ++x)
        {
            if (!qAlpha(row[x])) continue;
            ++visible;
            // Allow one logical pixel at fractional-scale clip boundaries.
            const QRect pixel(int(x / dpr) - 1, int(y / dpr) - 1, 3, 3);
            require(input.intersects(pixel), "old VMD silhouette remains outside the current input region");
        }
    }
    return visible;
}

#if QT_CONFIG(xcb)
void checkX11Resize(DesktopPet &pet, PaintObserver &observer)
{
    const auto *native = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    auto *connection = native->connection();
    const auto window = xcb_window_t(pet.winId());
    const auto geometry = [&] {
        return std::unique_ptr<xcb_get_geometry_reply_t, decltype(&std::free)>(
            xcb_get_geometry_reply(connection, xcb_get_geometry(connection, window), nullptr), std::free);
    };
    const auto before = geometry();
    require(bool(before), "cannot read the desktop pet's X11 geometry");
    if (before->depth != 32) return;

    const auto position = [&] {
        const std::unique_ptr<xcb_translate_coordinates_reply_t, decltype(&std::free)> reply(
            xcb_translate_coordinates_reply(connection,
                xcb_translate_coordinates(connection, window, before->root, 0, 0), nullptr), std::free);
        require(bool(reply), "cannot read the desktop pet's X11 position");
        return QPoint(reply->dst_x, reply->dst_y);
    };
    const auto capture = [&](int x, int width) {
        const std::unique_ptr<xcb_get_image_reply_t, decltype(&std::free)> reply(
            xcb_get_image_reply(connection,
                xcb_get_image(connection, XCB_IMAGE_FORMAT_Z_PIXMAP, window, x, 0,
                              width, before->height, UINT32_MAX), nullptr), std::free);
        require(reply && xcb_get_image_data_length(reply.get()) == width * before->height * 4,
                "cannot read the desktop pet's X11 pixels");
        return QImage(xcb_get_image_data(reply.get()), width, before->height,
                      QImage::Format_ARGB32_Premultiplied).copy();
    };
    const auto waitForWidth = [&](int logicalWidth) {
        const int target = qRound(logicalWidth * pet.devicePixelRatioF());
        // Flush the native resize without processing Qt paints, so readback
        // sees the pixels that X11 retains between the two frames.
        QElapsedTimer timer;
        timer.start();
        auto current = geometry();
        while (current && std::abs(current->width - target) > 1 && timer.elapsed() < 2000)
        {
            QThread::msleep(2);
            current = geometry();
        }
        require(current && std::abs(current->width - target) <= 1,
                "X11 did not apply the requested width before repaint");
        return current;
    };
    const auto originalPosition = position();
    const auto original = capture(0, before->width);
    const int extra = 32;
    pet.setGeometry(pet.geometry().adjusted(-extra / 2, 0, extra / 2, 0));
    const auto after = waitForWidth(pet.width());
    const int padding = (after->width - before->width) / 2;
    const auto offset = originalPosition - position();
    require(std::abs(offset.x() - padding) <= 1 && offset.y() == 0,
            "X11 resize did not keep the window centered");
    require(capture(padding, before->width) == original,
            "X11 resize shifted the previous character frame before repaint");
    for (const auto &strip : {capture(0, padding), capture(padding + before->width,
                                                        after->width - padding - before->width)})
        require(std::all_of(strip.constBits(), strip.constBits() + strip.sizeInBytes(),
                            [](uint8_t byte) { return byte == 0; }),
                "X11 resize exposed a nontransparent background before repaint");

    const int normal = pet.height() * 4 / 5;
    const int wide = normal * 3;
    pet.setGeometry(pet.x() + pet.width() / 2 - wide / 2, pet.y(), wide, pet.height());
    pet.resetPose();
    pet.repaint();
    const auto wideGeometry = waitForWidth(wide);
    const auto wideFrame = capture(0, wideGeometry->width);
    bool sawShrink = false, retained = false;
    observer.onResize = [&] {
        if (sawShrink || pet.width() >= wide) return;
        sawShrink = true;
        const auto narrower = waitForWidth(pet.width());
        const int inset = (wideGeometry->width - narrower->width) / 2;
        retained = capture(0, narrower->width) ==
                   wideFrame.copy(inset, 0, narrower->width, wideFrame.height());
    };
    waitUntil([&] { return pet.width() == normal; });
    observer.onResize = {};
    require(sawShrink && retained, "X11 clipped the previous character frame while shrinking");
}
#endif
}

int main(int argc, char **argv)
{
    const bool xcb = qEnvironmentVariable("QT_QPA_PLATFORM") == "xcb";
    if (qEnvironmentVariableIsEmpty(xcb ? "DISPLAY" : "WAYLAND_DISPLAY"))
    {
        std::puts("Desktop frame test requires a running X11 or Wayland display");
        return 77;
    }
    // This test inspects raster clearing even when the compositor throttles a
    // transparent tool or an opacity-zero surface. Qt's callback watchdog would
    // otherwise mark it unexposed and stop backing-store paints during the check.
    if (!xcb) qputenv("QT_WAYLAND_FRAME_CALLBACK_TIMEOUT", "0");
    QApplication app(argc, argv);
    if (xcb ? QGuiApplication::platformName() != "xcb" :
              !QGuiApplication::platformName().startsWith("wayland")) return 77;
    ApplicationPaths paths(app, "PerchDesktopFrameTest");
    try
    {
        require(argc == 3, "MODEL SHADERS required");
        const std::filesystem::path model(argv[1]), shaders(argv[2]);
        QTemporaryDir save;
        require(save.isValid(), "cannot create character save directory");
        std::shared_ptr<Character> actor = openOriginalModel(model);
        auto surfaces = std::make_unique<FrameSurfaces>();
        auto *desktop = surfaces.get();
        DesktopPet pet(actor, shaders, [] {}, {}, std::move(surfaces));
        // Synthetic fullscreen windows keep suppression deterministic. Native Wayland
        // placement still needs the real compositor bridge: its tool window can become
        // occluded, stop receiving frame callbacks, and cease painting without it.
        if (!xcb)
        {
            desktop->native = WindowSurfaces::create(pet.windowTitle());
            if (!desktop->nativeBridgeLoaded())
            {
                std::puts("Desktop frame test requires a supported native placement bridge");
                return 77;
            }
        }
        pet.findChild<QAction *>("petAutoWalk")->setChecked(false);
        pet.findChild<QAction *>("petAutoPerch")->setChecked(false);
        pet.motionController().setAutomatic(false);
        pet.setPetOptions(320, 60, true, false, false, false, false, true);
        pet.setQuality(false, 1);
        pet.setMotionBlur(false);
        PaintObserver observer;
        pet.installEventFilter(&observer);
        pet.show();
        waitUntil([&] {
            return pet.windowHandle()->isExposed() && observer.paints > 0 &&
                   (xcb || desktop->nativeFrame().has_value());
        });
        require(checkFrame(pet, observer.inputAtPaint) > 100, "initial desktop frame has no visible character");
        QString error;
        require(pet.motionController().playVmd(QString::fromStdU16String(
                    (shaders.parent_path().parent_path() / "res/idle/ballet.vmd").u16string()), error),
                "cannot start the VMD frame fixture");
        int changes = 0;
        auto previous = observer.inputAtPaint;
        for (int frame = 0; frame < 90; ++frame)
        {
            const int painted = observer.paints;
            waitUntil([&] { return observer.paints > painted; });
            require(checkFrame(pet, observer.inputAtPaint) > 100, "VMD frame lost its visible character");
            const auto current = observer.inputAtPaint;
            changes += current != previous;
            previous = current;
        }
        require(changes > 5, "VMD fixture did not change the character silhouette");

        if (xcb)
        {
#if QT_CONFIG(xcb)
            checkX11Resize(pet, observer);
#endif
            std::puts("X11 VMD frames clear retired silhouettes");
            return 0;
        }

        // Wayland keeps its fullscreen-suppressed window mapped.
        int painted = observer.paints;
        desktop->windows = {{"fullscreen", {0, 0, 1920, 1080}, true, true}};
        waitUntil([&] {
            return !pet.visibleOnDesktop() && observer.paints > painted &&
                   !observer.inputAtPaint.intersects(pet.rect());
        });
        require(checkFrame(pet, observer.inputAtPaint) == 0, "fullscreen suppression retained a visible character frame");
        painted = observer.paints;
        desktop->windows.clear();
        waitUntil([&] {
            return pet.visibleOnDesktop() && observer.paints > painted &&
                   observer.inputAtPaint.intersects(pet.rect());
        });
        require(checkFrame(pet, observer.inputAtPaint) > 100, "desktop character did not redraw after fullscreen suppression");
        std::puts("Wayland VMD frames clear retired silhouettes and survive fullscreen suppression");
    }
    catch (const std::exception &error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
