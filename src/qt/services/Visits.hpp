// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "../visit/VisitLink.hpp"
#include <QObject>
#include <QString>
#include <functional>
#include <memory>

namespace mmp::qtapp
{
class DesktopPet;
class Visits final : public QObject
{
  public:
    explicit Visits(QObject *parent = nullptr);
    ~Visits() override;
    void bind(DesktopPet &pet, const QString &name, std::function<void(const QString &)> announce);
    void unbind(DesktopPet &pet);
    void setEnabled(bool enabled);
    bool enabled() const;
    bool listen(DesktopPet &pet, const QString &where = {}, QString *error = nullptr);
    bool join(DesktopPet &pet, const QString &address, QString *error = nullptr);
    QString address() const;
    MikuMikuDesktopPerch::Visit::Status state() const;
    void stop();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace mmp::qtapp
