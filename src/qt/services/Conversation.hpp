// SPDX-License-Identifier: MIT
#pragma once
#include "../../Bond.hpp"
#include <mmp/sdk/Avatar.hpp>
#include "../PetMotion.hpp"
#include <QString>
#include <functional>
class QMenu;
class QWidget;
namespace mmp
{
class Character;
}
namespace mmp::qtapp
{
class Conversation final
{
  public:
    Conversation(QWidget &pet, mmp::sdk::AvatarRef, PetMotion &,
                 std::function<PetActivity()> activity, std::function<void(int)> walk,
                 std::function<void()> stand, Conversation *replacing = nullptr);
    ~Conversation();
    void populateMenu(QMenu &);
    void openTalk();
    bool startBanter();
    void clicked(bool head);
    void tick(double dt);
    void setWindowHandlers(std::function<void(int)> run, std::function<bool()> onWindow,
                           std::function<bool()> focusing);
    void setMilestonePhoto(std::function<void(const QString &)>);
    void setPlannerHandler(std::function<bool(const QString &)>);
    QString name() const;
    QString persona() const;
    int bondStage() const;
    void say(QString text, QString soundFile = {});
    void rewrite(QString prompt, std::function<void(QString)>);
    bool talk(QString message);
    bool busy() const;
    void award(MikuMikuPerch::BondAction action);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace mmp::qtapp
