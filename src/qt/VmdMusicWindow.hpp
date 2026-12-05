// SPDX-License-Identifier: MIT
#pragma once
#include <QString>
#include <QWidget>
#include <functional>
#include <memory>
#include <mmp/sdk/Motion.hpp>

namespace mmp::qtapp
{
class PetMotion;
class VmdMusicWindow final : public QWidget
{
  public:
    VmdMusicWindow(mmp::sdk::MotionPlayback &, std::function<void()> prepare,
                   QString identity = {}, QString name = {});
    VmdMusicWindow(mmp::sdk::MotionPlayback *, std::function<void()> prepare,
                   QString identity = {}, QString name = {});
    ~VmdMusicWindow() override;

  protected:
    void closeEvent(QCloseEvent *) override;
    void showEvent(QShowEvent *) override;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace mmp::qtapp
