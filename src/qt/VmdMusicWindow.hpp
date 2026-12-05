// SPDX-License-Identifier: MIT
#pragma once
#include <QString>
#include <QWidget>
#include <functional>
#include <memory>
#include <mmp/sdk/Motion.hpp>
#include <mmp/sdk/SceneMotion.hpp>

namespace mmp::qtapp
{
class PetMotion;
class VmdMusicWindow final : public QWidget
{
  public:
    VmdMusicWindow(mmp::sdk::MotionPlayback &, std::function<void()> prepare,
                   QString identity = {}, QString name = {});
    VmdMusicWindow(mmp::sdk::MotionPlayback *, std::function<void()> prepare,
                   QString identity = {}, QString name = {}, QWidget *sceneParent = nullptr);
    ~VmdMusicWindow() override;
    bool paused() const;
    void togglePause();
    void stop();

  protected:
    void closeEvent(QCloseEvent *) override;
    void showEvent(QShowEvent *) override;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
std::unique_ptr<sdk::SceneMotion> makeSceneMotion(QWidget *parent, const QString &modelPath, const QString &name);
} // namespace mmp::qtapp
