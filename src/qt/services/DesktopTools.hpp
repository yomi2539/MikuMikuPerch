// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "../../Bond.hpp"
#include <QObject>
#include <QDateTime>
#include <QStringList>
#include <functional>
#include <memory>

class QWidget;

namespace mmp::qtapp
{
class DesktopPet;
class Updates;
class Visits;
class DesktopTools final : public QObject
{
  public:
    using Clock = std::function<QDateTime()>;
    explicit DesktopTools(QObject *parent = nullptr, Clock clock = {});
    ~DesktopTools() override;
    void bind(DesktopPet &pet, std::function<void()> addCharacter,
              std::function<void()> removeCharacter,
              std::function<void(const QString &)> announce = {}, DesktopPet *replacing = nullptr,
              std::function<void(MikuMikuPerch::BondAction)> reward = {});
    QStringList savedCharacters() const;
    void saveCharacters(const QStringList &modelPaths);
    QString handlePlannerRequest(const QString &userText);
    void notify(const QString &text);
    bool focusing() const;
    void capture(bool automatic = false, const QString &label = {});
    void bindUpdates(Updates &updates);
    void bindVisits(Visits &visits);

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
} // namespace mmp::qtapp
