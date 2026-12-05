// SPDX-License-Identifier: GPL-3.0-only
#include "DesktopPet.hpp"
#include "QtTestSupport.hpp"
#include "services/Visits.hpp"
#include <QAction>
#include <QApplication>
#include <QImage>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QScreen>
#include <QSettings>
#include <QTimer>
#include <cstdio>
#include <mmp/sdk/Avatar.hpp>

using namespace mmp::qtapp;
using namespace mmptest;

namespace
{
class SoftwareAvatar final : public mmp::sdk::Avatar
{
  public:
    explicit SoftwareAvatar(bool sits=false):sits(sits){}
    bool sits=false;
    int largestFrameHeight = 0;
    mmp::sdk::AvatarInfo info() const override
    {
        QSet<QString> capabilities{"walk"};if(sits)capabilities.insert("sit");
        return {"fixture.software", "软件角色", QUrl::fromLocalFile("/fixture/avatar"), capabilities, {}};
    }
    mmp::sdk::AvatarFrame render(const mmp::sdk::RenderRequest &request) override
    {
        QImage image(request.pixelSize(), QImage::Format_ARGB32_Premultiplied);
        largestFrameHeight = std::max(largestFrameHeight, image.height());
        image.fill(Qt::transparent);
        for (int y = image.height() / 3; y < image.height() * 5 / 6; ++y)
            for (int x = image.width() / 3; x < image.width() * 2 / 3; ++x)
                image.setPixelColor(x, y, QColor(80, 180, 220, 200));
        return {image, {}, {{"ground", {.5, 5. / 6}}, {"head", {.5, 1. / 3}}}, 0, {}};
    }
    void advance(double, const mmp::sdk::AvatarInput &) override
    {
    }
    void reset() override
    {
    }
};
} // namespace

int main(int argc, char **argv)
{
    if (argc > 1 && QString::fromUtf8(argv[1]) == "wayland" &&
        qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY"))
        return 77;
    QApplication app(argc, argv);
    ApplicationPaths paths(app, "MmpVisitsTest");
    try
    {
        const QString scenario = argc > 1 ? argv[1] : "frame";
        auto avatar = std::make_shared<SoftwareAvatar>();
        DesktopPet pet(avatar, "/missing-shaders", [] {});
        pet.setPetOptions(240, 30, true, false, false, false, false);
        pet.show();
        waitUntil([&] { return avatar->largestFrameHeight >= pet.height() * 2 - 1; });
        pet.findChild<QAction *>("petAutoWalk")->setChecked(false);
        waitUntil([&] {
            const auto shot = pet.visitFrame();
            return !shot.image.isNull() && std::abs(shot.geometry.y() + shot.feet.y() -
                                                    pet.confirmedGeometry().bottom() - 1) < 2;
        });
        if (scenario == "frame")
        {
            const auto shot = pet.visitFrame();
            require(shot.image.hasAlphaChannel() && !shot.image.isNull(),
                    "SDK avatar has no visit image");
            require(shot.image.pixelColor(0, 0).alpha() == 0,
                    "visit image lost transparent background");
            require(std::abs(shot.geometry.y() + shot.feet.y() - pet.confirmedGeometry().bottom() -
                             1) < 2,
                    "visit feet differ from the displayed SDK avatar feet");
            require(std::abs(shot.geometry.y() + shot.head.y() - pet.speechHead().y()) < 2,
                    "visit head differs from the displayed SDK avatar head");
            require(shot.pixelsPerMetre >= 20 && shot.pixelsPerMetre <= 4000,
                    "visit scale is outside protocol limits");
            const auto face = pet.visitPortrait();
            require(face.size() == QSize(256, 256) && face.hasAlphaChannel(),
                    "SDK visitor face has no transparent portrait");
            require(
                avatar->largestFrameHeight > pet.height(),
                "visitor nameplate reused a small desktop frame instead of rendering a sharp face");
            pet.setPetOptions(2000, 30, true, false, false, false, false);
            waitUntil([&] {
                const auto frame = pet.visitFrame();
                return std::abs(frame.geometry.y() + frame.feet.y() -
                                pet.confirmedGeometry().bottom() - 1) < 2;
            });
            const auto large = pet.visitFrame();
            require(large.image.height() <= 480 && large.image.width() <= 2048,
                    "large desktop size allocated an unbounded visit capture");
        }
        else if (scenario == "drop")
        {
            auto surfaces=std::make_unique<Surfaces>();surfaces->windows={{"edge",QRect(0,500,700,300),true}};
            DesktopPet dropped(std::make_shared<SoftwareAvatar>(true),"/missing-shaders",[] {},std::move(surfaces));
            dropped.setPetOptions(240,30,true,false,false,false,false);dropped.move(150,200);dropped.show();
            dropped.findChild<QAction*>("petAutoWalk")->setChecked(false);
            dropped.findChild<QAction*>("petAutoPerch")->setChecked(true);
            Visits visits;visits.bind(dropped,"软件角色",[](const QString&){});
            QString error;require(visits.listen(dropped,"127.0.0.1:0",&error),qPrintable(error));
            const QPointF press(dropped.width()/2.,dropped.height()/2.);
            QMouseEvent begin(QEvent::MouseButtonPress,press,dropped.mapToGlobal(press.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);QApplication::sendEvent(&dropped,&begin);
            const QPoint global(250,500-(dropped.height()-qRound(press.y())));
            QMouseEvent drag(QEvent::MouseMove,press,global,Qt::NoButton,Qt::LeftButton,Qt::NoModifier);QApplication::sendEvent(&dropped,&drag);
            QMouseEvent end(QEvent::MouseButtonRelease,press,global,Qt::LeftButton,Qt::NoButton,Qt::NoModifier);QApplication::sendEvent(&dropped,&end);
            waitUntil([&]{return dropped.onWindow()||dropped.activity()==PetActivity::Idle;});
            require(!dropped.onWindow(),"visiting character caught a window edge instead of returning to the shared floor");
        }
        else if (scenario == "wayland")
        {
            if (!QGuiApplication::platformName().startsWith("wayland"))
                return 77;
            Visits host;
            host.bind(pet, "软件角色", [](const QString &) {});
            QString error;
            require(host.listen(pet, "127.0.0.1:0", &error), qPrintable(error));
            MikuMikuDesktopPerch::Visit::Link peer;
            std::wstring why;
            require(peer.Join(host.address().toStdWString(), {}, L"远端角色", why),
                    "could not join Wayland visit test");
            waitUntil([&] {
                return peer.State() == MikuMikuDesktopPerch::Visit::Status::Connected &&
                       host.state() == peer.State();
            });
            MikuMikuDesktopPerch::Visit::Picture image;
            image.width = 80;
            image.height = 160;
            image.pixels.assign(80 * 160 * 4, 255);
            image.feetX = 40;
            image.feetY = 159;
            image.headX = 40;
            image.headY = 0;
            image.pixelsPerMetre = float(pet.visitFrame().pixelsPerMetre);
            image.floorHalf = 20;
            image.number = 1;
            peer.SendPicture(image);
            waitUntil([&] {
                auto *guest = pet.findChild<QWidget *>("visitGuest");
                return guest && guest->isVisible();
            });
            auto *guest = pet.findChild<QWidget *>("visitGuest");
            require(!guest->windowTitle().isEmpty(),
                    "native Wayland guest has no private compositor identity");
            auto observer = WindowSurfaces::create(guest->windowTitle());
            if (!observer->nativeBridgeLoaded())
                return 77;
            const auto screen = pet.screen()->availableGeometry();
            const QPoint expected(screen.x() + screen.width() / 2 - 40, screen.bottom() + 1 - 159);
            waitUntil([&] {
                auto actual = observer->nativeFrame();
                return actual && (actual->topLeft() - expected).manhattanLength() <= 4;
            });
            peer.SendChat(L"你好，Wayland");
            waitUntil([&] {
                auto *speech = pet.findChild<QLabel *>("visitSpeechBubble");
                return speech && speech->isVisible();
            });
            auto *speech = pet.findChild<QLabel *>("visitSpeechBubble");
            require(!speech->windowTitle().isEmpty(),
                    "native Wayland speech bubble has no compositor identity");
            auto speechObserver = WindowSurfaces::create(speech->windowTitle());
            waitUntil([&] {
                auto actual = speechObserver->nativeFrame();
                return actual && std::abs(actual->center().x() - (expected.x() + 40)) < 300 &&
                       actual->bottom() < expected.y() + 40;
            });
        }
        else if (scenario == "bounds")
        {
            pet.setPetOptions(2000, 30, true, false, false, false, false);
            Visits host;
            host.bind(pet, "软件角色", [](const QString &) {});
            QString error;
            require(host.listen(pet, "127.0.0.1:0", &error), qPrintable(error));
            MikuMikuDesktopPerch::Visit::Link peer;
            std::wstring why;
            require(peer.Join(host.address().toStdWString(), {}, L"远端角色", why),
                    "could not join presentation test");
            waitUntil([&] {
                return peer.State() == MikuMikuDesktopPerch::Visit::Status::Connected &&
                       host.state() == peer.State();
            });
            MikuMikuDesktopPerch::Visit::Picture sent;
            bool received = false;
            waitUntil([&] {
                if (!received)
                    received = peer.TakePicture(sent);
                return received;
            });
            require(sent.width == 384 && sent.height == 480 &&
                        std::abs(sent.pixelsPerMetre - 240.57f) < .5f,
                    "reduced visit capture lost its physical scale on the wire");
            MikuMikuDesktopPerch::Visit::Picture image;
            image.width = 256;
            image.height = 256;
            image.pixels.assign(256 * 256 * 4, 255);
            image.feetX = 128;
            image.feetY = 255;
            image.headX = 128;
            image.headY = 0;
            image.pixelsPerMetre = 20;
            image.floorHalf = 20;
            image.number = 1;
            peer.SendPicture(image);
            waitUntil([&] {
                auto *guest = pet.findChild<QWidget *>("visitGuest");
                return guest && guest->isVisible();
            });
            const auto *guest = pet.findChild<QWidget *>("visitGuest");
            require(pet.screen()->availableGeometry().contains(guest->geometry()),
                    "valid low-scale remote frame allocated a window larger than the desktop");
        }
        else if (scenario == "destroy")
        {
            Visits visits;
            auto disposable = std::make_unique<DesktopPet>(std::make_shared<SoftwareAvatar>(),
                                                           "/missing-shaders", [] {});
            disposable->show();
            visits.bind(*disposable, "被移除的角色", [](const QString &) {});
            QString error;
            require(visits.listen(*disposable, "127.0.0.1:0", &error), qPrintable(error));
            QPointer<QWidget> guest = disposable->findChild<QWidget *>("visitGuest");
            require(!guest.isNull(), "waiting visit did not create its guest window");
            disposable.reset();
            require(visits.state() == MikuMikuDesktopPerch::Visit::Status::Off,
                    "destroying the selected SDK actor left a live visit socket");
            require(guest.isNull(),
                    "destroying the selected SDK actor left its guest window alive");
        }
        else if (scenario == "pair")
        {
            auto peerAvatar = std::make_shared<SoftwareAvatar>();
            auto peer = std::make_unique<DesktopPet>(peerAvatar, "/missing-shaders", [] {});
            peer->setPetOptions(200, 30, true, false, false, false, false);
            peer->show();
            peer->findChild<QAction *>("petAutoWalk")->setChecked(false);
            Visits host, client;
            QStringList notices;
            host.bind(pet, "主角色", [&](const QString &s) { notices << s; });
            client.bind(*peer, "客角色", [](const QString &) {});
            QString error;
            require(host.listen(pet, "127.0.0.1:0", &error), qPrintable(error));
            require(client.join(*peer, host.address(), &error), qPrintable(error));
            waitUntil([&] {
                return host.state() == MikuMikuDesktopPerch::Visit::Status::Connected &&
                       client.state() == host.state();
            });
            waitUntil([&] {
                auto *guest = pet.findChild<QWidget *>("visitGuest");
                return guest && guest->isVisible();
            });
            auto *guest = pet.findChild<QWidget *>("visitGuest");
            require(guest->windowFlags().testFlag(Qt::WindowTransparentForInput),
                    "remote avatar intercepts desktop input");
            require(guest->testAttribute(Qt::WA_TranslucentBackground),
                    "remote avatar has an opaque desktop background");
            const auto feet = guest->property("visitFeet").toPointF();
            require(std::abs(feet.y() - pet.screen()->availableGeometry().bottom() - 1) < 2,
                    "remote avatar feet do not sit on this desktop floor");
            QTimer::singleShot(0, [] {
                for (auto *widget : QApplication::topLevelWidgets())
                    if (auto *input = qobject_cast<QInputDialog *>(widget))
                    {
                        input->setTextValue("你好，访客！");
                        input->accept();
                    }
            });
            peer->actionsMenu()->findChild<QAction *>("visitSay")->trigger();
            waitUntil([&] {
                auto *speech = pet.findChild<QLabel *>("visitSpeechBubble");
                return speech && speech->isVisible() &&
                       speech->property("speechText").toString() == "你好，访客！";
            });
            QPointer<QWidget> oldGuest = guest;
            client.unbind(*peer);
            peer.reset();
            waitUntil([&] {
                return host.state() == MikuMikuDesktopPerch::Visit::Status::Closed &&
                       !pet.visiting() && !oldGuest->isVisible();
            });
            require(!pet.visiting() && !oldGuest->isVisible(),
                    "lost peer left remote character visible or owner visiting");
            host.setEnabled(false);
            require(oldGuest.isNull(), "disabled visits left an orphan guest window");
        }
        else
        {
            Visits visits;
            visits.bind(pet, "软件角色", [](const QString &) {});
            auto *menu = pet.actionsMenu()->findChild<QMenu *>("visitMenu");
            require(menu != nullptr, "bound SDK avatar has no visit menu");
            require(menu->findChild<QAction *>("visitListen") != nullptr,
                    "visit waiting action is absent");
            visits.setEnabled(false);
            require(!menu->menuAction()->isVisible(),
                    "disabled visit setting left the menu visible");
            visits.setEnabled(true);
            require(menu->menuAction()->isVisible(), "reenabling visits did not restore the menu");
            QString error;
            require(visits.listen(pet, "127.0.0.1:0", &error), qPrintable(error));
            require(pet.visiting(), "waiting did not put selected avatar in visiting mode");
            require(visits.state() == MikuMikuDesktopPerch::Visit::Status::Listening,
                    "visit is not waiting");
            visits.unbind(pet);
            require(!pet.visiting() && visits.state() == MikuMikuDesktopPerch::Visit::Status::Off,
                    "removing the owner left a live visit or visiting motion");
            require(!pet.actionsMenu()->findChild<QMenu *>("visitMenu"),
                    "unbound avatar kept stale visit callbacks");
        }
        std::puts("SDK visit frame and owner lifecycle passed");
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
