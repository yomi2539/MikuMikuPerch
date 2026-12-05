// SPDX-License-Identifier: MIT
#include "PetMotion.hpp"
#include "../GeneratedMotion.hpp"
#include "VmdMotion.hpp"
#include "VmdPreparedMotion.hpp"
#include "VmdMusicLibrary.hpp"
#include "services/OriginalSettings.hpp"
#include <QAction>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QMenu>
#include <QMessageBox>
#include <QRandomGenerator>
#include <QSettings>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <cmath>
#include <optional>

namespace mmp::qtapp
{
using MikuMikuPerch::Activity;
using MikuMikuPerch::GeneratedMotion;
namespace
{
Activity activityOf(PetActivity activity)
{
    switch (activity)
    {
    case PetActivity::Idle:
        return Activity::Idle;
    case PetActivity::Walk:
        return Activity::Walk;
    case PetActivity::Run:
        return Activity::Run;
    case PetActivity::Fall:
        return Activity::Fall;
    case PetActivity::Held:
        return Activity::Grabbed;
    case PetActivity::Sit:
        return Activity::Sit;
    case PetActivity::Hang:
        return Activity::Hang;
    case PetActivity::Jump:
        return Activity::Jump;
    case PetActivity::Lie:
        return Activity::Lie;
    }
    return Activity::Idle;
}

QSettings motionSettings()
{
    QDir folder(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation));
    return QSettings(folder.filePath("desktop.ini"), QSettings::IniFormat);
}
struct Choice
{
    QString key, label;
    std::shared_ptr<const VmdMotion> clip;
};
const char *const gestureLabels[] = {
    "叉腰",     "挥手",     "比耶",   "双手背后",   "看手心",  "双手交叠", "伸懒腰", "四处张望",
    "歪头",     "站立",     "撩头发", "打哈欠",     "思考",    "哼歌",     "拍手",   "远望",
    "捧脸",     "晃动双臂", "摆臂",   "甩手",       "转手腕",  "动手指",   "转肩膀", "耸肩",
    "叹气",     "回头",     "低头",   "抬头",       "瞥一眼",  "活动脖子", "点头",   "打瞌睡",
    "轻晃身体", "扭腰",     "探身",   "屈膝打拍子", "脚尖点地"};
static_assert(std::size(gestureLabels) == GeneratedMotion::GestureCount);
const char *const clipLabels[][2] = {
    {"YAWN", "打哈欠"},         {"HMM", "嗯……啊！"},  {"SORRY", "对不起"},
    {"LEAN", "倚靠"},           {"DOGEZA", "跪拜"},   {"DOUBLEPEACE", "双手比耶"},
    {"BALLET", "芭蕾旋转"},     {"LETSGO", "出发！"}, {"EXERCISE", "做体操"},
    {"LOOKAROUND", "环顾四周"}, {"FLOAT", "悬浮"},    {"KNEEBEND", "屈膝"},
    {"SPIN", "单脚转圈"},       {"LISTEN", "听我说"}, {"MOONWALK", "太空步"}};

quint64 sharedChoiceRevision = 0; // All desktop pets live on the Qt GUI thread.
struct Slot
{
    VmdUse use;
    const char *id, *label;
    bool multiple;
};
constexpr Slot slots[] = {{VmdUse::Occasional, "occasional", "不时播放的动作", false},
                          {VmdUse::Idle, "idle", "待机循环", true},
                          {VmdUse::Click, "click", "点击反应", true},
                          {VmdUse::Window, "window", "窗口边缘动作", true},
                          {VmdUse::Walk, "walk", "行走", false},
                          {VmdUse::Run, "run", "跑步", false},
                          {VmdUse::Face, "face", "常用表情", false}};
const Slot &slotFor(VmdUse use)
{
    for (const auto &slot : slots)
        if (slot.use == use)
            return slot;
    throw std::invalid_argument("unknown VMD use");
}
std::vector<Choice> loadChoices(const QString &path)
{
    std::vector<Choice> result;
    for (const auto &[key, label] : GeneratedMotion::IdleGestureList())
        result.push_back(
            {QString::fromStdWString(key), QString::fromUtf8(gestureLabels[result.size()]), {}});
    QDir directory(path);
    QFile names(directory.filePath("names.txt"));
    if (!names.open(QIODevice::ReadOnly))
    {
        qWarning("Cannot read idle clip manifest: %s", qPrintable(names.fileName()));
        return result;
    }
    while (!names.atEnd())
    {
        const auto fields = QString::fromUtf8(names.readLine()).trimmed().split('\t');
        if (fields.size() < 3 || fields[0].startsWith('#'))
            continue;
        const auto id = fields[0].toUpper();
        QString label = fields[2];
        for (const auto &entry : clipLabels)
            if (id == QLatin1String(entry[0]))
            {
                label = QString::fromUtf8(entry[1]);
                break;
            }
        if (fields.size() > 4 && !fields[4].isEmpty())
            label += QStringLiteral(" (%1)").arg(fields[4]);
        const auto file = directory.filePath(id.toLower() + ".vmd");
        try
        {
            result.push_back({"clip:" + id, label, std::make_shared<VmdMotion>(file)});
        }
        catch (const std::exception &e)
        {
            qWarning("Cannot load %s: %s", qPrintable(file), e.what());
        }
    }
    return result;
}
} // namespace

struct PetMotion::Impl
{
    std::vector<Choice> choices;
    QStringList disabled;
    GeneratedMotion motion;
    const RigBridge *bound = nullptr;
    PetActivity activity = PetActivity::Idle;
    int direction = 1;
    bool automatic = true, authored = false;
    std::shared_ptr<const VmdMotion> shot;
    std::shared_ptr<const VmdMotion> expression;
    float shotReach = 0;
    struct Clip
    {
        std::shared_ptr<const VmdMotion> data;
        VmdMotion::Binding binding;
        QString file;
        VmdMotion::WindowMotion window{};
        float gaitSpeed = 0;
    };
    enum class Shot
    {
        Preview,
        Gesture,
        Click,
        Occasional
    };
    Shot source = Shot::Preview;
    RigDescription mapping;
    std::map<VmdUse, std::vector<Clip>> lists;
    std::vector<Clip> &idle = lists[VmdUse::Idle], &click = lists[VmdUse::Click],
                      &window = lists[VmdUse::Window];
    std::vector<std::pair<int, float>> face;
    std::vector<size_t> mirror;
    std::function<void()> ground;
    double clock = 0, nextOccasional = 1e30, gaitFrame = 0, windowFrame = 0;
    bool requested = false;
    int restWindow = -1, movingWindow = -1;
    float speed = -1;
    bool talking = false;
    float facing = 0, faceTarget = 0, lookPitch = 0;
    void turn(RigPose &pose, double dt)
    {
        const bool standing = activity == PetActivity::Idle && !shot;
        facing += ((standing ? faceTarget : 0) - facing) *
                  float(1 - std::exp(-dt / (standing ? .35 : .12)));
        if (!talking && std::abs(facing) < .0001f)
            return;
        const auto alias = [&](const wchar_t *name) {
            auto i = mapping.boneAliases.find(name);
            return i == mapping.boneAliases.end() ? -1 : i->second;
        };
        const auto rotate = [&](int n, Quat q) {
            if (n >= 0)
            {
                auto &k = pose.boneKeys.at(size_t(n));
                k.rotation = Normalize(q * k.rotation);
            }
        };
        const auto left = alias(L"左足ＩＫ"), right = alias(L"右足ＩＫ"), hip = alias(L"下半身"),
                   spine = alias(L"上半身");
        const auto yaw = AxisAngle({0, 1, 0}, facing);
        if (left >= 0 && right >= 0 && hip >= 0)
        {
            rotate(hip, yaw);
            if (spine >= 0 && mapping.bones[size_t(spine)].parent != hip)
                rotate(spine, yaw);
            auto point = [&](int n) {
                return mapping.bones[size_t(n)].position + pose.boneKeys[size_t(n)].position;
            };
            auto mid = (point(left) + point(right)) * .5f;
            const std::array ids = {left, right, alias(L"左つま先ＩＫ"), alias(L"右つま先ＩＫ")};
            for (const int n : ids)
            {
                if (n < 0)
                    continue;
                const int parent = mapping.bones[size_t(n)].parent;
                if (parent >= 0 && std::find(ids.begin(), ids.end(), parent) != ids.end())
                    continue;
                const auto d = point(n) - mid;
                pose.boneKeys[size_t(n)].position += Rotate(yaw, d) - d;
                rotate(n, yaw);
            }
        }
        if (talking)
        {
            rotate(alias(L"首"),
                   AxisAngle({0, 1, 0}, facing * .5f) * AxisAngle({1, 0, 0}, lookPitch * .5f));
            rotate(alias(L"頭"), AxisAngle({1, 0, 0}, lookPitch * .5f));
        }
    }
    bool ownChoices = false;
    quint64 knownRevision = sharedChoiceRevision;
    QStringList sharedDisabled, personalDisabled;
    void saveDisabled()
    {
        if (ownChoices)
        {
            personalDisabled = disabled;
            motionSettings().setValue(modelGroup + "/disabledGestures", disabled);
        }
        else
        {
            ++sharedChoiceRevision;
            sharedDisabled = disabled;
            motionSettings().setValue("motion/disabledGestures", disabled);
        }
        configure();
    }
    void configureRig()
    {
        float height = 15;
        if (auto head = mapping.boneAliases.find(L"頭"); head != mapping.boneAliases.end())
            height = std::max(.1f, mapping.bones.at(size_t(head->second)).position.y);
        for (auto &[use, clips] : lists)
            for (auto &clip : clips)
            {
                clip.binding = clip.data->bind(mapping);
                if (use == VmdUse::Window)
                    clip.window = clip.data->window(height);
            }
        const auto &usual = lists[VmdUse::Face];
        face = usual.empty() ? std::vector<std::pair<int, float>>{}
                             : usual.front().data->usualFace(usual.front().binding);
        for (auto use : {VmdUse::Walk, VmdUse::Run})
            motion.SetClipSpeed(use == VmdUse::Walk ? 0 : 1,
                                lists[use].empty() ? 0 : lists[use].front().gaitSpeed);
        mirror.resize(mapping.bones.size());
        for (size_t i = 0; i < mirror.size(); ++i)
            mirror[i] = i;
        for (const auto &[name, index] : mapping.boneAliases)
        {
            auto other = name;
            auto side = other.find_first_of(L"左右");
            if (side == std::wstring::npos)
                continue;
            other[side] = other[side] == L'左' ? L'右' : L'左';
            if (auto it = mapping.boneAliases.find(other); it != mapping.boneAliases.end())
                mirror.at(size_t(index)) = size_t(it->second);
        }
    }
    bool sampleWindow(RigPose &pose, double dt)
    {
        const bool moving = activity == PetActivity::Walk && movingWindow >= 0;
        const int index =
            moving ? movingWindow
                   : ((activity == PetActivity::Sit || activity == PetActivity::Hang) ? restWindow
                                                                                      : -1);
        if (index < 0 || size_t(index) >= window.size())
            return false;
        const auto &clip = window[size_t(index)];
        const double last = std::max(1., clip.data->lastFrame()), prev = windowFrame;
        const double next = windowFrame + 30 * dt;
        windowFrame = std::fmod(next, last);
        clip.data->sample(clip.binding, windowFrame, 1, pose, false);
        float distance = 0;
        if (moving)
        {
            const auto at = clip.data->position(L"センター", windowFrame) - clip.window.origin;
            const auto previous = clip.data->position(L"センター", prev) - clip.window.origin;
            const auto delta = at - previous + clip.window.end * float(std::floor(next / last));
            distance = (clip.window.forward ? -delta.z : delta.x) * clip.window.sign;
            speed = dt > 0 ? std::max(0.f, float(distance / dt)) : 0;
            for (auto name : {L"センター", L"左足ＩＫ", L"右足ＩＫ", L"左足IK", L"右足IK"})
                if (auto i = mapping.boneAliases.find(name); i != mapping.boneAliases.end())
                {
                    auto &p = pose.boneKeys.at(size_t(i->second)).position;
                    p.x -= at.x;
                    p.z -= at.z;
                }
            if (!clip.window.forward && direction != clip.window.sign)
            {
                const auto before = pose.boneKeys;
                for (size_t i = 0; i < before.size(); ++i)
                {
                    auto key = before[mirror.at(i)];
                    key.position.x = -key.position.x;
                    key.rotation.y = -key.rotation.y;
                    key.rotation.z = -key.rotation.z;
                    pose.boneKeys[i] = key;
                }
            }
        }
        motion.SetPerch(true, moving && clip.window.forward,
                        0); // desktop window carries the travel
        return true;
    }
    void sampleGait(RigPose &pose, double dt)
    {
        if (activity != PetActivity::Walk && activity != PetActivity::Run)
            return;
        auto &clips = lists[activity == PetActivity::Walk ? VmdUse::Walk : VmdUse::Run];
        if (clips.empty())
            return;
        const auto &clip = clips.front();
        gaitFrame = std::fmod(gaitFrame + 30 * dt, std::max(1., clip.data->lastFrame()));
        clip.data->sample(clip.binding, gaitFrame, 1, pose, false);
    }
    QString modelGroup;
    int idleIndex = -1, previous = -1, lastClick = -1;
    double idleFrame = 0, previousFrame = 0;
    bool bindingsChanged = false, shotNeedsBind = false, shotIsGesture = false;
    bool expressionNeedsBind = false;
    VmdMotion::Binding binding, expressionBinding;
    double frame = 0;
    MotionClock manualClock;
    double manualStartFrame = 0;
    bool manualSynced = false;
    std::uint64_t commandRevision = 0;
    float weight = 0;
    bool ending = false;

    explicit Impl(const QString &directory)
        : choices(loadChoices(directory)),
          disabled(motionSettings().value("motion/disabledGestures").toStringList()),
          automatic(motionSettings().value("motion/automaticGestures", true).toBool())
    {
    }

    void configure()
    {
        motion.SetClipCount(int(choices.size()) - GeneratedMotion::GestureCount);
        motion.SetAutoGestures(automatic && idle.empty());
        std::vector<bool> excluded(1 + choices.size());
        for (size_t i = 0; i < choices.size(); ++i)
            excluded[i + 1] = disabled.contains(choices[i].key);
        motion.SetDisabledPicks(std::move(excluded));
    }

    static int pick(size_t count, int except)
    {
        if (count <= 1)
            return 0;
        if (except < 0)
            return QRandomGenerator::global()->bounded(int(count));
        const int i = QRandomGenerator::global()->bounded(int(count) - 1);
        return i >= except ? i + 1 : i;
    }
    void sampleIdle(RigPose &pose, double dt)
    {
        if (idle.empty())
            return;
        constexpr double fadeFrames = 18;
        if (idleIndex < 0)
            idleIndex = pick(idle.size(), -1);
        idleFrame += dt * 30;
        double last = idle.at(size_t(idleIndex)).data->lastFrame();
        if (idle.size() == 1)
            idleFrame = last > 0 ? std::fmod(idleFrame, last) : 0;
        else if (previous < 0 && idleFrame >= std::max(120., last) - fadeFrames)
        {
            previous = idleIndex;
            previousFrame = idleFrame;
            idleIndex = pick(idle.size(), previous);
            idleFrame = 0;
        }
        float mix = 1;
        if (previous >= 0)
        {
            if (idleFrame >= fadeFrames)
                previous = -1;
            else
            {
                const auto &old = idle.at(size_t(previous));
                old.data->sample(old.binding, previousFrame + idleFrame, 1, pose);
                mix = float(idleFrame / fadeFrames);
                mix = mix * mix * (3 - 2 * mix);
            }
        }
        const auto &current = idle.at(size_t(idleIndex));
        current.data->sample(current.binding, idleFrame, mix, pose);
    }
    void clearManualClock()
    {
        manualClock = {};
        manualSynced = false;
    }
    void start(std::shared_ptr<const VmdMotion> clip, Shot kind = Shot::Preview,
               double startFrame = 0, MotionClock timeSource = {},
               std::shared_ptr<const VmdMotion> expressionClip = {})
    {
        motion.ClearGestures();
        shot = std::move(clip);
        expression = std::move(expressionClip);
        shotNeedsBind = true;
        expressionNeedsBind = bool(expression);
        source = kind;
        shotIsGesture = kind == Shot::Gesture;
        shotReach = 0;
        if (mapping.boneAliases.find(L"センター") != mapping.boneAliases.end())
        {
            const double last = shot->lastFrame();
            auto reach = [&](double frame) {
                return std::abs(shot->position(L"センター", frame).x);
            };
            for (double frame = 0; frame < last; frame += 10)
                shotReach = std::max(shotReach, float(reach(frame)));
            shotReach = std::max(shotReach, float(reach(last)));
            if (shotReach < 2)
                shotReach = 0;
        }
        manualClock = std::move(timeSource);
        manualSynced = kind == Shot::Preview && bool(manualClock);
        manualStartFrame = std::clamp(std::isfinite(startFrame) ? startFrame : 0.,
                                      0., shot->lastFrame());
        frame = manualStartFrame;
        weight = 0;
        ending = false;
    }
};

PetMotion::PetMotion(QString clipDirectory)
    : impl(std::make_unique<Impl>(
          clipDirectory.isEmpty()
              ? QDir(QCoreApplication::applicationDirPath()).filePath("res/idle")
              : clipDirectory))
{
}
PetMotion::~PetMotion() = default;

void PetMotion::setActivity(PetActivity activity, int direction)
{
    if (impl->activity != activity && activity == PetActivity::Idle)
    {
        impl->idleIndex = -1;
        impl->previous = -1;
        impl->idleFrame = 0;
    }
    if (impl->activity != activity)
    {
        ++impl->commandRevision;
        impl->gaitFrame = 0;
        impl->windowFrame = 0;
        if (impl->activity == PetActivity::Walk && activity != PetActivity::Walk)
            impl->movingWindow = -1;
    }
    impl->activity = activity;
    impl->direction = direction;
    if (impl->bound)
        impl->motion.SetActivity(activityOf(activity), direction);
    if (activity != PetActivity::Idle)
    {
        impl->ending = true;
        impl->clearManualClock();
    }
}

void PetMotion::apply(RigBridge &rig, RigPose &pose, double dt)
{
    auto &p = *impl;
    if (p.knownRevision != sharedChoiceRevision)
    {
        const auto shared = motionSettings().value("motion/disabledGestures").toStringList();
        p.sharedDisabled = shared;
        if (!p.ownChoices)
            p.disabled = shared;
        p.automatic = motionSettings().value("motion/automaticGestures", true).toBool();
        if (!p.automatic && p.shotIsGesture)
            p.ending = true;
        p.configure();
        p.knownRevision = sharedChoiceRevision;
    }
    if (p.bound != &rig)
    {
        p.motion = GeneratedMotion{};
        p.mapping.bones = rig.Description().bones;
        p.mapping.boneAliases = rig.Description().boneAliases;
        p.mapping.morphAliases = rig.Description().morphAliases;
        p.motion.Setup(rig.Description(), {});
        p.configure();
        p.motion.SetActivity(activityOf(p.activity), p.direction);
        p.bound = &rig;
        p.shotNeedsBind = true;
        p.expressionNeedsBind = bool(p.expression);
        p.bindingsChanged = true;
    }
    dt = std::clamp(dt, 0., .1);
    if (p.bindingsChanged)
    {
        p.configureRig();
        p.bindingsChanged = false;
    }
    p.clock += dt;
    const bool waiting = p.requested || p.clock >= p.nextOccasional;
    if (!p.talking && waiting && !p.lists[VmdUse::Occasional].empty() && !p.shot &&
        (p.requested || idleAtBreak()) &&
        (p.activity == PetActivity::Idle || p.activity == PetActivity::Sit ||
         p.activity == PetActivity::Hang || p.activity == PetActivity::Lie))
    {
        if (p.ground)
            p.ground();
        setActivity(PetActivity::Idle, p.direction);
        p.requested = false;
        p.nextOccasional = 1e30;
        p.start(p.lists[VmdUse::Occasional].front().data, Impl::Shot::Occasional);
    }
    p.speed = -1;
    const bool window = p.sampleWindow(pose, dt);
    if (!window)
    {
        p.motion.SetPerch(false, false, 0);
        p.sampleGait(pose, dt);
    }
    if (p.activity == PetActivity::Idle)
        p.sampleIdle(pose, dt);
    p.motion.SetGeneratedIdle(!p.authored && p.idle.empty(), true);
    p.motion.SetGesturesAllowed(!p.shot);
    p.motion.Apply(pose, dt, true);
    if (!window && p.motion.ClipGait())
        p.speed = p.motion.GroundSpeed();
    if (const int clip = p.motion.TakeClipRequest(); clip >= 0)
        p.start(p.choices.at(size_t(clip) + GeneratedMotion::GestureCount).clip,
                Impl::Shot::Gesture);
    if (p.shot)
    {
        if (p.shotNeedsBind)
        {
            p.binding = p.shot->bind(rig.Description());
            p.shotNeedsBind = false;
        }
        const float fadeSeconds = p.shotIsGesture ? .7f : p.ending ? .45f : .3f;
        if (!p.ending)
        {
            if (p.manualClock)
            {
                const double seconds = p.manualClock();
                p.frame = std::min(p.manualStartFrame + frameForSeconds(
                                       std::isfinite(seconds) ? std::max(0., seconds) : 0.),
                                   p.shot->lastFrame());
            }
            else
                p.frame = std::min(p.frame + dt * 30., p.shot->lastFrame());
            p.weight = std::min(1.f, p.weight + float(dt) / fadeSeconds);
            p.ending = p.frame >= p.shot->lastFrame();
            if (p.ending)
                p.manualClock = {};
        }
        else
            p.weight = std::max(0.f, p.weight - float(dt) / fadeSeconds);
        if (p.weight <= 0.f && p.ending)
        {
            if (p.source == Impl::Shot::Occasional && !p.lists[VmdUse::Occasional].empty())
                p.nextOccasional = p.clock + 90 + QRandomGenerator::global()->bounded(151);
            p.shot.reset();
            p.expression.reset();
            p.clearManualClock();
        }
        else
        {
            const float blend = p.weight * p.weight * (3.f - 2.f * p.weight);
            p.shot->sample(p.binding, p.frame, blend, pose);
            if (p.expression)
            {
                if (p.expressionNeedsBind)
                {
                    p.expressionBinding = p.expression->bind(rig.Description());
                    p.expressionNeedsBind = false;
                }
                // Expression tracks are authored against the song, not the body VMD's
                // start frame, so they always follow the shared music clock and
                // replace the facial morphs whole instead of fading in with the body.
                const double seconds = p.manualClock ? p.manualClock() : p.frame / 30.;
                const double expressionFrame = p.manualClock
                    ? frameForSeconds(std::isfinite(seconds) ? std::max(0., seconds) : 0.)
                    : p.frame;
                p.expression->sampleMorphs(p.expressionBinding, expressionFrame, 1, pose);
            }
        }
    }
    p.turn(pose, dt);
    for (const auto &[index, value] : p.face)
    {
        auto &key = pose.morphKeys.at(size_t(index));
        key.value = std::max(key.value, value);
        key.active = true;
    }
}

void PetMotion::setAuthoredIdle(bool on)
{
    impl->authored = on;
}
void PetMotion::setCarryVelocity(float x, float y)
{
    impl->motion.SetCarryVelocity(x, y);
}
void PetMotion::land(float speed)
{
    impl->motion.Land(speed);
}
bool PetMotion::react(bool head)
{
    if (impl->manualSynced)
    {
        impl->shot.reset();
        impl->expression.reset();
        impl->clearManualClock();
    }
    if (impl->shot || impl->motion.Reacting())
        return false;
    if (!impl->click.empty() && impl->activity == PetActivity::Idle)
    {
        impl->lastClick = Impl::pick(impl->click.size(), impl->lastClick);
        impl->start(impl->click[size_t(impl->lastClick)].data, Impl::Shot::Click);
        ++impl->commandRevision;
        return true;
    }
    const bool reacted = impl->motion.React(head);
    if (reacted)
        ++impl->commandRevision;
    return reacted;
}
void PetMotion::setConversationPose(bool engaged, float yaw, float pitch)
{
    impl->talking = engaged;
    impl->faceTarget = engaged ? yaw : 0;
    impl->lookPitch = engaged ? pitch : 0;
}
bool PetMotion::headBusy() const
{
    return impl->talking || bool(impl->shot) || impl->motion.HeadBusy();
}
bool PetMotion::faceBusy() const
{
    return bool(impl->shot) || impl->motion.FaceBusy();
}
bool PetMotion::automatic() const
{
    return impl->automatic;
}
void PetMotion::setAutomatic(bool on)
{
    impl->automatic = on;
    impl->motion.SetAutoGestures(on && impl->idle.empty());
    if (!on)
    {
        impl->motion.EndGestures();
        if (impl->shotIsGesture)
            impl->ending = true;
    }
}
bool PetMotion::preview(const QString &key)
{
    if (impl->activity != PetActivity::Idle)
        return false;
    for (const auto &item : impl->choices)
        if (item.key.compare(key, Qt::CaseInsensitive) == 0)
        {
            if (item.clip)
            {
                impl->start(item.clip, Impl::Shot::Gesture);
                ++impl->commandRevision;
                return true;
            }
            impl->shot.reset();
            impl->expression.reset();
            impl->clearManualClock();
            const bool started = impl->motion.PlayGesture(item.key.toStdWString());
            if (started)
                ++impl->commandRevision;
            return started;
        }
    if(key=="thumbsup"||key=="surprised")
    {
        impl->shot.reset();
        impl->expression.reset();
        impl->clearManualClock();
        const bool started=impl->motion.Emote(key.toStdWString());
        if(started)++impl->commandRevision;
        return started;
    }
    return false;
}
void PetMotion::setCharacterPath(const std::filesystem::path &path)
{
    ++impl->commandRevision;
    impl->modelGroup = modelMotionGroup(path);
    for (auto &[use, list] : impl->lists)
        list.clear();
    impl->source = Impl::Shot::Preview;
    impl->shot.reset();
    impl->expression.reset();
    impl->clearManualClock();
    impl->sharedDisabled = motionSettings().value("motion/disabledGestures").toStringList();
    impl->ownChoices = motionSettings().value(impl->modelGroup + "/ownGestures", false).toBool();
    impl->personalDisabled =
        motionSettings()
            .value(impl->modelGroup + "/disabledGestures", impl->sharedDisabled)
            .toStringList();
    impl->disabled = impl->ownChoices ? impl->personalDisabled : impl->sharedDisabled;
    for (const auto &slot : slots)
    {
        const auto stored = motionSettings().value(impl->modelGroup + "/" + slot.id).toStringList();
        QString error;
        if (!setVmdList(slot.use, stored, error))
            qWarning("Cannot restore VMD playlist: %s", qPrintable(error));
    }
    // An opened motion is requested immediately by the user; at startup it returns to its timer.
    impl->requested = false;
    impl->nextOccasional = impl->lists[VmdUse::Occasional].empty()
                               ? 1e30
                               : impl->clock + 60 + QRandomGenerator::global()->bounded(121);
}
QStringList PetMotion::files(VmdUse use) const
{
    QStringList out;
    for (const auto &clip : impl->lists[use])
        out.push_back(clip.file);
    return out;
}
bool PetMotion::setVmdList(VmdUse use, const QStringList &paths, QString &error)
{
    const auto &slot = slotFor(use);
    QStringList unique = paths;
    unique.removeDuplicates();
    error.clear();
    if (!slot.multiple && unique.size() > 1)
    {
        error = QStringLiteral("此动作只使用一个 VMD。");
        return false;
    }
    std::vector<Impl::Clip> clips;
    for (const auto &path : unique)
    {
        try
        {
            Impl::Clip clip;
            clip.file = path;
            clip.data = std::make_shared<VmdMotion>(path);
            if (use == VmdUse::Walk || use == VmdUse::Run)
            {
                clip.gaitSpeed = clip.data->gaitSpeed();
                if (clip.gaitSpeed <= 0)
                {
                    error = QStringLiteral("无法测量脚落地时的速度，请选择原地踏步的循环动作。");
                    return false;
                }
            }
            if (use == VmdUse::Face && impl->bound &&
                clip.data->usualFace(clip.data->bind(impl->mapping)).empty())
            {
                error = QStringLiteral("第 0 帧没有此模型可用的正权重表情。");
                return false;
            }
            clips.push_back(std::move(clip));
        }
        catch (const std::exception &e)
        {
            error = path + ": " + QString::fromUtf8(e.what());
            return false;
        }
    }
    impl->lists[use] = std::move(clips);
    if (use == VmdUse::Idle)
    {
        impl->idleIndex = impl->previous = -1;
        impl->idleFrame = 0;
        impl->motion.EndGestures();
        if (impl->shotIsGesture)
            impl->ending = true;
    }
    else if (use == VmdUse::Click)
    {
        impl->lastClick = -1;
        if (impl->source == Impl::Shot::Click)
            impl->ending = true;
    }
    else if (use == VmdUse::Window)
        clearWindowPose();
    else if (use == VmdUse::Occasional)
    {
        if (impl->shot && (impl->source == Impl::Shot::Occasional || !unique.empty()))
            impl->ending = true;
        impl->requested = !unique.isEmpty();
        impl->nextOccasional = 1e30;
    }
    if (!impl->modelGroup.isEmpty())
        motionSettings().setValue(impl->modelGroup + "/" + slot.id, unique);
    impl->bindingsChanged = true;
    impl->configure();
    return true;
}
bool PetMotion::idleAtBreak() const
{
    if (impl->activity != PetActivity::Idle || impl->idleIndex < 0 || impl->previous >= 0)
        return true;
    const auto last = impl->idle.at(size_t(impl->idleIndex)).data->lastFrame();
    const double end = impl->idle.size() == 1 ? last : std::max(last, 120.) - 18;
    return impl->idleFrame <= 12 || end - impl->idleFrame <= 12;
}
void PetMotion::setGroundCallback(std::function<void()> callback)
{
    impl->ground = std::move(callback);
}
void PetMotion::clearWindowPose()
{
    impl->restWindow = impl->movingWindow = -1;
    impl->windowFrame = 0;
}
PetActivity PetMotion::chooseRestPose()
{
    clearWindowPose();
    std::vector<std::pair<PetActivity, int>> choices;
    if (!impl->disabled.contains("window:sit"))
        choices.emplace_back(PetActivity::Sit, -1);
    if (!impl->disabled.contains("window:hang"))
        choices.emplace_back(PetActivity::Hang, -1);
    for (size_t i = 0; i < impl->window.size(); ++i)
    {
        const auto &w = impl->window[i].window;
        if (!w.moving)
            choices.emplace_back(w.behind ? PetActivity::Hang : PetActivity::Sit, int(i));
    }
    if (choices.empty())
        return PetActivity::Sit;
    auto [pose, index] = choices.at(size_t(Impl::pick(choices.size(), -1)));
    impl->restWindow = index;
    return pose;
}
bool PetMotion::startWindowTravel(PetActivity rest)
{
    std::vector<int> matches;
    for (size_t i = 0; i < impl->window.size(); ++i)
    {
        const auto &w = impl->window[i].window;
        if (w.moving && w.behind == (rest == PetActivity::Hang))
            matches.push_back(int(i));
    }
    if (matches.empty())
        return false;
    impl->movingWindow = matches.at(size_t(Impl::pick(matches.size(), -1)));
    impl->windowFrame = 0;
    return true;
}
bool PetMotion::windowTravelActive() const
{
    return impl->movingWindow >= 0;
}
bool PetMotion::customWindowPose() const
{
    return impl->movingWindow >= 0 || impl->restWindow >= 0;
}
float PetMotion::travelSpeed() const
{
    return impl->speed;
}
float PetMotion::clipReach() const
{
    return impl->shot && impl->shotIsGesture ? impl->shotReach : 0;
}
float PetMotion::travelReach() const
{
    return impl->shot && impl->shotIsGesture && !impl->ending ? impl->shotReach : 0;
}
float PetMotion::centerReach() const
{
    return impl->shot ? impl->shotReach : 0;
}
bool PetMotion::blocksAutomaticTravel() const
{
    return impl->talking || impl->requested || travelReach() > 0 ||
           (impl->shot &&
            (impl->source == Impl::Shot::Occasional || impl->source == Impl::Shot::Preview ||
             impl->source == Impl::Shot::Click));
}
void PetMotion::stop()
{
    ++impl->commandRevision;
    impl->ending = true;
    impl->clearManualClock();
}
void PetMotion::reset()
{
    auto &p = *impl;
    ++p.commandRevision;
    p.shot.reset();
    p.expression.reset();
    p.expressionNeedsBind = false;
    p.clearManualClock();
    p.ending = false;
    p.weight = 0;
    p.frame = 0;
    p.shotIsGesture = false;
    p.shotReach = 0;
    p.requested = false;
    p.previous = -1;
    p.idleFrame = p.gaitFrame = p.windowFrame = 0;
    p.restWindow = p.movingWindow = -1;
    p.speed = -1;
    p.facing = 0;
    p.bound = nullptr;
    p.motion.ClearGestures();
    p.motion.ClearStops();
}
bool PetMotion::playing() const
{
    return bool(impl->shot);
}
bool PetMotion::playingOpenedMotion() const
{
    return impl->shot &&
           (impl->source == Impl::Shot::Occasional || impl->source == Impl::Shot::Preview);
}
bool PetMotion::playingSynced() const
{
    return impl->shot && impl->source == Impl::Shot::Preview && bool(impl->manualClock);
}
bool PetMotion::syncedEnding() const
{
    return impl->shot && impl->manualSynced && impl->ending;
}
double PetMotion::currentFrame() const
{
    return impl->frame;
}
std::uint64_t PetMotion::commandRevision() const
{
    return impl->commandRevision;
}
bool PetMotion::usesCustomIdle() const
{
    return !impl->idle.empty();
}
QStringList PetMotion::gestureNames() const
{
    QStringList keys;
    for (const auto &choice : impl->choices)
        if (!choice.clip)
            keys.push_back(choice.key);
    return keys;
}
mmp::sdk::MotionRef PetMotion::prepare(const QUrl&source,QString*error)const
{
    try {auto result=std::make_shared<VmdPreparedMotion>(std::make_shared<const VmdMotion>(source.toLocalFile()));result->source=source;return result;}
    catch(const std::exception&e){if(error)*error=QString::fromUtf8(e.what());return {};}
}
bool PetMotion::play(mmp::sdk::MotionRef body,double start,mmp::sdk::MotionClock clock,mmp::sdk::MotionRef expression,QString*error)
{
    const auto native=std::dynamic_pointer_cast<const VmdPreparedMotion>(body),prepared=std::dynamic_pointer_cast<const VmdPreparedMotion>(expression);
    if(!native||(expression&&!prepared)){if(error)*error=QStringLiteral("Unsupported prepared motion format");return false;}
    QString issue;const bool result=playVmdFrom(native->clip,start*30.,std::move(clock),prepared?prepared->clip:nullptr,issue);if(error)*error=issue;return result;
}
bool PetMotion::playVmd(const QString &path, QString &error, bool moveToGround)
{
    return playVmdFrom(path, 0, {}, error, moveToGround);
}
bool PetMotion::playVmdFrom(const QString &path, double startFrame, MotionClock clock,
                           QString &error, bool moveToGround)
{
    error.clear();
    if (!moveToGround && impl->activity != PetActivity::Idle)
    {
        error = QStringLiteral("请先让桌宠站立。");
        return false;
    }
    try
    {
        const auto clip = std::make_shared<VmdMotion>(path);
        return playVmdFrom(clip, startFrame, std::move(clock), error, moveToGround);
    }
    catch (const std::exception &e)
    {
        error = QString::fromUtf8(e.what());
        return false;
    }
}
bool PetMotion::playVmdFrom(std::shared_ptr<const VmdMotion> clip, double startFrame,
                           MotionClock clock, QString &error, bool moveToGround)
{
    error.clear();
    if (!clip)
    {
        error = QStringLiteral("VMD 动作尚未加载。");
        return false;
    }
    if (!moveToGround && impl->activity != PetActivity::Idle)
    {
        error = QStringLiteral("请先让桌宠站立。");
        return false;
    }
    if (moveToGround)
    {
        if (impl->ground)
            impl->ground();
        setActivity(PetActivity::Idle);
    }
    impl->start(std::move(clip), Impl::Shot::Preview, startFrame, std::move(clock));
    ++impl->commandRevision;
    return true;
}
bool PetMotion::playVmdFrom(std::shared_ptr<const VmdMotion> clip, double startFrame,
                           MotionClock clock, std::shared_ptr<const VmdMotion> expression,
                           QString &error, bool moveToGround)
{
    error.clear();
    if (!clip)
    {
        error = QStringLiteral("VMD 动作尚未加载。");
        return false;
    }
    if (!moveToGround && impl->activity != PetActivity::Idle)
    {
        error = QStringLiteral("请先让桌宠站立。");
        return false;
    }
    if (moveToGround)
    {
        if (impl->ground)
            impl->ground();
        setActivity(PetActivity::Idle);
    }
    impl->start(std::move(clip), Impl::Shot::Preview, startFrame, std::move(clock),
                std::move(expression));
    ++impl->commandRevision;
    return true;
}

void PetMotion::populateMenu(QMenu &parent)
{
    auto *motion = parent.addMenu(QStringLiteral("待机动作"));
    motion->setObjectName("petMotions");
    auto *automaticAction = motion->addAction(QStringLiteral("自动播放待机动作"));
    automaticAction->setObjectName("petAutoGestures");
    automaticAction->setCheckable(true);
    automaticAction->setChecked(automatic());
    QObject::connect(automaticAction, &QAction::toggled, motion,
                     [this](bool on) {
                         setAutomatic(on);
                         motionSettings().setValue("motion/automaticGestures",on);
                         ++sharedChoiceRevision;
                     });
    QObject::connect(motion, &QMenu::aboutToShow, motion, [this, automaticAction] {
        QSignalBlocker block(automaticAction);
        automaticAction->setChecked(automatic());
    });
    auto *previewMenu = motion->addMenu(QStringLiteral("立即播放"));
    previewMenu->setObjectName("petPreviewMotion");
    auto *selection = motion->addMenu(QStringLiteral("参与随机播放的动作"));
    auto *open = motion->addAction(QStringLiteral("播放本地 VMD…"));
    open->setObjectName("petPlayVmd");
    QObject::connect(open, &QAction::triggered, motion, [this, motion] {
        auto path = QFileDialog::getOpenFileName(motion, QStringLiteral("播放动作"), {},
                                                 QStringLiteral("MMD motion (*.vmd)"));
        if (path.isEmpty())
            return;
        QString error;
        if (!playVmd(path, error))
            QMessageBox::warning(motion, QStringLiteral("无法播放 VMD"), error);
    });
    auto *custom = motion->addMenu(QStringLiteral("角色专属 VMD"));
    for (const auto &slot : slots)
    {
        const auto use = slot.use;
        auto *kind = custom->addMenu(QString::fromUtf8(slot.label));
        kind->setObjectName("petVmdSlot_" + QString::fromLatin1(slot.id));
        auto choose = [this, kind, use](bool append) {
            const auto &config = slotFor(use);
            auto previous = files(use);
            const QString initial = previous.empty() ? QString{} : previous.back();
            QStringList selected;
            if (config.multiple)
                selected =
                    QFileDialog::getOpenFileNames(kind, QString::fromUtf8(config.label), initial,
                                                  QStringLiteral("MMD motion (*.vmd)"));
            else
            {
                const auto path =
                    QFileDialog::getOpenFileName(kind, QString::fromUtf8(config.label), initial,
                                                 QStringLiteral("MMD motion (*.vmd)"));
                if (!path.isEmpty())
                    selected << path;
            }
            if (selected.isEmpty())
                return;
            if (append)
                selected = previous + selected;
            QString error;
            if (!setVmdList(use, selected, error))
                QMessageBox::warning(kind, QStringLiteral("无法载入 VMD"), error);
        };
        kind->addAction(QStringLiteral("打开…"), kind, [choose] { choose(false); });
        QAction *add = nullptr;
        if (use == VmdUse::Idle || use == VmdUse::Window)
            add = kind->addAction(QStringLiteral("追加…"), kind, [choose] { choose(true); });
        auto *clear = kind->addAction(QStringLiteral("关闭"), kind, [this, use] {
            QString error;
            setVmdList(use, {}, error);
        });
        QObject::connect(kind, &QMenu::aboutToShow, kind, [this, kind, use, add, clear] {
            const auto paths = files(use);
            if (add)
                add->setEnabled(!paths.isEmpty());
            clear->setEnabled(!paths.isEmpty());
            clear->setText(paths.isEmpty() ? QStringLiteral("关闭")
                                           : QStringLiteral("关闭（%1）").arg(paths.size()));
            kind->setToolTipsVisible(true);
            clear->setToolTip(paths.join('\n'));
        });
    }
    QObject::connect(motion, &QMenu::aboutToShow, motion, [this, previewMenu, open] {
        previewMenu->setEnabled(impl->activity == PetActivity::Idle);
        open->setEnabled(impl->activity == PetActivity::Idle);
    });
    auto *own = selection->addAction(QStringLiteral("此角色单独设置"));
    own->setCheckable(true);
    QObject::connect(own, &QAction::toggled, selection, [this](bool on) {
        if (impl->ownChoices == on)
            return;
        impl->ownChoices = on;
        if (on && !motionSettings().contains(impl->modelGroup + "/disabledGestures"))
            impl->personalDisabled = impl->sharedDisabled;
        impl->disabled = on ? impl->personalDisabled : impl->sharedDisabled;
        if (!impl->modelGroup.isEmpty())
            motionSettings().setValue(impl->modelGroup + "/ownGestures", on);
        impl->configure();
    });
    auto *rest = selection->addMenu(QStringLiteral("窗口停留姿势"));
    for (auto [key, label] :
         {std::pair{"window:sit", "坐在窗口边缘"}, std::pair{"window:hang", "挂在窗口边缘"}})
    {
        auto *choice = rest->addAction(QString::fromUtf8(label));
        choice->setCheckable(true);
        choice->setObjectName("petRest_" + QString::fromLatin1(key));
        QObject::connect(rest, &QMenu::aboutToShow, rest, [this, choice, key] {
            QSignalBlocker block(choice);
            choice->setChecked(!impl->disabled.contains(key));
        });
        QObject::connect(choice, &QAction::toggled, rest, [this, key](bool on) {
            impl->disabled.removeAll(key);
            if (!on)
                impl->disabled.push_back(key);
            impl->saveDisabled();
        });
    }
    QObject::connect(selection, &QMenu::aboutToShow, selection, [this, own] {
        QSignalBlocker block(own);
        own->setEnabled(!impl->modelGroup.isEmpty());
        own->setChecked(impl->ownChoices);
        impl->sharedDisabled = motionSettings().value("motion/disabledGestures").toStringList();
        if (!impl->ownChoices)
            impl->disabled = impl->sharedDisabled;
        impl->configure();
    });
    auto *gestures = previewMenu->addMenu(QStringLiteral("角色小动作"));
    auto *clips = previewMenu->addMenu(QStringLiteral("内置 VMD"));
    auto *randomGestures = selection->addMenu(QStringLiteral("角色小动作"));
    auto *randomClips = selection->addMenu(QStringLiteral("内置 VMD"));
    for (const auto &item : impl->choices)
    {
        const auto key = item.key;
        auto *play = (item.clip ? clips : gestures)->addAction(item.label);
        play->setObjectName("petPreview_" + key);
        QObject::connect(play, &QAction::triggered, motion, [this, key] { preview(key); });
        auto *enabled = (item.clip ? randomClips : randomGestures)->addAction(item.label);
        enabled->setObjectName("petEnable_" + key);
        enabled->setCheckable(true);
        enabled->setChecked(!impl->disabled.contains(key));
        auto *group = item.clip ? randomClips : randomGestures;
        QObject::connect(group, &QMenu::aboutToShow, group, [this, enabled, key] {
            QSignalBlocker block(enabled);
            enabled->setChecked(!impl->disabled.contains(key));
        });
        QObject::connect(enabled, &QAction::toggled, motion, [this, key](bool on) {
            impl->disabled.removeAll(key);
            if (!on)
                impl->disabled.push_back(key);
            impl->saveDisabled();
        });
    }
}
} // namespace mmp::qtapp
