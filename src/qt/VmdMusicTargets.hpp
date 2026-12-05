// SPDX-License-Identifier: MIT
#pragma once
#include <QObject>
#include <mmp/sdk/Motion.hpp>
#include <QString>
#include <functional>
#include <vector>

namespace mmp::qtapp
{
class PetMotion;

// A desktop character that the VMD music manager can drive.
struct VmdMusicTarget
{
    QString identity;
    QString name;
    mmp::sdk::MotionPlayback *motion = nullptr;
    std::function<void()> prepare;
    std::shared_ptr<mmp::sdk::MotionPlayback> lease;
};

// Normalize a model path so entries keep matching the same character.
QString vmdMusicIdentity(const QString &path);

// Every live DesktopPet registers itself here, so any manager can list and
// control all characters on the desktop without owning them.
class VmdMusicTargets final : public QObject
{
    Q_OBJECT
  public:
    static VmdMusicTargets &instance();
    void add(VmdMusicTarget target);
    void remove(mmp::sdk::MotionPlayback *motion);
    std::vector<VmdMusicTarget> all() const;

  Q_SIGNALS:
    void changed();

  private:
    explicit VmdMusicTargets(QObject *parent);
    std::vector<VmdMusicTarget> targets;
};
} // namespace mmp::qtapp
