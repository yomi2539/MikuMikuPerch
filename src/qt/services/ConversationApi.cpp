// SPDX-License-Identifier: MIT
#include "ConversationApi.hpp"
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QTcpSocket>
#include <QUrlQuery>
#include <cmath>
#include <memory>

namespace mmp::qtapp
{
namespace
{
QByteArray json(QJsonObject object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}
void reply(QTcpSocket *socket, const ApiResult &result)
{
    const auto body = json(result.json);
    const QByteArray status = result.code == 200   ? "OK"
                              : result.code == 400 ? "Bad Request"
                              : result.code == 403 ? "Forbidden"
                              : result.code == 404 ? "Not Found"
                              : result.code == 405 ? "Method Not Allowed"
                              : result.code == 409 ? "Conflict"
                              : result.code == 413 ? "Content Too Large"
                                                   : "Service Unavailable";
    socket->write("HTTP/1.1 " + QByteArray::number(result.code) + " " + status +
                  "\r\nContent-Type: application/json; charset=utf-8\r\nCache-Control: "
                  "no-store\r\nConnection: close\r\nContent-Length: " +
                  QByteArray::number(body.size()) + "\r\n\r\n" + body);
    socket->disconnectFromHost();
}
} // namespace

ConversationApi::ConversationApi(QObject *parent) : QObject(parent)
{
    heartbeat.setInterval(15000);
    connect(&heartbeat, &QTimer::timeout, this, [this] {
        for (auto *socket : streams.keys())
            if (socket->bytesToWrite() > 65536)
                socket->abort();
            else
                socket->write(": ping\n\n");
    });
}
ConversationApi &ConversationApi::instance()
{
    static ConversationApi api;
    return api;
}
void ConversationApi::add(CharacterEndpoint *c, CharacterEndpoint *replacing)
{
    const auto slot = replacing ? characters.indexOf(replacing) : -1;
    if (slot >= 0)
        characters[slot] = c;
    else if (!characters.contains(c))
        characters.push_back(c);
}
void ConversationApi::remove(CharacterEndpoint *c)
{
    characters.removeAll(c);
    if (characters.isEmpty())
        close();
}
bool ConversationApi::listen(quint16 requested, QString &error)
{
    if (enabled() && port() == requested)
        return true;
    auto next = std::make_unique<QTcpServer>();
    if (!next->listen(QHostAddress::LocalHost, requested))
    {
        error = next->errorString();
        return false;
    }
    close();
    server = std::move(next);
    connect(server.get(), &QTcpServer::newConnection, this, [this] {
        while (server->hasPendingConnections())
            accept(server->nextPendingConnection());
    });
    heartbeat.start();
    return true;
}
void ConversationApi::close()
{
    heartbeat.stop();
    if (!server)
        return;
    server->close();
    for (auto *socket : server->findChildren<QTcpSocket *>())
        socket->abort();
    server.reset();
    streams.clear();
}
bool ConversationApi::externalChat() const
{
    return streams.values().contains(true);
}
void ConversationApi::publish(CharacterEndpoint *c, QByteArray event, QJsonObject data)
{
    const auto id = characters.indexOf(c);
    if (id < 0)
        return;
    data["character"] = int(id) + 1;
    auto bytes = "event: " + event + "\ndata: " + json(data) + "\n\n";
    for (auto *socket : streams.keys())
        if (socket->bytesToWrite() > 65536)
            socket->abort();
        else
            socket->write(bytes);
}
void ConversationApi::accept(QTcpSocket *socket)
{
    struct Request
    {
        QByteArray data;
        bool done = false;
    };
    const auto request = std::make_shared<Request>();
    constexpr qsizetype maxHeader = 16 * 1024, largeLimit = 16 * 1024 * 1024,
                        standardLimit = 64 * 1024;
    socket->setReadBufferSize(largeLimit + maxHeader + 4);
    connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
        streams.remove(socket);
        socket->deleteLater();
    });
    QTimer::singleShot(15000, socket, [socket, request] {
        if (!request->done)
            socket->abort();
    });
    auto read = [this, socket, request] {
        if (request->done)
            return;
        const auto finish = [&](ApiResult result) {
            request->done = true;
            reply(socket, result);
        };
        auto &bytes = request->data;
        if (socket->bytesAvailable() > largeLimit + maxHeader + 4 - bytes.size())
        {
            finish(apiError(413, "request too large"));
            return;
        }
        bytes += socket->readAll();
        const auto end = bytes.indexOf("\r\n\r\n");
        if (end > maxHeader || (end < 0 && bytes.size() > maxHeader))
        {
            finish(apiError(413, "header too large"));
            return;
        }
        if (end < 0)
            return;
        const auto lines = bytes.first(end).split('\n');
        const auto first = lines.front().trimmed().split(' ');
        if (first.size() != 3 || !first[1].startsWith('/'))
        {
            finish(apiError(400, "bad request line"));
            return;
        }
        const auto method = first[0];
        const QUrl url = QUrl::fromEncoded(first[1]);
        const auto path = url.path();
        QHash<QByteArray, QByteArray> headers;
        for (const auto &line : lines.sliced(1))
        {
            const auto sep = line.indexOf(':');
            if (sep < 1)
            {
                finish(apiError(400, "bad header"));
                return;
            }
            const auto key = line.first(sep).trimmed().toLower();
            if (headers.contains(key))
            {
                finish(apiError(400, "duplicate header"));
                return;
            }
            headers.insert(key, line.sliced(sep + 1).trimmed().toLower());
        }
        auto host = headers.value("host"), suffix = ":" + QByteArray::number(port());
        if (host.endsWith(suffix))
            host.chop(suffix.size());
        if (headers.contains("origin") ||
            (host != "127.0.0.1" && host != "localhost" && host != "[::1]") || method == "OPTIONS")
        {
            finish(apiError(403, "only local programs may use the API"));
            return;
        }
        if (headers.contains("transfer-encoding"))
        {
            finish(apiError(400, "use Content-Length"));
            return;
        }
        bool valid = true;
        const auto length =
            headers.contains("content-length") ? headers["content-length"].toLongLong(&valid) : 0;
        const bool raw = path == "/motion" && headers.value("content-type").split(';').front() ==
                                                  "application/octet-stream";
        if (!valid || length < 0)
        {
            finish(apiError(400, "invalid Content-Length"));
            return;
        }
        if (length > (raw || path == "/say" ? largeLimit : standardLimit))
        {
            finish(apiError(413, "body too large"));
            return;
        }
        if (bytes.size() - end - 4 < length)
            return;
        QByteArray body = bytes.mid(end + 4, length);
        request->done = true;
        bytes.clear();
        const QUrlQuery query(url);
        if (path == "/events")
        {
            if (method != "GET")
            {
                finish(apiError(405, "use GET"));
                return;
            }
            if (streams.size() >= 8)
            {
                finish(apiError(503, "too many event streams"));
                return;
            }
            streams.insert(socket, query.queryItemValue("chat") == "external");
            socket->write(
                "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream; charset=utf-8\r\nConnection: "
                "keep-alive\r\nCache-Control: no-store\r\n\r\nevent: hello\ndata: " +
                json({{"chat", externalChat() ? "external" : "app"}}) + "\n\n");
            return;
        }
        if (path == "/state" || path == "/gestures")
        {
            if (method != "GET")
            {
                finish(apiError(405, "use GET"));
                return;
            }
            if (path == "/gestures")
            {
                finish({200, characters.empty() ? QJsonObject{{"ok", true}}
                                                : characters.front()->gestures()});
                return;
            }
            QJsonArray pets;
            for (auto *pet : characters)
            {
                auto state = pet->state();
                state["character"] = int(pets.size() + 1);
                pets.append(state);
            }
            finish({200,
                    {{"ok", true},
                     {"version", QCoreApplication::applicationVersion()},
                     {"externalChat", externalChat()},
                     {"characters", pets}}});
            return;
        }
        const QStringList commands = {"/say",    "/talk",        "/gesture",
                                      "/motion", "/motion/stop", "/walk"};
        if (!commands.contains(path))
        {
            finish(apiError(404, "no such command"));
            return;
        }
        if (method != "POST")
        {
            finish(apiError(405, "use POST"));
            return;
        }
        QJsonObject args;
        if (!raw && !body.isEmpty())
        {
            const auto doc = QJsonDocument::fromJson(body);
            if (!doc.isObject())
            {
                finish(apiError(400, "body must be a JSON object"));
                return;
            }
            args = doc.object();
        }
        int id = 1;
        if (args.contains("character"))
            id = args.value("character").toInt(-1);
        else if (query.hasQueryItem("character"))
            id = query.queryItemValue("character").toInt();
        if (id < 1 || id > characters.size())
        {
            finish(apiError(404, "no such character"));
            return;
        }
        auto result = characters[id - 1]->command(path, url, args, raw ? body : QByteArray{});
        if (result.prepare)
        {
            const QPointer<QTcpSocket> target = socket;
            result.prepare([target](int code, QJsonObject body) {
                if (target && target->state() == QAbstractSocket::ConnectedState)
                    reply(target, {code, std::move(body)});
            });
        }
        else
            finish(std::move(result));
    };
    connect(socket, &QTcpSocket::readyRead, socket, read);
    read();
}
} // namespace mmp::qtapp
