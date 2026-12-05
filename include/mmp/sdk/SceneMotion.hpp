// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QString>
#include <memory>

class QWidget;
namespace mmp { class RigBridge; struct RigPose; }

namespace mmp::sdk
{
// An isolated host player. Destroy it before its parent widget. The scene owns
// the avatar and supplies its pose each frame, including the motion fade-out.
class SceneMotion
{
  public:
    virtual ~SceneMotion() = default;
    virtual void showPlayer() = 0;
    virtual bool playing() const = 0;
    virtual bool paused() const = 0;
    virtual void togglePause() = 0;
    virtual void stop() = 0;
    virtual void apply(RigBridge &, RigPose &, double dt) = 0;
};

// Optional capability queried by dynamic_cast on HostServices. This keeps
// existing hosts' and plugins' virtual tables unchanged.
class SceneMotionHost
{
  public:
    virtual ~SceneMotionHost() = default;
    virtual std::unique_ptr<SceneMotion> createSceneMotion(QWidget *parent, const QString &modelPath,
                                                           const QString &name) = 0;
};
}
