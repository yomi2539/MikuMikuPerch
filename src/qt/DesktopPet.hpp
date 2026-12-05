// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "PetMotion.hpp"
#include <mmp/sdk/Avatar.hpp>
#include <mmp/sdk/Humanoid3D.hpp>
#include "QtRenderer.hpp"
#include "WindowSurfaces.hpp"
#include <QElapsedTimer>
#include <QTimer>
#include <QWidget>
#include <functional>
#include <optional>

class QAction;
class QMenu;

namespace mmp
{
namespace qtapp
{
class VmdMusicWindow;
class DesktopPet final : public QWidget
{
  public:
    struct VisitFrame
    {
        QImage image;
        QRect geometry;
        // Anchors and scale are in logical desktop pixels; image may be reduced.
        QPointF feet, head;
        double pixelsPerMetre = 1;
    };
    DesktopPet(mmp::sdk::AvatarRef, const std::filesystem::path &shaderDirectory,
               std::function<void()> openDetails, std::function<void()> chooseProfile = {},
               std::unique_ptr<WindowSurfaces> windowSurfaces = {});
    ~DesktopPet() override;
    QMenu *actionsMenu() const
    {
        return menu;
    }
    PetMotion &motionController()
    {
        return gestures;
    }
    PetActivity activity() const;
    void startWalk(int distance = 0, bool run = false);
    bool onWindow() const
    {
        return !surfaceId.isEmpty();
    }
    QString supportWindowId() const
    {
        return surfaceId;
    }
    QString modelPath() const;
    QPoint speechHead() const;
    void approachForBanter(DesktopPet &stationary, int desiredGlobalX);
    void stand();
    void resetPose();
    void setConversationHandlers(std::function<void()> talk, std::function<void(bool)> click,
                                 std::function<void(double)> tick, std::function<bool()> busy = {});
    bool conversationBusy() const;
    int desktopIdleSeconds() const;
    void setStayInFullScreen(bool enabled);
    bool visibleOnDesktop() const
    {
        return isVisible() && !hiddenForFullScreen;
    }
    void setQuality(bool selfShadow, int samples);
    void setMotionBlur(bool enabled);
    void setPhysicsQuality(int fps, int iterations);
    void setPhysicsFilter(int level);
    void setDrawingOptions(int azimuth, int elevation, int maximumTextureSize, float outlineScale);
    void setPetOptions(int pixels, int fps, bool alwaysOnTop, bool physics, bool blink, bool breath,
                       bool look, bool noDoze = false);
    void setScaleReference(int baseHeight, int percent);
    QRect confirmedGeometry() const;
    QRegion inputRegion() const;
    QImage albumFrame() const;
    VisitFrame visitFrame() const;
    QImage visitPortrait() const;
    void setVisiting(bool enabled);
    bool visiting() const { return visitActive; }
    void setVisitFloor(double halfMetres);
    QRect albumGeometry() const
    {
        return confirmedGeometry().translated(0, frameOffset);
    }
    std::function<void(int)> scaleChanged; // requested percentage, shared by the desktop session
    void validateFrame(const mmp::sdk::AvatarRef &candidate);

  protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void contextMenuEvent(QContextMenuEvent *) override;

  private:
    mmp::sdk::AvatarRef character;
    mmp::sdk::RenderRequest renderOptions;
    QHash<QString,QPointF> frameAnchors;
    mmp::sdk::MotionPlayback* registeredMotion=nullptr;
    std::shared_ptr<mmp::sdk::MotionPlayback> registeredLease;
    QPointF desktopVelocity,desktopAcceleration;
    Camera camera;
    std::function<void()> openDetails;
    QMenu *menu;
    QAction *autoWalk;
    QAction *autoPerch;
    std::unique_ptr<WindowSurfaces> surfaces;
    QList<WindowSurface> windows;
    QString surfaceId, foregroundId;
    QRect surfaceFrame;
    double edgeFraction = .5, foregroundTime = 0;
    QElapsedTimer surfaceClock, dropClock;
    QPoint droppedPointer, droppedSoles;
    std::shared_ptr<PetMotion> gestureOwner=std::make_shared<PetMotion>();
    PetMotion& gestures=*gestureOwner;
    std::unique_ptr<VmdMusicWindow> vmdMusicWindow;
    PetActivity restPose = PetActivity::Sit;
    QPoint pressGlobal;
    bool pressed = false, dragged = false, catchEdges = false;
    QElapsedTimer clock;
    QTimer timer;
    QTimer clickTimer;
    QTimer trayTimer;
    bool pendingClickHead = false;
    int scaleBaseHeight = 320, scalePercent = 100;
    double wheelSteps = 0;
    QImage frame;
    QRegion frameShape;
    QRegion x11InputShape;
    WId x11InputWindow = 0;
    qreal x11InputScale = 0;
    int frameOffset = 0;
    bool canPosition;
    bool stayInFullScreen = false, hiddenForFullScreen = false;
    bool visitActive = false;
    double visitFloorHalf = 0;
    QElapsedTimer fullScreenClock;
    bool nativeWayland = false, hadNativeFrame = false, nativePointerDrag = false;
    PetActivity motion = PetActivity::Idle;
    QPoint pressOffset;
    QPointF travel;
    double walkTarget = 0, fallSpeed = 0, nextWalk = 12, avoidCooldown = 0;
    struct Flight
    {
        QString id;
        QPointF from;
        double age = 0, duration = 0, gravity = 0, velocity = 0;
        PetActivity rest;
        bool warp = false, arrived = false;
    };
    struct Spark
    {
        double age, life, angle, turn, r0, r1, y0, y1, size, spin, twinkle;
        QColor color;
        bool arriving;
    };
    std::optional<Flight> flight;
    QList<Spark> sparks;
    void beginFlight(const WindowSurface &);
    void fly(double dt);
    void spawnSparks(bool arriving, bool ring = false);
    void drawFlight(QImage &image, QRegion &shape);
    void avoidCursor(double dt);
    int direction = 1;
    float stride = 0;
    std::function<void()> talkHandler;
    std::function<void(bool)> clickHandler;
    std::function<void(double)> conversationTick;
    std::function<bool()> conversationBusyHandler;
    bool blinkEnabled = true, breathEnabled = true, lookEnabled = true;
    int frameInterval = 16;
    int motionFrameWidth = 0;
    std::optional<QPoint> previousRootPosition;
    QPointF rootVelocity;
    QSize previousRootSize;
    void updateRootMotion(double elapsed);
    double nextWindowWalk = 30;
    int sunAzimuth = 12, sunElevation = 25;
    bool dozeDisabled = false;
    double idleCheck = 0;
    QPoint lastCursor;
    double cursorIdle = 8;

    QRect workArea() const;
    double pixelsPerModelUnit() const;

    void pollWindows(bool force = false);
    const WindowSurface *preferredWindow() const;
    const WindowSurface *edgeAt(int center, int fromY, int toY) const;
    bool usable(const WindowSurface &) const;
    void attach(const WindowSurface &, PetActivity pose, int center);
    void detach();
    bool catchDrop();
    std::optional<QPoint> alignedWindowPosition(QSize frameSize) const;
    void alignOnWindow();
    bool walking() const
    {
        return motion == PetActivity::Walk || motion == PetActivity::Run;
    }
    void chooseWindow(PetActivity);
    void advanceMotion(double dt, double elapsed);
    void updateClipFrame();
    void tick();
    void openVmdMusicWindow();
    void applyVisibilitySuppression();
    void pollDesktopIdle(double dt);
    void setInputRegion(const QRegion &shape);
    mmp::sdk::RenderRequest renderRequest() const;
    QPoint pointerPosition(QMouseEvent *event) const;
    void syncNativePlacement();
    QRegion renderFrame(const mmp::sdk::AvatarRef &, QImage &image, mmp::sdk::AvatarFrame &result);
    void updateAvatar(double);
    PetActivity supportedRestPose();
    void setGround(bool,float);
    void setRootMotion(Vec3,Vec3);
    void refresh();
};
} // namespace qtapp
} // namespace mmp
