// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QByteArray>
#include <QImage>
#include <QObject>
#include <QString>
#include <functional>
#include <memory>
class QMenu;
namespace mmp::qtapp
{
class VisitGames final : public QObject
{
  public:
    explicit VisitGames(QObject *parent = nullptr);
    ~VisitGames() override;
    void populateMenu(QMenu &);
    void receive(const QByteArray &);
    void setPeer(const QString &ownName, const QString &peerName, const QImage &ownFace = {},
                 const QImage &peerFace = {});
    void setConnected(bool);
    void close();
    bool active() const;
    std::function<void(const QByteArray &)> send;
    std::function<void(const QString &)> notify;

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
} // namespace mmp::qtapp
