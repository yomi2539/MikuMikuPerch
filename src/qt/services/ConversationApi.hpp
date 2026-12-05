// SPDX-License-Identifier: MIT
#pragma once
#include <QJsonObject>
#include <QObject>
#include <QTcpServer>
#include <QTimer>
#include <QUrl>
#include <functional>
#include <memory>
namespace mmp::qtapp
{
struct ApiResult
{
    using Finish = std::function<void(int, QJsonObject)>;
    int code = 200;
    QJsonObject json{{"ok", true}};
    std::function<void(Finish)> prepare;
};
inline ApiResult apiError(int code, const QString &message)
{
    return {code, {{"ok", false}, {"error", message}}};
}

class ConversationApi final : public QObject
{
  public:
    using Command = std::function<ApiResult(QString, QUrl, QJsonObject, QByteArray)>;
    struct CharacterEndpoint
    {
        std::function<QJsonObject()> state;
        std::function<QJsonObject()> gestures;
        Command command;
    };
    explicit ConversationApi(QObject *parent = nullptr);
    static ConversationApi &instance();
    void add(CharacterEndpoint *, CharacterEndpoint *replacing = nullptr);
    void remove(CharacterEndpoint *);
    bool listen(quint16 port, QString &error);
    void close();
    bool enabled() const
    {
        return server && server->isListening();
    }
    quint16 port() const
    {
        return server ? server->serverPort() : 0;
    }
    bool externalChat() const;
    void publish(CharacterEndpoint *, QByteArray event, QJsonObject data);

  private:
    std::unique_ptr<QTcpServer> server;
    QTimer heartbeat;
    QList<CharacterEndpoint *> characters;
    QHash<QTcpSocket *, bool> streams;
    void accept(QTcpSocket *);
};
} // namespace mmp::qtapp
