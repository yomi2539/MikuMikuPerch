// SPDX-License-Identifier: GPL-3.0-only
#include "DesktopPet.hpp"
#include "Character.hpp"
#include "VmdMusicTargets.hpp"
#include "VmdMusicWindow.hpp"
#include <mmp/sdk/Avatar.hpp>
#include <QApplication>
#include <QContextMenuEvent>
#include <QCursor>
#include <QDebug>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QRandomGenerator>
#include <QScreen>
#include <QStyle>
#include <QSystemTrayIcon>
#include <QWheelEvent>
#include <QWindow>
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace mmp::qtapp
{
namespace
{
Q_LOGGING_CATEGORY(mmpSurfaceLog, "mmp.surfaces", QtWarningMsg)
QString characterDisplayName(const mmp::sdk::Avatar &character)
{
    const auto info=character.info();
    if(!info.name.trimmed().isEmpty())return info.name;
    auto name=QFileInfo(info.source.toLocalFile()).completeBaseName();
    return name.isEmpty()?QStringLiteral("角色"):name;
}
QRegion silhouette(const QImage &image, QSize logicalSize)
{
    // QWidget masks use device-independent pixels, including on fractional-scale outputs.
    auto alpha = image.convertToFormat(QImage::Format_Alpha8);
    const bool enlarge = logicalSize.width() > image.width() || logicalSize.height() > image.height();
    if (!enlarge) alpha = alpha.scaled(logicalSize);
    const auto logicalPixel = [](int pixel, int logical, int source) {
        return int((qint64(pixel) * logical + source - 1) / source);
    };
    std::vector<QRect> spans;
    for (int y = 0; y < alpha.height(); ++y)
    {
        const auto *row = alpha.constScanLine(y);
        int x = 0;
        while (x < alpha.width())
        {
            while (x < alpha.width() && !row[x])
                ++x;
            const int first = x;
            while (x < alpha.width() && row[x])
                ++x;
            if (first < x)
            {
                if (enlarge)
                {
                    const int left = logicalPixel(first, logicalSize.width(), alpha.width());
                    const int right = logicalPixel(x, logicalSize.width(), alpha.width());
                    const int top = logicalPixel(y, logicalSize.height(), alpha.height());
                    const int bottom = logicalPixel(y + 1, logicalSize.height(), alpha.height());
                    if (right > left && bottom > top) spans.emplace_back(left, top, right - left, bottom - top);
                }
                else spans.emplace_back(first, y, x - first, 1);
            }
        }
    }
    QRegion result;
    if (!spans.empty())
        result.setRects(spans.data(), int(spans.size()));
    return result;
}

} // namespace

DesktopPet::DesktopPet(mmp::sdk::AvatarRef model,
                       const std::filesystem::path &shaderDirectory,
                       std::function<void()> chooseProfile, std::unique_ptr<WindowSurfaces> windowSurfaces)
    : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
                           Qt::WindowDoesNotAcceptFocus),
      character(std::move(model)),
      menu(new QMenu(this)),
      canPosition(!QGuiApplication::platformName().startsWith(QStringLiteral("wayland")))
{
    (void)shaderDirectory;
    setObjectName(QStringLiteral("desktopPet"));
    nativeWayland = !canPosition;
    static unsigned petNumber = 0;
    const auto nativeTitle =
        nativeWayland ? QStringLiteral("MikuMikuPerch · %1").arg(++petNumber) : QString{};
    setWindowTitle(nativeWayland ? nativeTitle : tr("MikuMikuPerch"));
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_QuitOnClose);
    setAttribute(Qt::WA_ShowWithoutActivating);
    surfaces = windowSurfaces ? std::move(windowSurfaces) : WindowSurfaces::create(nativeTitle);
    const bool placementExpected = canPosition || surfaces->nativeBridgeLoaded();
    setMouseTracking(true);
    auto *output = QGuiApplication::screenAt(QCursor::pos());
    if (!output)
        output = QGuiApplication::primaryScreen();
    setScreen(output);
    const QRect area = output->availableGeometry();
    const int height = std::min(320, area.height());
    resize(std::min(area.width(), height * 4 / 5), height);

    menu->setObjectName(QStringLiteral("petMenu"));
    if (chooseProfile)
    {
        auto *choose = menu->addAction(tr("打开角色配置…"), this, std::move(chooseProfile));
        choose->setObjectName(QStringLiteral("choosePetProfile"));
    }
    auto *sit =
        menu->addAction(tr("坐到活动窗口上"), this, [this] { chooseWindow(PetActivity::Sit); });
    sit->setObjectName(QStringLiteral("sitOnWindow"));
    auto *hang =
        menu->addAction(tr("挂在活动窗口上"), this, [this] { chooseWindow(PetActivity::Hang); });
    hang->setObjectName(QStringLiteral("hangOnWindow"));
    autoPerch = menu->addAction(tr("自动跟随活动窗口"));
    autoPerch->setObjectName(QStringLiteral("petAutoPerch"));
    autoPerch->setCheckable(true);
    const bool canPerch=character->CanSit()||character->info().capabilities.contains("hang");
    autoPerch->setChecked(placementExpected&&canPerch);
    autoPerch->setEnabled(placementExpected&&canPerch);
    auto *walk = menu->addAction(tr("走一走"), this, [this] { startWalk(); });
    walk->setObjectName(QStringLiteral("walkPet"));
    auto *walkLeft = menu->addAction(tr("向左散步"), this, [this] { startWalk(-180); });
    walkLeft->setObjectName("walkPetLeft");
    auto *walkRight = menu->addAction(tr("向右散步"), this, [this] { startWalk(180); });
    walkRight->setObjectName("walkPetRight");
    auto *run = menu->addAction(tr("跑一跑"), this, [this] { startWalk(0, true); });
    run->setObjectName(QStringLiteral("runPet"));
    auto *floorAction = menu->addAction(tr("回到地面"), this, [this] { stand(); });
    floorAction->setObjectName(QStringLiteral("returnToFloor"));
    autoWalk = menu->addAction(tr("自动散步"));
    autoWalk->setObjectName(QStringLiteral("petAutoWalk"));
    autoWalk->setCheckable(true);
    autoWalk->setChecked(placementExpected);
    connect(menu, &QMenu::aboutToShow, this, [this, walk, walkLeft, walkRight, run, floorAction, sit, hang] {
        pollWindows(true);
        sit->setEnabled(character->CanSit()&&preferredWindow()!=nullptr);
        hang->setEnabled(character->info().capabilities.contains("hang")&&preferredWindow()!=nullptr);
        const bool walkingAvailable =
            canPosition && (character->CanWalk() || !gestures.files(VmdUse::Walk).empty());
        walk->setEnabled(walkingAvailable);
        walkLeft->setEnabled(walkingAvailable);
        walkRight->setEnabled(walkingAvailable);
        run->setEnabled(canPosition &&
                        (character->CanWalk() || !gestures.files(VmdUse::Run).empty()));
        floorAction->setEnabled(canPosition && !surfaceId.isEmpty());
        autoWalk->setEnabled(walkingAvailable);
    });
    if(character->humanoid())gestures.populateMenu(*menu);
    auto *vmdMusicManager = menu->addAction(tr("VMD 音乐管理器…"), this,
                                           [this] { openVmdMusicWindow(); });
    vmdMusicManager->setObjectName("petVmdMusicManager");
    vmdMusicManager->setEnabled(character->info().capabilities.contains("vmd"));
    connect(menu,&QMenu::aboutToShow,this,[vmdMusicManager]{vmdMusicManager->setEnabled(!VmdMusicTargets::instance().all().empty());});
    auto *reset = menu->addAction(tr("重置姿势与物理"), this, [this] { resetPose(); });
    reset->setObjectName("resetPetPose");
    menu->addSeparator();
    auto *quit = menu->addAction(tr("退出"), qApp, &QApplication::quit);
    quit->setObjectName(QStringLiteral("quitPet"));
    QIcon icon = QApplication::windowIcon();
    if (icon.isNull())
        icon = style()->standardIcon(QStyle::SP_ComputerIcon);
    setWindowIcon(icon);
    auto *tray = new QSystemTrayIcon(icon, this);
    tray->setObjectName(QStringLiteral("petTray"));
    tray->setToolTip(windowTitle());
    // Some native tray backends take ownership of their context menu. Keep the
    // character's menu separate and give each tray a stable container of actions.
    auto *trayMenu = new QMenu(this);
    trayMenu->addActions(menu->actions());
    connect(trayMenu, &QMenu::aboutToShow, menu, &QMenu::aboutToShow);
    tray->setContextMenu(trayMenu);
    connect(tray, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason why) {
        if (why == QSystemTrayIcon::DoubleClick && talkHandler)
            talkHandler();
    });
    clickTimer.setSingleShot(true);
    clickTimer.setTimerType(Qt::PreciseTimer);
    connect(&clickTimer, &QTimer::timeout, this, [this] {
        if (dragged || pressed || motion == PetActivity::Held)
            return;
        gestures.setActivity(activity(), direction);
        gestures.react(pendingClickHead);
        if (clickHandler)
            clickHandler(pendingClickHead);
    });

    if (!character)
        throw std::invalid_argument("The desktop pet requires a loaded character.");
    if(character->humanoid())gestures.setCharacterPath(character->IdentityPath());
    gestures.setGroundCallback([this] {
        stand();
        if (canPosition)
        {
            const QRect area = workArea();
            move(area.right() + 1 - width(), area.bottom() + 1 - this->height());
            motion = PetActivity::Idle;
            travel = pos();
        }
    });
    character->Update(0);
    refresh();
    if (canPosition)
        move(area.left() + (area.width() - width()) * 3 / 4, area.bottom() + 1 - this->height());
    tray->show();
    clock.start();
    timer.setTimerType(Qt::PreciseTimer);
    connect(&timer, &QTimer::timeout, this, [this] { tick(); });
    timer.start(frameInterval);
    if(character->humanoid()&&character->info().capabilities.contains("vmd"))registeredLease=gestureOwner;
    else if(auto*controller=character->motion())registeredLease=std::shared_ptr<mmp::sdk::MotionPlayback>(character,controller);
    registeredMotion=registeredLease.get();
    if(registeredMotion&&registeredMotion->filePatterns().contains("*.vmd"))VmdMusicTargets::instance().add({modelPath(), characterDisplayName(*character), registeredMotion,
        [this] {
            if (activity() != PetActivity::Idle)
                stand();
        },registeredLease});
}

DesktopPet::~DesktopPet()
{
    VmdMusicTargets::instance().remove(registeredMotion);
}
void DesktopPet::openVmdMusicWindow()
{
    if (!vmdMusicWindow)
    {
        vmdMusicWindow = std::make_unique<VmdMusicWindow>(registeredMotion, [this] {
            if (activity() != PetActivity::Idle)
                stand();
        }, modelPath(), characterDisplayName(*character));
    }
    vmdMusicWindow->show();
    vmdMusicWindow->raise();
    vmdMusicWindow->activateWindow();
}

QRect DesktopPet::confirmedGeometry() const
{
    if (nativeWayland && surfaces)
        if (const auto frame = surfaces->nativeFrame())
            return *frame;
    return geometry();
}
QPoint DesktopPet::pointerPosition(QMouseEvent *event) const
{
    if (nativeWayland && canPosition && event->spontaneous())
        return surfaces->nativeCursor().value_or(confirmedGeometry().topLeft() +
                                                 event->position().toPoint());
    return event->globalPosition().toPoint();
}
void DesktopPet::syncNativePlacement()
{
    if (!nativeWayland || !surfaces)
        return;
    const auto frame = surfaces->nativeFrame();
    canPosition = frame.has_value();
    if (!canPosition)
    {
        hadNativeFrame = false;
        return;
    }
    if (!hadNativeFrame)
    {
        hadNativeFrame = true;
        auto *output = QGuiApplication::screenAt(frame->center());
        if (!output)
            output = screen();
        const auto area = output->availableGeometry();
        const int left = x() != 0 ? x() : area.left() + (area.width() - width()) * 3 / 4;
        move(left, area.bottom() + 1 - height());
    }
    if (pressed && dragged && nativePointerDrag)
        if (const auto cursor = surfaces->nativeCursor())
            move(*cursor - pressOffset);
    surfaces->setNativePosition(pos(), windowFlags().testFlag(Qt::WindowStaysOnTopHint), pressed);
}
void DesktopPet::resetPose()
{
    gestures.reset();
    gestures.setActivity(activity(), direction);
    character->SetExpression(0);
    character->SetMouth({}, false);
    character->ResetPhysics();
    previousRootPosition.reset();
    rootVelocity = {};desktopVelocity={};desktopAcceleration={};
    setRootMotion({}, {});
    updateAvatar(0);
    refresh();
}

QRect DesktopPet::workArea() const
{
    auto *current = QGuiApplication::screenAt(geometry().center());
    auto area = (current ? current : screen())->availableGeometry();
    if (visitActive && visitFloorHalf > 0)
    {
        const int span = std::clamp(qRound(2 * visitFloorHalf * pixelsPerModelUnit() *
                                         RigBridge::HostUnitsPerMetre), 1, area.width());
        area.setLeft(area.center().x() - span / 2);
        area.setWidth(span);
    }
    return area;
}
double DesktopPet::pixelsPerModelUnit() const
{
    return std::max(1, height()) /
           (2 * camera.distance * std::tan(12.5 * std::numbers::pi / 180.) * RigBridge::HostUnitsPerMetre);
}

void DesktopPet::pollWindows(bool force)
{
    if (!surfaces || (!force && surfaceClock.isValid() && surfaceClock.elapsed() < 80))
        return;
    windows = surfaces->snapshot();
    surfaceClock.start();
}

bool DesktopPet::usable(const WindowSurface &w) const
{
    auto *output = QGuiApplication::screenAt(QPoint(w.frame.center().x(), w.frame.top()));
    return output && w.frame.width() >= std::max(70, width() / 3) && w.frame.height() >= 80 &&
           w.frame.top() - output->availableGeometry().top() >= 32;
}

const WindowSurface *DesktopPet::preferredWindow() const
{
    if (visitActive) return nullptr;
    const auto active = std::find_if(windows.cbegin(), windows.cend(),
                                     [](const WindowSurface &w) { return w.active; });
    if (active != windows.cend() && usable(*active))
        return &*active;
    // A foreground surface can be maximized or below an ordinary always-on-top window.
    // Only fall back to frames above it in stacking order, with an exposed top edge.
    for (auto it = windows.cbegin(); it != active; ++it)
    {
        if (!usable(*it))
            continue;
        const QPoint contact(it->frame.center().x(), it->frame.top());
        if (std::none_of(windows.cbegin(), it,
                         [&](const WindowSurface &front) { return front.frame.contains(contact); }))
            return &*it;
    }
    return nullptr;
}

const WindowSurface *DesktopPet::edgeAt(int center, int fromY, int toY) const
{
    if(visitActive)return nullptr;
    const WindowSurface *nearest = nullptr;
    for (auto it = windows.cbegin(); it != windows.cend(); ++it)
    {
        const auto &w = *it;
        if (!usable(w) || center < w.frame.left() || center > w.frame.right() ||
            w.frame.top() < fromY || w.frame.top() > toY)
            continue;
        const QPoint contact(center, w.frame.top());
        if (std::any_of(windows.cbegin(), it,
                        [&](const WindowSurface &front) { return front.frame.contains(contact); }))
            continue;
        if (!nearest || w.frame.top() < nearest->frame.top())
            nearest = &w;
    }
    return nearest;
}

PetActivity DesktopPet::activity() const
{
    if (flight && flight->warp)
        return PetActivity::Idle;
    return !surfaceId.isEmpty() && motion == PetActivity::Idle ? restPose : motion;
}

void DesktopPet::attach(const WindowSurface &w, PetActivity pose, int center)
{
    flight.reset();
    previousRootPosition.reset();
    dropClock.invalidate();
    nextWindowWalk = QRandomGenerator::global()->bounded(20, 61);
    surfaceId = w.id;
    surfaceFrame = w.frame;
    foregroundId = w.id;
    foregroundTime = 0;
    restPose = pose;
    motion = PetActivity::Idle;
    edgeFraction = std::clamp((center - w.frame.x()) / double(w.frame.width()), 0., 1.);
    catchEdges = false;
    setGround(false, 0);
    alignOnWindow();
}

std::optional<QPoint> DesktopPet::alignedWindowPosition(QSize frameSize) const
{
    const auto *output =
        QGuiApplication::screenAt(QPoint(surfaceFrame.center().x(), surfaceFrame.top()));
    if (!output)
        return {};
    const auto area = output->availableGeometry();
    const int left = std::max(surfaceFrame.left(), area.left());
    const int right = std::max(left, std::min(surfaceFrame.right(), area.right()));
    const int margin = std::min(frameSize.width() / 4, (right - left) / 2);
    const int center = std::clamp(surfaceFrame.x() + qRound(surfaceFrame.width() * edgeFraction),
                                  left + margin, right - margin);
    const int anchor = (walking() && !gestures.windowTravelActive())
                           ? frameSize.height()
                           : qRound(frameSize.height() * (restPose == PetActivity::Hang ? .24 : .60));
    return QPoint(center - frameSize.width() / 2, surfaceFrame.top() - anchor);
}

void DesktopPet::alignOnWindow()
{
    if (const auto position = alignedWindowPosition(size()))
    {
        move(*position);
        travel = pos();
    }
}

void DesktopPet::detach()
{
    previousRootPosition.reset();
    flight.reset();
    gestures.clearWindowPose();
    surfaceId.clear();
    const bool gravity = character->DesktopGravityEnabled();
    setGround(gravity, 0);
    motion = gravity ? PetActivity::Fall : PetActivity::Idle;
    travel = pos();
    fallSpeed = 0;
    foregroundTime = 0;
    if (!gravity)
    {
        catchEdges = false;
        dropClock.invalidate();
    }
}

void DesktopPet::chooseWindow(PetActivity pose)
{
    if (visitActive) return;
    if((pose==PetActivity::Hang&&!character->info().capabilities.contains("hang"))||(pose!=PetActivity::Hang&&!character->CanSit()))return;
    gestures.clearWindowPose();
    pollWindows(true);
    if (const auto *target = preferredWindow())
        attach(*target, pose, target->frame.center().x());
}

void DesktopPet::setConversationHandlers(std::function<void()> talk,
                                         std::function<void(bool)> click,
                                         std::function<void(double)> tick, std::function<bool()> busy)
{
    talkHandler = std::move(talk);
    clickHandler = std::move(click);
    conversationTick = std::move(tick);
    conversationBusyHandler = std::move(busy);
}

bool DesktopPet::conversationBusy() const
{
    return conversationBusyHandler && conversationBusyHandler();
}
int DesktopPet::desktopIdleSeconds() const
{
    const auto observed = property("desktopInputIdleSeconds");
    return observed.isValid() ? observed.toInt() : -1;
}

QPoint DesktopPet::speechHead() const
{
    const auto p=frameAnchors.value("head",QPointF(.5,double(frameShape.boundingRect().top())/std::max(1,height())));
    return confirmedGeometry().topLeft()+QPoint(qRound(p.x()*width()),qRound(p.y()*height())+frameOffset);
}

void DesktopPet::approachForBanter(DesktopPet &stationary, int desiredGlobalX)
{
    if (!canPosition || pressed || &stationary == this || visitActive || stationary.visitActive)
        return;
    if (surfaceId != stationary.surfaceId || workArea() != stationary.workArea())
    {
        gestures.clearWindowPose();
        if (stationary.onWindow())
        {
            const WindowSurface target{stationary.surfaceId, stationary.surfaceFrame, false};
            attach(target, PetActivity::Sit, desiredGlobalX);
        }
        else
        {
            detach();
            const auto area = stationary.workArea();
            move(std::clamp(desiredGlobalX - width() / 2, area.left(),
                            std::max(area.left(), area.right() + 1 - width())),
                 area.bottom() + 1 - height());
            motion = PetActivity::Idle;
            travel = pos();
        }
    }
    else if (const int dx = desiredGlobalX - (x() + width() / 2); std::abs(dx) > 2)
        startWalk(dx, std::abs(dx) > height());
}

QString DesktopPet::modelPath() const
{
    return QString::fromStdU16String(character->IdentityPath().u16string());
}
void DesktopPet::stand()
{
    if (flight)
    {
        sparks.clear();
        detach();
    }
    if (!surfaceId.isEmpty())
        detach();
    else
        motion = PetActivity::Idle;
    nextWalk = 15;
    foregroundTime = 0;
}

void DesktopPet::setStayInFullScreen(bool enabled)
{
    if (stayInFullScreen != enabled)
    {
        stayInFullScreen = enabled;
        fullScreenClock.invalidate();
    }
}

void DesktopPet::setVisiting(bool enabled)
{
    if (visitActive == enabled) return;
    visitActive = enabled;
    visitFloorHalf = 0;
    setProperty("visitActive", enabled);
    if (enabled) stand();
}

void DesktopPet::setVisitFloor(double halfMetres)
{
    visitFloorHalf = std::isfinite(halfMetres) && halfMetres > 0 ? halfMetres : 0;
}
void DesktopPet::applyVisibilitySuppression()
{
    const bool suppressed=hiddenForFullScreen;
    if(nativeWayland)
    {
        // Keep the native role mapped while a fullscreen client suppresses it.
        if(surfaces)surfaces->suppressNativePet(suppressed);
        if(suppressed)setInputRegion(QRegion(-2,-2,1,1));
        else
        {
            if(!isVisible())show();
            // Restore the cached input silhouette when fullscreen suppression ends.
            setInputRegion(frameShape);
        }
        update();
    }
    else if(suppressed)
    {
        if(isVisible())hide();
    }
    else if(!isVisible())show();
    timer.setInterval(hiddenForFullScreen?250:frameInterval);
}
void DesktopPet::pollDesktopIdle(double dt)
{
    if(surfaces&&(idleCheck-=dt)<=0)
    {
        idleCheck=2;
        const int idle=surfaces->idleSeconds();
        setProperty("desktopInputIdleSeconds",idle);
    }
    const auto current = activity();
    const bool resting = current == PetActivity::Idle || current == PetActivity::Sit ||
                         current == PetActivity::Hang || current == PetActivity::Lie;
    const bool still = resting && !flight && !pressed && !menu->isVisible() &&
                       !gestures.playingOpenedMotion() && !conversationBusy() &&
                       !property("banterActive").toBool();
    character->SetDozing(!dozeDisabled && still && desktopIdleSeconds() >= 300);
}
void DesktopPet::setMotionBlur(bool enabled)
{
    renderOptions.motionBlur=enabled;
}
void DesktopPet::setQuality(bool selfShadow, int samples)
{
    renderOptions.selfShadow=selfShadow;renderOptions.samples=samples;
}
void DesktopPet::setSupersampling(int factor)
{
    supersample=std::clamp(factor,1,4);
}
void DesktopPet::setPhysicsFilter(int level)
{
    character->SetPhysicsFilter(level);
}
void DesktopPet::setPhysicsQuality(int fps, int iterations)
{
    character->SetPhysicsQuality(fps, iterations);
}
void DesktopPet::setDrawingOptions(int azimuth, int elevation, int maximumTextureSize,
                                   float outlineScale)
{
    sunAzimuth = std::clamp(azimuth, -180, 180);
    sunElevation = std::clamp(elevation, 5, 90);
    renderOptions.maximumTextureSize=maximumTextureSize;renderOptions.outlineScale=outlineScale;
}

void DesktopPet::setPetOptions(int pixels, int fps, bool alwaysOnTop, bool physics, bool blink,
                               bool breath, bool look, bool noDoze)
{
    dozeDisabled = noDoze;
    if (dozeDisabled)
        character->SetDozing(false);
    blinkEnabled = blink;
    breathEnabled = breath;
    lookEnabled = look;
    frameInterval = std::max(1, 1000 / std::clamp(fps, 5, 120));
    if (timer.isActive())
        timer.setInterval(frameInterval);
    if (physics != character->PhysicsEnabled())
        character->SetPhysics(physics);
    const int h = std::clamp(pixels, 50, 24000);
    const bool shown = isVisible();
    const QPoint soles(x() + width() / 2, y() + height());
    if (windowFlags().testFlag(Qt::WindowStaysOnTopHint) != alwaysOnTop)
    {
        setWindowFlag(Qt::WindowStaysOnTopHint, alwaysOnTop);
        if (shown)
            show();
    }
    resize(std::max(1, h * 4 / 5), h);
    if (canPosition)
        move(soles.x() - width() / 2, soles.y() - h);
    if (!surfaceId.isEmpty())
        alignOnWindow();
}

void DesktopPet::setScaleReference(int baseHeight, int percent)
{
    scaleBaseHeight = std::clamp(baseHeight, 100, 4000);
    scalePercent = std::clamp(percent, 50, 600);
}

void DesktopPet::startWalk(int requestedDistance, bool run)
{
    const bool gaitAvailable = character->CanWalk() || gestures.windowTravelActive() ||
                               !gestures.files(run ? VmdUse::Run : VmdUse::Walk).empty();
    if (!canPosition || !gaitAvailable || motion == PetActivity::Held ||
        motion == PetActivity::Fall)
        return;
    const QRect range = surfaceId.isEmpty() ? workArea() : surfaceFrame;
    const int left = range.left();
    const int right = std::max(left, range.right() + 1 - width());
    const int distance = requestedDistance ? std::abs(std::clamp(requestedDistance, -10000, 10000))
                                           : QRandomGenerator::global()->bounded(70, 210);
    direction =
        requestedDistance ? (requestedDistance > 0 ? 1 : -1) : (x() - left < right - x() ? 1 : -1);
    walkTarget = std::clamp(x() + direction * distance, left, right);
    travel = pos();
    motion = run ? PetActivity::Run : PetActivity::Walk;
}

void DesktopPet::spawnSparks(bool arriving, bool ring)
{
    const std::array<QColor, 4> colors = {QColor("#a6f2ff"), QColor(Qt::white), QColor("#ffbfeb"),
                                          QColor("#ffeb8c")};
    auto random = [](double lo, double hi) {
        return lo + (hi - lo) * QRandomGenerator::global()->generateDouble();
    };
    for (int i = 0; i < (ring ? 60 : 170); ++i)
    {
        const double kind = random(0, 1), y = ring ? random(0, .04) : random(.05, .95);
        Spark s{};
        s.age = ring ? 0 : -random(0, .12);
        s.life = ring ? random(.5, .8) : random(.35, .55);
        s.angle = random(0, 2 * std::numbers::pi);
        s.turn = random(1., 2.2) * std::numbers::pi * (arriving ? -1. : 1.) * (ring ? .25 : 1.);
        s.r0 = arriving ? random(.55, .8) : random(0, .2);
        s.r1 = arriving ? random(0, .15) : random(.45, .75);
        s.y0 = arriving ? y + random(-.15, .35) : y;
        s.y1 = ring ? y : arriving ? y : std::min(1.2, y + random(.2, .5));
        s.size = kind < .35 ? random(.007, .014) : kind < .9 ? random(.018, .04) : random(.06, .09);
        s.spin = random(-6, 6);
        s.twinkle = random(14, 30);
        s.color = colors[size_t(QRandomGenerator::global()->bounded(4))];
        s.arriving = arriving;
        sparks.push_back(s);
    }
}
void DesktopPet::beginFlight(const WindowSurface &w)
{
    const double x0 = x() + width() * .5;
    const double y0 = onWindow() ? surfaceFrame.top() : y() + height();
    const double dx = w.frame.center().x() - x0, rise = y0 - w.frame.top();
    Flight trip;
    trip.id = w.id;
    trip.from = {x0, y0};
    trip.rest = supportedRestPose();
    trip.warp = std::abs(dx) >= .8 * height() || rise >= .6 * height();
    trip.gravity = height() * 122.5 / 20.;
    const double apex =
        std::min(y0, double(w.frame.top())) -
        std::clamp(.25 * height() + .1 * std::abs(dx), .15 * height(), .8 * height());
    const double up = std::sqrt(2 * (y0 - apex) / trip.gravity);
    trip.velocity = -trip.gravity * up;
    trip.duration = trip.warp ? 1.05 : up + std::sqrt(2 * (w.frame.top() - apex) / trip.gravity);
    surfaceId.clear();
    motion = PetActivity::Jump;
    flight = trip;
    setGround(false, 0);
    if (trip.warp)
    {
        sparks.clear();
        spawnSparks(false);
        character->ResetPhysics();
    }
}
void DesktopPet::fly(double dt)
{
    auto &f = *flight;
    f.age += dt;
    const auto it = std::find_if(windows.begin(), windows.end(),
                                 [&](const WindowSurface &w) { return w.id == f.id; });
    if (it == windows.end() || !usable(*it))
    {
        sparks.clear();
        detach();
        return;
    }
    const double phase = std::min(1., f.age / f.duration);
    QPointF foot;
    if (f.warp)
    {
        if (!f.arrived && f.age >= .5)
        {
            f.arrived = true;
            sparks.clear();
            spawnSparks(true);
        }
        foot = f.arrived ? QPointF(it->frame.center().x(), it->frame.top()) : f.from;
    }
    else
        foot = {std::lerp(f.from.x(), double(it->frame.center().x()), phase),
                std::lerp(f.from.y(), double(it->frame.top()), phase) -
                    .5 * f.gravity * f.duration * f.duration * phase * (1 - phase)};
    move(qRound(foot.x() - width() * .5), qRound(foot.y() - height()));
    if (phase >= 1)
    {
        if (f.warp)
        {
            camera.yaw = 0;
            spawnSparks(false, true);
        }
        else
            gestures.land(float((f.velocity + f.gravity * f.duration) * 20 / height()));
        const auto rest = f.rest;
        flight.reset();
        attach(*it, rest, it->frame.center().x());
    }
}
void DesktopPet::drawFlight(QImage &image, QRegion &shape)
{
    const bool warp = flight && flight->warp;
    if (!warp && sparks.empty())
        return;
    double scale = 1.;
    if (warp)
    {
        const double t =
            std::clamp(flight->arrived ? (flight->age - .5) / .55 : flight->age / .5, 0., 1.);
        const double eased = t * t * (3. - 2. * t);
        scale = std::max(.001, flight->arrived ? eased : 1. - eased);
    }
    QImage composed(image.size(), QImage::Format_ARGB32_Premultiplied);
    composed.fill(Qt::transparent);
    QPainter p(&composed);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(double(image.width()) / width(), double(image.height()) / height());
    p.save();
    const auto pivot = shape.boundingRect().center();
    p.translate(pivot);
    p.scale(scale, scale);
    p.translate(-pivot);
    p.drawImage(rect().translated(0, frameOffset), image);
    p.restore();
    for (const auto &s : sparks)
    {
        if (s.age < 0 || s.age >= s.life)
            continue;
        const double k = s.age / s.life,
                     e = s.arriving ? k * k * (3 - 2 * k) : 1 - std::pow(1 - k, 3);
        const double radius = std::lerp(s.r0, s.r1, e) * height(), theta = s.angle + s.turn * e;
        const double flare = .5 + .5 * std::sin(s.twinkle * s.age + s.angle);
        const double alpha =
            std::min(1., k * 8) * std::min(1., (1 - k) * 2.5) * (.35 + .65 * flare * flare * flare);
        auto color = s.color;
        color.setAlphaF(float(alpha));
        const double r = s.size * height() * .5;
        p.save();
        p.translate(width() * .5 + radius * std::cos(theta),
                    height() * (1 - std::lerp(s.y0, s.y1, e)));
        p.rotate(s.age * s.spin * 180 / std::numbers::pi);
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawPolygon(QPolygonF{{0, -r},
                                {r * .18, -r * .18},
                                {r, 0},
                                {r * .18, r * .18},
                                {0, r},
                                {-r * .18, r * .18},
                                {-r, 0},
                                {-r * .18, -r * .18}});
        p.restore();
    }
    p.end();
    image = std::move(composed);
    frameOffset = 0;
    shape = silhouette(image, size());
}
void DesktopPet::avoidCursor(double dt)
{
    avoidCooldown -= dt;
    if (character->Dozing()) return;
    if (avoidCooldown > 0 || surfaceId.isEmpty() || motion != PetActivity::Idle ||
        restPose != PetActivity::Sit || !autoWalk->isChecked() ||
        gestures.blocksAutomaticTravel())
        return;
    const QPoint cursor = surfaces->nativeCursor().value_or(QCursor::pos());
    if (!surfaceFrame.contains(cursor) || !frameShape.contains(cursor - confirmedGeometry().topLeft()))
        return;
    const int center = x() + width() / 2, delta = qRound(height() * .30);
    int away = cursor.x() < center ? delta : -delta;
    if (center + away < surfaceFrame.left() + width() / 4 ||
        center + away > surfaceFrame.right() - width() / 4)
        away = -away;
    startWalk(away);
    avoidCooldown = 1.5;
}

void DesktopPet::advanceMotion(double dt, double elapsed)
{
    if (!canPosition)
        return;
    pollWindows();
    for (auto &spark : sparks)
        spark.age += dt;
    sparks.removeIf([](const Spark &s) { return s.age >= s.life; });
    if (pressed || menu->isVisible())
        return;
    const bool gravity = character->DesktopGravityEnabled();
    if (!gravity && motion == PetActivity::Fall)
    {
        motion = PetActivity::Idle;
        travel = pos();
        fallSpeed = 0;
        catchEdges = false;
        dropClock.invalidate();
        setGround(false, 0);
    }
    if (flight)
    {
        fly(dt);
        return;
    }
    if (dropClock.isValid())
    {
        if (dropClock.elapsed() <= 450)
        {
            if (catchDrop())
                return;
        }
        else
            dropClock.invalidate();
    }
    if (!surfaceId.isEmpty())
    {
        const auto it = std::find_if(windows.cbegin(), windows.cend(),
                                     [this](const WindowSurface &w) { return w.id == surfaceId; });
        if (it == windows.cend() || !usable(*it))
            detach();
        else
        {
            if (surfaceFrame != it->frame && walking())
                motion = PetActivity::Idle;
            surfaceFrame = it->frame;
            if (!walking())
                alignOnWindow();
        }
    }
    const auto *candidate = preferredWindow();
    if (!candidate || candidate->id != foregroundId)
    {
        foregroundId = candidate ? candidate->id : QString{};
        foregroundTime = 0;
    }
    const bool freeToMove =
        !character->Dozing() && !gestures.blocksAutomaticTravel() && gestures.idleAtBreak();
    if (candidate && autoPerch->isEnabled() && autoPerch->isChecked() && motion == PetActivity::Idle &&
        surfaceId != candidate->id)
    {
        foregroundTime += elapsed;
        if (foregroundTime >= 2 && freeToMove)
        {
            beginFlight(*candidate);
            return;
        }
    }
    if (!surfaceId.isEmpty() && motion == PetActivity::Idle && autoWalk->isChecked() &&
        !character->Dozing() && !gestures.blocksAutomaticTravel())
    {
        nextWindowWalk -= dt;
        if (nextWindowWalk <= 0)
        {
            nextWindowWalk = QRandomGenerator::global()->bounded(20, 61);
            if (gestures.startWindowTravel(restPose))
                startWalk();
        }
    }
    avoidCursor(dt);
    const QRect area = workArea();
    const int floor = area.bottom() + 1 - height();
    const int right = std::max(area.left(), area.right() + 1 - width());
    if (gravity && surfaceId.isEmpty() && motion != PetActivity::Fall && y() != floor)
        detach();
    if (motion == PetActivity::Fall)
    {
        const int oldFeet = y() + height();
        fallSpeed += 98 * pixelsPerModelUnit() * dt;
        travel.setY(std::min(double(floor), travel.y() + fallSpeed * dt));
        if (catchEdges)
        {
            if (const auto *w = edgeAt(x() + width() / 2, oldFeet, qRound(travel.y()) + height()))
            {
                attach(*w, PetActivity::Sit, x() + width() / 2);
                return;
            }
        }
        move(std::clamp(qRound(travel.x()), area.left(), right), qRound(travel.y()));
        if (travel.y() >= floor)
        {
            gestures.land(float(fallSpeed / pixelsPerModelUnit()));
            fallSpeed = 0;
            motion = PetActivity::Idle;
            catchEdges = false;
        }
    }
    else if (walking())
    {
        const QRect range = surfaceId.isEmpty() ? area : surfaceFrame;
        walkTarget = std::clamp(walkTarget, double(range.left()),
                                double(std::max(range.left(), range.right() + 1 - width())));
        const float custom = gestures.travelSpeed();
        const double step =
            dt * height() * (custom < 0 ? (motion == PetActivity::Run ? .55 : .19) : custom / 20.);
        const int edgeY = gestures.windowTravelActive()
                              ? qRound(height() * (restPose == PetActivity::Hang ? .24 : .60))
                              : height();
        const double remaining = walkTarget - travel.x();
        travel.rx() += std::clamp(remaining, -step, step);
        if (!surfaceId.isEmpty())
            edgeFraction = (travel.x() + width() * .5 - range.x()) / range.width();
        move(qRound(travel.x()), surfaceId.isEmpty() ? (gravity ? floor : y()) : range.top() - edgeY);
        if (std::abs(remaining) <= step)
        {
            motion = PetActivity::Idle;
            nextWalk = QRandomGenerator::global()->bounded(12, 28);
        }
    }
    else if (autoWalk->isChecked() && freeToMove && surfaceId.isEmpty())
    {
        nextWalk -= dt;
        if (nextWalk <= 0)
        {
            nextWalk = 15;
            startWalk();
        }
    }
}

void DesktopPet::updateClipFrame()
{
    const float reach = gestures.centerReach();
    const bool framing = reach > 0 || gestures.playing();
    const int normal = std::max(1, height() * 4 / 5);
    const QRect area = workArea();
    const int limit = std::max(normal, area.width());
    int needed = normal;
    if (reach > 0)
        needed = std::max(needed, std::min(limit, normal + qRound(2 * reach * pixelsPerModelUnit())));
    if (framing)
        if (auto *native = dynamic_cast<mmp::Character *>(character.get()))
        {
            const auto bounds = native->Bounds();
            const float margin = .07f * std::max(1.f, bounds.hi.y - bounds.lo.y);
            const double half = (std::max(std::abs(bounds.lo.x), std::abs(bounds.hi.x)) + margin) *
                                pixelsPerModelUnit();
            needed = std::max(needed, std::min(limit, qRound(2 * half)));
        }
    if (framing)
    {
        if (needed > motionFrameWidth)
            // Grow in coarse steps to avoid reallocating the native backing store on every tick.
            motionFrameWidth = std::max(needed, std::min(limit, motionFrameWidth + 128));
    }
    else
        motionFrameWidth = 0;
    int desired = std::max(1, framing ? motionFrameWidth : normal);
    if (x11InputWindow && desired < width())
    {
        // XWayland can clip the old pixels at the new width before shifting
        // them. Keep the painted silhouette inside that width on each step.
        const int paintedRight = frameShape.boundingRect().right() + 2;
        desired = std::max(desired, std::min(width() - 2, paintedRight));
    }
    if (desired == width())
        return;
    const QSize frameSize(desired, height());
    if (!canPosition)
    {
        resize(frameSize);
        return;
    }
    const QPoint centered(x() + width() / 2 - desired / 2, y());
    const QPoint topLeft = surfaceId.isEmpty() ? centered : alignedWindowPosition(frameSize).value_or(centered);
    setGeometry(QRect(topLeft, frameSize));
    if (x11InputWindow)
        WindowSurfaces::waitForX11FrameSize(*windowHandle());
    travel = pos();
}

mmp::sdk::RenderRequest DesktopPet::renderRequest() const
{
    auto r=renderOptions;r.logicalSize=size();r.dpr=devicePixelRatioF();r.desktopPosition=confirmedGeometry().topLeft();
    r.yaw=visitActive?0:camera.yaw;r.height=camera.height;r.distance=camera.distance;r.pan=camera.pan;
    r.lightAzimuth=sunAzimuth;r.lightElevation=sunElevation;
    if(!surfaceId.isEmpty()&&(motion==PetActivity::Idle||gestures.windowTravelActive()))
        r.supportMode=(gestures.customWindowPose()?QString("custom-"):QString())+(restPose==PetActivity::Hang?"hang":"sit");
    return r;
}
QRegion DesktopPet::renderFrame(const mmp::sdk::AvatarRef &avatar,QImage &image,mmp::sdk::AvatarFrame &result)
{
    auto request=renderRequest();
    const QSize output=request.pixelSize();
    // Render the desktop frame at a higher resolution and downsample it. Avatars
    // receive the scaled size through RenderRequest::pixelSize(); anchors and the
    // input region stay in logical pixels, so only the backing image changes.
    int factor=supersample;
    constexpr qint64 budget=qint64(16)*1024*1024;
    while(factor>1&&qint64(output.width())*output.height()*factor*factor>budget)--factor;
    if(factor>1&&!output.isEmpty()){
        request.dpr*=factor;
        request.maximumPixels=quint64(output.width())*output.height()*factor*factor;
        request.maximumPixelSize=QSize(output.width()*factor,output.height()*factor);
    }
    result=avatar->render(request);image=result.image;
    if(factor>1&&!image.isNull()&&image.size()!=output)
        image=image.scaled(output,Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
    result.image=image;
    if(!result.error.isEmpty())throw std::runtime_error(result.error.toStdString());
    if(image.isNull()||!image.hasAlphaChannel())throw std::runtime_error("The desktop renderer returned no transparent frame.");
    auto shape=silhouette(image,size());
    if(!result.inputRegion.isEmpty())shape&=result.inputRegion;
    if(shape.isEmpty())throw std::runtime_error("The desktop character rendered no visible pixels.");
    return shape;
}
void DesktopPet::validateFrame(const mmp::sdk::AvatarRef &candidate)
{
    if(!candidate)throw std::invalid_argument("missing candidate avatar");
    QImage image;mmp::sdk::AvatarFrame result;renderFrame(candidate,image,result);
}
void DesktopPet::refresh()
{
    const bool perched=!surfaceId.isEmpty()&&(motion==PetActivity::Idle||gestures.windowTravelActive());
    QImage next;mmp::sdk::AvatarFrame result;auto shape=renderFrame(character,next,result);frameAnchors=result.anchors;
    if(perched){
        const int desired=surfaceFrame.top()-y();
        const QString mode=restPose==PetActivity::Hang?"hang":"sit";
        const QString key=gestures.customWindowPose()?"authored-support":mode;
        const auto anchor=frameAnchors.value("support",frameAnchors.value(key,QPointF(.5,double(shape.boundingRect().top()+qRound(shape.boundingRect().height()*(restPose==PetActivity::Hang?.18:.57)))/height())));
        frameOffset=desired-qRound(anchor.y()*height());
    }else if(frameAnchors.contains("ground"))frameOffset=height()-qRound(frameAnchors.value("ground").y()*height());
    else frameOffset=rect().bottom()-shape.boundingRect().bottom();
    shape.translate(0,frameOffset);shape&=rect();drawFlight(next,shape);
    if(perched&&restPose==PetActivity::Hang)shape-=surfaceFrame.translated(-pos());
    if(shape.isEmpty())shape=QRegion(-2,-2,1,1);
    frame=std::move(next);frameShape=shape;if(hiddenForFullScreen)shape=QRegion(-2,-2,1,1);
    setInputRegion(shape);update();
}
void DesktopPet::updateAvatar(double dt)
{
    auto input=character->input();
    switch(activity()){case PetActivity::Sit:input.activity="sit";break;case PetActivity::Hang:input.activity="hang";break;case PetActivity::Lie:input.activity="lie";break;case PetActivity::Walk:input.activity="walk";break;case PetActivity::Run:input.activity="run";break;case PetActivity::Held:input.activity="held";break;case PetActivity::Fall:input.activity="fall";break;case PetActivity::Jump:input.activity="jump";break;default:input.activity="idle";}
    input.direction=direction;input.desktopVelocity=desktopVelocity;input.desktopAcceleration=desktopAcceleration;
    if(auto*h=character->humanoid())
    {
        character->SetInput(input);
        h->Update(dt,[this](RigBridge&r,RigPose&p,double step){gestures.apply(r,p,step);});
    }
    else character->advance(dt,input);
}
PetActivity DesktopPet::supportedRestPose(){
    if(!character->humanoid())return character->CanSit()?PetActivity::Sit:PetActivity::Hang;
    const auto pose=gestures.chooseRestPose();
    if(pose==PetActivity::Hang&&!character->info().capabilities.contains("hang"))return PetActivity::Sit;
    if(pose!=PetActivity::Hang&&!character->CanSit())return PetActivity::Hang;
    return pose;
}
void DesktopPet::setGround(bool enabled,float height){if(auto*h=character->humanoid())h->SetGround(enabled,height);}
void DesktopPet::setRootMotion(Vec3 v,Vec3 a){if(auto*h=character->humanoid())h->SetRootMotion(v,a);}

QRegion DesktopPet::inputRegion() const
{
    if (nativeWayland && windowHandle())
        return windowHandle()->mask();
    return x11InputWindow ? x11InputShape : mask();
}

void DesktopPet::setInputRegion(const QRegion &shape)
{
    if (nativeWayland)
    {
        // QWidget masks also clip backing-store repaints. Wayland only applies
        // them to input, leaving old pixels visible outside a changed silhouette.
        // Keep the widget unmasked so paintEvent clears the entire frame, and
        // apply click-through to the native window separately.
        if (!windowHandle()) create();
        if (windowHandle()->mask() != shape) windowHandle()->setMask(shape);
        return;
    }
    if (QGuiApplication::platformName() == QStringLiteral("xcb"))
    {
        const WId id = winId();
        const qreal scale = windowHandle()->devicePixelRatio();
        if (id == x11InputWindow && scale == x11InputScale && shape == x11InputShape)
            return;
        if (WindowSurfaces::setX11InputRegion(*windowHandle(), shape, id != x11InputWindow))
        {
            x11InputWindow = id;
            x11InputScale = scale;
            x11InputShape = shape;
            return;
        }
    }
    if (mask() != shape)
        setMask(shape);
}

void DesktopPet::updateRootMotion(double elapsed)
{
    const auto physical = confirmedGeometry();
    // A posture change on a ledge also moves its top-level window. Measure the
    // character's support point so only displacement of the desktop frame adds inertia.
    const int anchor = onWindow() ? surfaceFrame.top() - y() : height();
    const QPoint current(physical.center().x(), physical.y() + anchor);
    if (!canPosition || (flight && flight->warp) || elapsed <= 0 ||
        previousRootSize != physical.size() || !previousRootPosition)
    {
        rootVelocity = {};desktopVelocity={};desktopAcceleration={};
        previousRootPosition.reset();
        if (canPosition && !(flight && flight->warp))
            previousRootPosition = current;
        previousRootSize = physical.size();
        setRootMotion({}, {});
        gestures.setCarryVelocity(0, 0);
        return;
    }
    // Orthogonal displacement at the subject plane: vertical field of view is 25°.
    // Global QWidget coordinates and the camera viewport are both in logical pixels.
    const double unitsPerPixel = 1 / pixelsPerModelUnit();
    const QPoint delta = current - *previousRootPosition;
    previousRootPosition = current;
    const QPointF measured(delta.x() * unitsPerPixel / elapsed,
                           -delta.y() * unitsPerPixel / elapsed);
    const QPointF before = rootVelocity;
    rootVelocity += (measured - before) * (1 - std::exp(-elapsed / .08));
    auto acceleration = (rootVelocity - before) / elapsed;
    if (motion == PetActivity::Fall || motion == PetActivity::Jump)
        acceleration = {0, -98};
    desktopVelocity={rootVelocity.x()/unitsPerPixel,-rootVelocity.y()/unitsPerPixel};
    desktopAcceleration={acceleration.x()/unitsPerPixel,-acceleration.y()/unitsPerPixel};
    setRootMotion({float(rootVelocity.x()), float(rootVelocity.y()), 0},
                             {float(std::clamp(acceleration.x(), -294., 294.)),
                              float(std::clamp(acceleration.y(), -294., 294.)), 0});
    if (motion == PetActivity::Held)
        gestures.setCarryVelocity(float(rootVelocity.x()), float(rootVelocity.y()));
}

void DesktopPet::tick()
{
    const double elapsed = clock.restart() / 1000.;
    const double dt = std::clamp(elapsed, 0., .1);
    // Keep polling even while the compositor has unmapped a suppressed pet.
    if ((isVisible() || hiddenForFullScreen) &&
        (!fullScreenClock.isValid() || fullScreenClock.elapsed() >= 400))
    {
        fullScreenClock.start();
        const bool suppress = !stayInFullScreen && surfaces && surfaces->fullScreenActive();
        if (suppress != hiddenForFullScreen)
        {
            hiddenForFullScreen = suppress;
            applyVisibilitySuppression();
        }
    }
    if (!visibleOnDesktop())
    {
        previousRootPosition.reset();
        return;
    }
    try
    {
        syncNativePlacement();
        advanceMotion(dt, elapsed);
        updateRootMotion(elapsed);
        const float blend = float(1 - std::exp(-6 * dt));
        stride += ((walking() ? 1.f : 0.f) - stride) * blend;
        if (flight && flight->warp)
        {
            const double t =
                std::clamp(flight->arrived ? (flight->age - .5) / .55 : flight->age / .5, 0., 1.);
            camera.yaw = float(flight->arrived ? -720 * (1 - t) * (1 - t) : 720 * t * t);
        }
        else
            camera.yaw += (direction * 66.f * stride - camera.yaw) * blend;
        if (canPosition)
        {
            const QPoint cursor = surfaces->nativeCursor().value_or(QCursor::pos());
            cursorIdle = cursor == lastCursor ? cursorIdle + dt : 0;
            lastCursor = cursor;
            const QPoint relative = cursor - confirmedGeometry().center();
            character->SetLookTarget(-relative.x() * .001f, -relative.y() * .001f,
                                     cursorIdle < 8 && !gestures.headBusy());
        }
        pollDesktopIdle(dt);
        if (conversationTick)
            // Speech and companion turn delays follow wall time, even at low FPS.
            // The capped delta above is only for motion and physics integration.
            conversationTick(elapsed);
        character->SetProcedural(blinkEnabled && !gestures.faceBusy(), breathEnabled, lookEnabled);
        gestures.setActivity(activity(), direction);
        gestures.setAuthoredIdle(character->HasClips());
        updateAvatar(dt);
        updateClipFrame();
        refresh();
        if (nativeWayland && canPosition)
            surfaces->setNativePosition(pos(), windowFlags().testFlag(Qt::WindowStaysOnTopHint),
                                        pressed);
        if (timer.interval() != frameInterval)
            timer.setInterval(frameInterval);
    }
    catch (const std::exception &error)
    {
        if (timer.interval() == frameInterval)
            qWarning() << "Desktop pet:" << error.what();
        timer.setInterval(1000);
    }
}

void DesktopPet::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(rect(), Qt::transparent);
    if (hiddenForFullScreen)
        return;
    painter.setClipRegion(frameShape);
    painter.drawImage(rect().translated(0, frameOffset), frame);
}
QImage DesktopPet::albumFrame() const
{
    if (frame.isNull()) return {};
    QImage visible(frame.size(), QImage::Format_RGBA8888);
    visible.fill(Qt::transparent);
    if (hiddenForFullScreen) return visible;
    QPainter painter(&visible);
    painter.scale(double(frame.width()) / width(), double(frame.height()) / height());
    painter.setClipRegion(frameShape.translated(0, -frameOffset));
    painter.drawImage(rect(), frame);
    return visible;
}

DesktopPet::VisitFrame DesktopPet::visitFrame() const
{
    VisitFrame result;
    const double ratio = std::min({1., 480. / std::max(1, height()),
                                  2048. / std::max(1, width())});
    const QSize captureSize(std::max(1, qRound(width() * ratio)),
                            std::max(1, qRound(height() * ratio)));
    result.image = albumFrame().scaled(captureSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                       .convertToFormat(QImage::Format_ARGB32_Premultiplied);
    result.geometry = albumGeometry();
    const auto ground = frameAnchors.value("ground", QPointF(.5, double(height() - frameOffset) / height()));
    result.feet = {ground.x() * width(), ground.y() * height()};
    result.head = speechHead() - result.geometry.topLeft();
    result.pixelsPerMetre = pixelsPerModelUnit() * RigBridge::HostUnitsPerMetre;
    return result;
}

QImage DesktopPet::visitPortrait() const
{
    auto source = visitFrame();
    source.head = {source.head.x() * source.image.width() / std::max(1, source.geometry.width()),
                   source.head.y() * source.image.height() / std::max(1, source.geometry.height())};
    try
    {
        auto request = renderRequest();
        request.logicalSize = {std::max(1, qRound(2048. * width() / height())), 2048};
        request.dpr = 1;
        request.yaw = 0;
        const auto result = character->render(request);
        if (result.error.isEmpty() && !result.image.isNull() && result.image.hasAlphaChannel())
        {
            const auto head = result.anchors.value("head", QPointF(.5, .15));
            source.image = result.image;
            source.head = {head.x() * source.image.width(), head.y() * source.image.height()};
        }
    }
    catch (const std::exception &)
    {
        // Portrait quality must not prevent a visit when a provider rejects larger frames.
    }
    if (source.image.isNull()) return {};
    const int side = std::max(8, source.image.height() / 4);
    return source.image.copy(QRect(qRound(source.head.x() - side * .5),
                                   qRound(source.head.y()), side, side))
        .scaled(256, 256, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
        .convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

void DesktopPet::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return QWidget::mousePressEvent(event);
    character->SetDozing(false);
    idleCheck = 0;
    setProperty("desktopInputIdleSeconds", 0);
    nextWalk = 15;
    pressGlobal = nativeWayland && canPosition && event->spontaneous()
                      ? confirmedGeometry().topLeft() + event->position().toPoint()
                      : pointerPosition(event);
    dropClock.invalidate();
    dragged = false;
    pressed = true;
    nativePointerDrag = nativeWayland && event->spontaneous();
    pressOffset = event->position().toPoint();
    setCursor(Qt::ClosedHandCursor);
    event->accept();
}

void DesktopPet::mouseMoveEvent(QMouseEvent *event)
{
    if (!pressed || !(event->buttons() & Qt::LeftButton))
        return QWidget::mouseMoveEvent(event);
    const QPoint offset = nativePointerDrag ? event->position().toPoint() - pressOffset
                                            : pointerPosition(event) - pressGlobal;
    if (!dragged && offset.manhattanLength() < QApplication::startDragDistance())
        return;
    dragged = true;
    clickTimer.stop();
    flight.reset();
    sparks.clear();
    motion = PetActivity::Held;
    surfaceId.clear();
    setGround(true, 0);
    if (canPosition)
        move(pointerPosition(event) - pressOffset);
    else if ((event->position().toPoint() - pressOffset).manhattanLength() >=
             QApplication::startDragDistance())
    {
        // Wayland compositors own top-level positions and can consume the final button release.
        if (windowHandle()->startSystemMove())
        {
            motion = PetActivity::Idle;
            pressed = false;
            unsetCursor();
        }
    }
    event->accept();
}

bool DesktopPet::catchDrop()
{
    if(visitActive)return false;
    if(!character->CanSit()&&!character->info().capabilities.contains("hang"))return false;
    const int radius = std::clamp(height() / 10, 16, 42);
    if (mmpSurfaceLog().isDebugEnabled())
    {
        qCDebug(mmpSurfaceLog) << "Checking drop at" << droppedPointer << "feet" << droppedSoles
                                 << "pet" << confirmedGeometry();
        for (const auto &w : windows)
            qCDebug(mmpSurfaceLog) << w.id << w.frame << "active" << w.active;
    }
    for (const auto &point : {droppedPointer, droppedSoles})
    {
        if (const auto *w = edgeAt(point.x(), point.y() - radius, point.y() + radius))
        {
            gestures.clearWindowPose();
            attach(*w, PetActivity::Sit, point.x());
            return true;
        }
    }
    return false;
}

void DesktopPet::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return QWidget::mouseReleaseEvent(event);
    unsetCursor();
    if (pressed)
    {
        pressed = false;
        if (motion == PetActivity::Held)
            motion = PetActivity::Idle;
        if (dragged && canPosition)
        {
            if (!character->DesktopGravityEnabled())
            {
                detach();
                event->accept();
                return;
            }
            pollWindows(true);
            droppedPointer = pointerPosition(event);
            droppedSoles = {x() + width() / 2, y() + height()};
            if (!catchDrop())
            {
                // A compositor may still be publishing a just-restored window as the user drops.
                dropClock.start();
                detach();
                catchEdges = true;
            }
        }
        else if (!dragged)
        {
            const auto body = frameShape.boundingRect();
            pendingClickHead = pressOffset.y() < body.top() + body.height() / 3;
            clickTimer.start(QApplication::doubleClickInterval());
        }
    }
    event->accept();
}

void DesktopPet::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return QWidget::mouseDoubleClickEvent(event);
    clickTimer.stop();
    pressed = false;
    motion = PetActivity::Idle;
    unsetCursor();
    if (talkHandler)
        talkHandler();
    event->accept();
}

void DesktopPet::wheelEvent(QWheelEvent *event)
{
    wheelSteps += event->angleDelta().y() ? event->angleDelta().y() / 120.
                                        : event->pixelDelta().y() / 60.;
    const int steps = int(wheelSteps);
    wheelSteps -= steps;
    if (!steps)
    {
        event->accept();
        return;
    }
    scalePercent = std::clamp(scalePercent + steps * 10, 50, 600);
    if (scaleChanged)
    {
        scaleChanged(scalePercent);
        event->accept();
        return;
    }
    const int h = scaleBaseHeight * scalePercent / 100;
    const QPoint oldSoles(x() + width() / 2, y() + height());
    resize(std::max(1, h * 4 / 5), h);
    if (canPosition)
    {
        move(oldSoles.x() - width() / 2, oldSoles.y() - h);
        travel = pos();
        if (!surfaceId.isEmpty())
            alignOnWindow();
    }
    event->accept();
}

void DesktopPet::contextMenuEvent(QContextMenuEvent *event)
{
    menu->popup(event->globalPos());
    event->accept();
}
} // namespace mmp::qtapp
