// SPDX-License-Identifier: MIT
#pragma once
#include <QString>
#include <mmp/sdk/Motion.hpp>
#include <QStringList>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>

class QMenu;
namespace mmp
{
class RigBridge;
struct RigPose;
namespace qtapp
{
class VmdMotion;
enum class PetActivity
{
    Idle,
    Walk,
    Fall,
    Held,
    Sit,
    Hang,
    Run,
    Jump,
    Lie
};

enum class VmdUse
{
    Idle,
    Click,
    Occasional,
    Window,
    Walk,
    Run,
    Face
};

class PetMotion final : public mmp::sdk::MotionPlayback
{
  public:
    explicit PetMotion(QString clipDirectory = {});
    ~PetMotion();
    void setActivity(PetActivity activity, int direction = 1);
    void apply(RigBridge &, RigPose &, double dt);
    void setAuthoredIdle(bool on);
    void setCarryVelocity(float vx, float vy);
    void land(float impactSpeed);
    bool react(bool head);
    void setConversationPose(bool engaged, float yaw, float pitch);
    bool preview(const QString &key);
    void setCharacterPath(const std::filesystem::path &path);
    bool setVmdList(VmdUse, const QStringList &paths, QString &error);
    void stop();
    void reset();
    bool playing() const;
    bool playingOpenedMotion() const;
    QStringList files(VmdUse) const;
    bool idleAtBreak() const;
    bool blocksAutomaticTravel() const;
    void setGroundCallback(std::function<void()> callback);
    PetActivity chooseRestPose();
    void clearWindowPose();
    bool startWindowTravel(PetActivity rest);
    bool windowTravelActive() const;
    bool customWindowPose() const;
    float travelSpeed() const; // host units per second, -1 for the normal desktop speed
    // Built-in gesture clip travel (host units): nonzero while the clip is layered, including
    // its fade out, so the desktop frame can stay wide enough for all of it.
    float clipReach() const;
    // The same reach while she must not walk off of her own accord (upstream GestureReach).
    float travelReach() const;
    // Max |センター X| of the current shot in host units, fixed at start for
    // every shot kind; lets the desktop frame widen once up front.
    float centerReach() const;
    bool usesCustomIdle() const;
    QStringList gestureNames() const;
    QStringList filePatterns()const override{return {"*.vmd"};}
    mmp::sdk::MotionRef prepare(const QUrl&,QString*error)const override;
    bool play(mmp::sdk::MotionRef,double,mmp::sdk::MotionClock,mmp::sdk::MotionRef,QString*error)override;
    void prepareForPlayback()override{setActivity(PetActivity::Idle);}
    double positionSeconds()const override{return currentFrame()/30.;}
    bool playVmd(const QString &path, QString &error, bool moveToGround = false);
    using MotionClock = std::function<double()>;
    bool playVmdFrom(const QString &path, double startFrame, MotionClock clock,
                     QString &error, bool moveToGround = false);
    // Reuse an immutable clip parsed off the GUI thread.
    bool playVmdFrom(std::shared_ptr<const VmdMotion> clip, double startFrame, MotionClock clock,
                     QString &error, bool moveToGround = false);
    // Layer an optional facial (expression) clip on top of the body motion.
    bool playVmdFrom(std::shared_ptr<const VmdMotion> clip, double startFrame, MotionClock clock,
                     std::shared_ptr<const VmdMotion> expression, QString &error,
                     bool moveToGround = false);
    bool playingSynced() const;
    bool syncedEnding() const;
    double currentFrame() const;
    // Changes when an explicit character command supersedes a pending playback request.
    std::uint64_t commandRevision() const;
    void setAutomatic(bool on);
    bool automatic() const;
    bool headBusy() const;
    bool faceBusy() const;
    void populateMenu(QMenu &parent);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace qtapp
} // namespace mmp
