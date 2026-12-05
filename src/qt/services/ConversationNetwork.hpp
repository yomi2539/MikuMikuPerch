// SPDX-License-Identifier: MIT
#pragma once
#include <QJsonArray>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <functional>
namespace mmp::qtapp
{
class ConversationNetwork final : public QObject
{
  public:
    using Response = std::function<void(QByteArray, QString)>;
    using Text = std::function<void(QString)>;
    explicit ConversationNetwork(QObject *parent = nullptr);
    static bool local(const QUrl &);
    QNetworkReply *request(const QString &base, QString route, QByteArray body, Response callback,
                           bool get = false);
    QNetworkReply *chat(const QString &base, const QString &model, const QJsonArray &messages,
                        Text progress, std::function<void(QString, QString)> done);

  private:
    QNetworkAccessManager network;
};
} // namespace mmp::qtapp
