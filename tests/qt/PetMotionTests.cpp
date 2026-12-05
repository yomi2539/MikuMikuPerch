// SPDX-License-Identifier: MIT
#include "PetMotion.hpp"
#include "RigBridge.hpp"
#include "VmdMotion.hpp"
#include <QAction>
#include <QApplication>
#include <QDataStream>
#include <QFile>
#include <QFileInfo>
#include <QMenu>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <cstdio>

using namespace mmp;
using namespace mmp::qtapp;
namespace
{
void check(bool condition, const char *message)
{
    if (!condition)
        throw std::runtime_error(message);
}
struct Frame
{
    const char *bone;
    int frame;
    Vec3 position;
};
void writeVmd(const QString &path, std::initializer_list<Frame> keys, bool face = false)
{
    QFile file(path);
    check(file.open(QIODevice::WriteOnly), "could not create VMD fixture");
    QDataStream out(&file);
    out.setByteOrder(QDataStream::LittleEndian);
    out.setFloatingPointPrecision(QDataStream::SinglePrecision);
    auto bytes = QByteArray("Vocaloid Motion Data 0002").leftJustified(50, 0);
    out.writeRawData(bytes.constData(), 50);
    out << quint32(keys.size());
    for (const auto &key : keys)
    {
        auto name = QByteArray::fromHex(key.bone).leftJustified(15, 0);
        out.writeRawData(name.constData(), 15);
        out << quint32(key.frame) << key.position.x << key.position.y << key.position.z << 0.f
            << 0.f << 0.f << 1.f;
        QByteArray linear(64, 20);
        out.writeRawData(linear.constData(), 64);
    }
    out << quint32(face ? 1 : 0);
    if (face)
    {
        auto name = QByteArray::fromHex("82dc82ce82bd82ab").leftJustified(15, 0);
        out.writeRawData(name.constData(), 15);
        out << quint32(0) << .625f;
    }
}
Model skeleton()
{
    Model model;
    auto node = [&](std::string name, int parent, Vec3 p) {
        Node n;
        n.path = n.name = std::move(name);
        n.parent = parent;
        n.position = p;
        model.nodes.push_back(n);
    };
    node("Root", -1, {});
    node("Hip", 0, {0, .9f, 0});
    node("Spine", 1, {0, .14f, 0});
    node("Neck", 2, {0, .25f, 0});
    node("Head", 3, {0, .11f, 0});
    for (int side = 0; side < 2; ++side)
    {
        const std::string prefix = side == 0 ? "L_" : "R_";
        const float sign = side == 0 ? 1.f : -1.f;
        const int start = int(model.nodes.size());
        node(prefix + "Thigh", 1, {sign * .10f, 0, 0});
        node(prefix + "Calf", start, {0, -.44f, -.015f});
        node(prefix + "Foot", start + 1, {0, -.44f, .015f});
        node(prefix + "UpperArm", 2, {sign * .16f, .19f, 0});
        node(prefix + "ForeArm", start + 3, {sign * .27f, -.03f, 0});
        node(prefix + "Hand", start + 4, {sign * .22f, -.03f, 0});
    }
    Primitive part;
    part.node = 4;
    MorphTarget blink;
    blink.name = "Blink";
    part.morphs.push_back(blink);
    part.morphWeights.push_back(0);
    model.primitives.push_back(part);
    return model;
}
struct Puppet
{
    Scene scene{skeleton()};
    RigBridge rig{scene};
    RigPose rest = rig.ReadPose();
    PetMotion motion;
    explicit Puppet(const QString &clips) : motion(clips)
    {
        advance(1);
    }
    void advance(int frames)
    {
        for (int i = 0; i < frames; ++i)
        {
            auto pose = rest;
            motion.apply(rig, pose, 1. / 30.);
            rig.ApplyPose(pose);
        }
    }
    Vec3 world(const char *bone)
    {
        return TransformPoint(scene.WorldMatrices().at(size_t(rig.Bone(bone))), {});
    }
    Vec3 forward()
    {
        return Normalize(TransformVector(scene.WorldMatrices().at(size_t(rig.Bone("hip"))),{0,0,-1}));
    }
    float kneeForward(const char *side)
    {
        const std::string prefix=side;
        const auto hip=world((prefix+"Thigh").c_str()),knee=world((prefix+"Calf").c_str()),foot=world((prefix+"Foot").c_str());
        const auto direction=Normalize(foot-hip),thigh=knee-hip;
        const auto bend=thigh-direction*Dot(thigh,direction);
        return Length(bend)<1e-5f?0:Dot(Normalize(bend),forward());
    }
};
} // namespace
int main(int argc, char **argv)
{
    QTemporaryDir home;
    qputenv("XDG_CONFIG_HOME", home.path().toUtf8());
    qputenv("MIKUMIKUPERCH_SEED", "101");
    QApplication app(argc, argv);
    app.setApplicationName("PerchPetMotionTest-" + QFileInfo(home.path()).fileName());
    QStandardPaths::setTestModeEnabled(true);
    const auto clearSettings = qScopeGuard([] {
        QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
            .removeRecursively();
    });
    try
    {
        check(argc == 2, "pass path to installed res/idle");
        Puppet puppet(QString::fromLocal8Bit(argv[1]));
        auto &motion = puppet.motion;
        {
            Puppet visitor(QString::fromLocal8Bit(argv[1]));
            visitor.motion.setAutomatic(false);
            const auto left=visitor.world("leftHand"),right=visitor.world("rightHand");
            check(visitor.motion.preview("thumbsup"),"visitor thumbs-up gesture is unavailable");
            visitor.advance(60);
            check(std::max(Length(visitor.world("leftHand")-left),Length(visitor.world("rightHand")-right))>.04f,
                  "visitor thumbs-up gesture did not move either hand");
        }
        QMenu menu;
        motion.populateMenu(menu);
        auto *autoAction = menu.findChild<QAction *>("petAutoGestures");
        check(autoAction && autoAction->isChecked(),
              "automatic standing gestures should default to on");
        autoAction->setChecked(false);
        check(menu.findChildren<QAction *>().size() > 104,
              "all 37 gestures and 15 VMD previews and controls are available");
        int excluded = 0;
        for (auto *entry : menu.findChildren<QAction *>())
            if (entry->objectName().startsWith("petEnable_") &&
                entry->objectName() != "petEnable_clip:KNEEBEND")
            {
                entry->setChecked(false);
                ++excluded;
            }
        check(excluded == 51, "all 52 independent choices are listed");
        puppet.advance(240);
        check(!motion.headBusy(), "disabled automatic gestures fired");
        autoAction->setChecked(true);
        for (int i = 0; i < 180 && !motion.headBusy(); ++i)
            puppet.advance(1);
        check(motion.headBusy(), "scheduled VMD clip did not start");
        const auto hip = puppet.world("hip");
        float kneeBend = 0;
        for (int i = 0; i < 180; ++i)
        {
            puppet.advance(1);
            kneeBend = std::max(kneeBend, Length(hip - puppet.world("hip")));
        }
        check(kneeBend > .06f, "automatic VMD did not bend the knees");
        autoAction->setChecked(false);
        puppet.advance(45);
        check(!motion.headBusy(), "automatic VMD did not fade out");
        const auto hand = puppet.world("leftHand"), right = puppet.world("rightHand");
        auto *wave = menu.findChild<QAction *>("petPreview_wave");
        check(wave, "missing wave preview");
        wave->trigger();
        puppet.advance(33);
        check(std::max(Length(hand - puppet.world("leftHand")),
                       Length(right - puppet.world("rightHand"))) > .12f,
              "manual wave did not move the wrist");
        puppet.advance(200);
        check(!motion.headBusy(), "wave preview did not finish");
        const auto neutral = puppet.world("head");
        check(motion.react(true), "head click did not start a reaction");
        check(!motion.react(false), "duplicate reaction replaced an active one");
        puppet.advance(25);
        check(Length(neutral - puppet.world("head")) > .003f ||
                  Length(hand - puppet.world("leftHand")) > .025f ||
                  Length(right - puppet.world("rightHand")) > .025f,
              "head click did not change a bone");
        puppet.advance(120);
        check(motion.react(false), "body click did not start");
        puppet.advance(120);
        const auto idleHip = puppet.world("hip").y, idleHead = puppet.world("head").y;
        motion.setActivity(PetActivity::Sit);
        puppet.advance(45);
        check(puppet.world("hip").y < idleHip - .40f, "sitting did not lower the pelvis");
        for(const char *side:{"left","right"})
        {
            const std::string prefix=side;
            const auto thigh=Normalize(puppet.world((prefix+"Calf").c_str())-puppet.world((prefix+"Thigh").c_str()));
            check(Dot(thigh,puppet.forward())>.6f,"seated thigh did not extend forwards");
            check(puppet.kneeForward(side)>.5f,"seated knee bent backwards");
        }
        auto foot = puppet.world("rightFoot");
        float swing = 0;
        for (int i = 0; i < 80; ++i)
        {
            puppet.advance(1);
            swing = std::max(swing, Length(foot - puppet.world("rightFoot")));
        }
        check(swing > .045f, "seated lower legs did not swing");
        check(motion.react(true), "perched click did not react");
        motion.setActivity(PetActivity::Hang);
        puppet.advance(90);
        check(puppet.world("head").y < idleHead - .70f,
              "hanging did not lower the head to the ledge");
        check(std::abs(puppet.world("head").y - puppet.world("leftHand").y) < .40f,
              "hanging wrist was not near the head");
        motion.setActivity(PetActivity::Walk);
        puppet.advance(300);
        check(std::abs(puppet.world("hip").x) < .30f, "walking escaped the moving desktop window");
        for(int direction:{1,-1})
        {
            motion.setActivity(PetActivity::Walk,direction);puppet.advance(90);
            float thighMin=1,thighMax=-1;
            for(int i=0;i<66;++i)
            {
                puppet.advance(1);
                const auto thigh=Normalize(puppet.world("leftCalf")-puppet.world("leftThigh"));
                const float swing=Dot(thigh,puppet.forward());thighMin=std::min(thighMin,swing);thighMax=std::max(thighMax,swing);
                for(const char *side:{"left","right"})check(puppet.kneeForward(side)>=0,"walking knee bent backwards");
            }
            std::printf("walk direction %d thigh forward range: %.3f to %.3f\n",direction,thighMin,thighMax);
            check(thighMin<-.1f&&thighMax>.2f,"walking did not swing the thigh through a full stride");
        }
        {
            Puppet moonwalk(QString::fromLocal8Bit(argv[1]));moonwalk.motion.setAutomatic(false);
            QString error;
            check(moonwalk.motion.playVmd(QDir(QString::fromLocal8Bit(argv[1])).filePath("moonwalk.vmd"),error),"Moonwalk VMD did not load");
            check(moonwalk.motion.clipReach()==0,"an opened VMD must not request the built-in clip frame");
            check(moonwalk.motion.centerReach()>10,"opened VMD centre travel was not measured for the desktop frame");
            for(int i=0;i<90;++i)
            {
                moonwalk.advance(1);
                for(const char *side:{"left","right"})check(moonwalk.kneeForward(side)>=0,"Moonwalk VMD knee bent backwards");
            }
        }
        {
            Puppet clip(QString::fromLocal8Bit(argv[1]));clip.motion.setAutomatic(false);
            check(clip.motion.preview("clip:MOONWALK"),"built-in moonwalk preview did not start");
            check(clip.motion.clipReach()>10&&clip.motion.travelReach()>10,
                  "moonwalk centre travel was not measured for the desktop frame");
            clip.advance(30);
            check(clip.motion.travelReach()>10,"moonwalk travel reach ended before the clip");
            Puppet kneebend(QString::fromLocal8Bit(argv[1]));kneebend.motion.setAutomatic(false);
            check(kneebend.motion.preview("clip:KNEEBEND"),"built-in kneebend preview did not start");
            check(kneebend.motion.clipReach()==0,"a clip without centre travel widened the frame");
        }
        motion.setActivity(PetActivity::Idle);
        motion.setCharacterPath(std::filesystem::path(home.filePath("pet.pmx").toStdU16String()));
        const auto clip = QDir(QString::fromLocal8Bit(argv[1])).filePath("kneebend.vmd");
        QString error;
        check(motion.setVmdList(VmdUse::Idle, {clip}, error) && motion.usesCustomIdle(),
              "custom idle list was not enabled");
        puppet.advance(40);
        const float before = puppet.world("hip").y;
        float delta = 0;
        for (int i = 0; i < 150; ++i)
        {
            puppet.advance(1);
            delta = std::max(delta, std::abs(before - puppet.world("hip").y));
        }
        check(delta > .06f, "custom idle did not sample the selected VMD");
        check(!motion.setVmdList(VmdUse::Idle, {clip + ".missing"}, error) &&
                  motion.usesCustomIdle(),
              "an invalid VMD replaced the previous playlist");
        check(motion.setVmdList(VmdUse::Click, {clip}, error) && motion.react(false) &&
                  motion.playing(),
              "configured click VMD did not start");
        PetMotion other(QString::fromLocal8Bit(argv[1]));
        other.setCharacterPath(std::filesystem::path(home.filePath("other.pmx").toStdU16String()));
        check(!other.usesCustomIdle(), "custom VMD list leaked to another character");
        other.setCharacterPath(std::filesystem::path(home.filePath("pet.pmx").toStdU16String()));
        check(other.usesCustomIdle(), "saved character VMD list was not restored");
        auto gait = home.filePath("足運び.vmd");
        auto seat = home.filePath("seat.vmd"), hang = home.filePath("hang.vmd"),
             scoot = home.filePath("scoot.vmd"), faceFile = home.filePath("face.vmd");
        constexpr auto leftIK = "8db691ab8268826a", rightIK = "894591ab8268826a",
                       center = "835a8393835e815b";
        writeVmd(gait, {{leftIK, 0, {0, 0, -2}},
                        {leftIK, 15, {0, 0, 2}},
                        {leftIK, 16, {0, 1, 2}},
                        {leftIK, 29, {0, 1, -2}},
                        {leftIK, 30, {0, 0, -2}},
                        {rightIK, 0, {0, 1, 2}},
                        {rightIK, 14, {0, 1, -2}},
                        {rightIK, 15, {0, 0, -2}},
                        {rightIK, 30, {0, 0, 2}}});
        writeVmd(seat, {{center, 0, {0, -3, 0}}, {center, 30, {0, -3, 0}}});
        writeVmd(hang, {{center, 0, {0, -14, 0}}, {center, 30, {0, -14, 0}}});
        writeVmd(scoot, {{center, 0, {0, -3, 0}}, {center, 30, {6, -3, 0}}});
        writeVmd(faceFile, {}, true);
        check(motion.setVmdList(VmdUse::Idle, {}, error), "idle close failed");
        check(motion.setVmdList(VmdUse::Click, {}, error), "click close failed");
        puppet.advance(50);
        check(motion.setVmdList(VmdUse::Walk, {gait}, error) &&
                  motion.setVmdList(VmdUse::Run, {gait}, error),
              "valid measured gait rejected");
        check(!motion.setVmdList(VmdUse::Walk, {seat}, error) &&
                  motion.files(VmdUse::Walk) == QStringList{gait},
              "invalid gait replaced previous");
        for (auto activity : {PetActivity::Walk, PetActivity::Run})
        {
            motion.setActivity(activity);
            puppet.advance(55);
            check(std::abs(motion.travelSpeed() - 8.f) < 1.f,
                  "gait did not retain measured ground speed");
        }
        motion.setActivity(PetActivity::Idle);
        puppet.advance(1);
        check(motion.setVmdList(VmdUse::Window, {seat, hang, scoot, scoot}, error) &&
                  motion.files(VmdUse::Window).size() == 3,
              "window VMD import/deduplication failed");
        puppet.advance(1);
        auto *sitAction = menu.findChild<QAction *>("petRest_window:sit"),
             *hangAction = menu.findChild<QAction *>("petRest_window:hang");
        check(sitAction && hangAction, "missing rest mode choices");
        sitAction->setChecked(true);
        sitAction->setChecked(false);
        hangAction->setChecked(true);
        hangAction->setChecked(false);
        auto pose = motion.chooseRestPose();
        check(motion.customWindowPose(), "authored rest did not replace disabled generated poses");
        motion.setActivity(pose);
        puppet.advance(55);
        check(motion.startWindowTravel(PetActivity::Sit) &&
                  !motion.startWindowTravel(PetActivity::Hang),
              "window motion depth classification wrong");
        motion.setActivity(PetActivity::Walk, -1);
        puppet.advance(25);
        check(motion.windowTravelActive() && std::abs(motion.travelSpeed() - 6.f) < .02f,
              "window VMD stride did not follow center travel");
        motion.setActivity(pose);
        puppet.advance(3);
        check(!motion.windowTravelActive() && motion.customWindowPose(),
              "rest after window travel lost");
        check(motion.setVmdList(VmdUse::Face, {faceFile}, error), "usual face rejected");
        puppet.advance(1);
        check(std::abs(puppet.scene.morphWeights[0][0] - .625f) < .001f,
              "usual face not applied at frame zero");
        int landings = 0;
        motion.setGroundCallback([&] { ++landings; });
        check(motion.setVmdList(VmdUse::Occasional, {seat}, error), "open occasion failed");
        puppet.advance(2);
        check(landings == 1 && motion.playing() && motion.blocksAutomaticTravel(),
              "opened motion did not start from ledge");
        puppet.advance(60);
        check(!motion.playing(), "opened motion did not blend out");
        for (int i = 0; i < 245 * 30 && landings < 2; ++i)
            puppet.advance(1);
        check(landings == 2, "occasional motion did not recur in original 90–240 second interval");
        check(motion.setVmdList(VmdUse::Occasional, {}, error), "close occasional failed");
        puppet.advance(50);
        check(!motion.playing(), "close occasional left playback active");
        other.setCharacterPath(std::filesystem::path(home.filePath("pet.pmx").toStdU16String()));
        check(other.files(VmdUse::Window).size() == 3 && other.files(VmdUse::Face).size() == 1 &&
                  other.files(VmdUse::Run).size() == 1,
              "per-model motion configuration did not restore");
        std::puts("measured walk/run gaits, front/behind rest, moving-window VMD, usual face and "
                  "occasional playback passed");
        std::puts("52 motion choices, scheduled VMD, manual wave, click reactions, perched poses "
                  "and in-place walk passed");
        return 0;
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
