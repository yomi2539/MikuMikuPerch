// SPDX-License-Identifier: MIT
#include "ConversationNetwork.hpp"
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkProxy>
#include <QRegularExpression>
#include <QTimer>
#include <memory>
namespace mmp::qtapp
{
namespace
{
QUrl routeUrl(const QString &base, const QString &route)
{
    QString root = base.trimmed();
    while (root.endsWith('/'))
        root.chop(1);
    return QUrl(root + route);
}
QNetworkRequest makeRequest(const QUrl &url, const QString &apiKey)
{
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    if (!apiKey.trimmed().isEmpty())
        req.setRawHeader("Authorization", "Bearer " + apiKey.trimmed().toUtf8());
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::ManualRedirectPolicy);
    req.setTransferTimeout(120000);
    return req;
}
QString visible(QString text)
{
    static const QRegularExpression hidden("<think>.*?(?:</think>|$)",
                                           QRegularExpression::DotMatchesEverythingOption);
    return text.remove(hidden).trimmed();
}
QString content(const QJsonObject &obj, const char *field)
{
    const auto choices = obj.value("choices").toArray();
    if (choices.isEmpty())
        return {};
    return choices.first().toObject().value(field).toObject().value("content").toString();
}
} // namespace
ConversationNetwork::ConversationNetwork(QObject *parent) : QObject(parent)
{
    network.setProxy(QNetworkProxy::NoProxy);
}
bool ConversationNetwork::allowed(const QUrl &u)
{
    const auto scheme = u.scheme().toLower();
    return u.isValid() && (scheme == "http" || scheme == "https") && !u.host().isEmpty() &&
           u.userInfo().isEmpty();
}
QNetworkReply *ConversationNetwork::request(const QString &base, QString route, QByteArray body,
                                            Response callback, bool get, const QString &apiKey)
{
    const auto url = routeUrl(base, route);
    if (!allowed(url))
    {
        callback({}, QStringLiteral("The address must be a valid HTTP or HTTPS service."));
        return nullptr;
    }
    auto req = makeRequest(url, apiKey);
    auto *reply = get ? network.get(req) : network.post(req, body);
    connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 read, qint64 total) {
        if (read > 64 * 1024 * 1024 || total > 64 * 1024 * 1024)
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [reply, cb = std::move(callback)] {
        const bool ok = reply->error() == QNetworkReply::NoError &&
                        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200;
        const auto body = reply->readAll();
        const QString error =
            ok ? QString{} : reply->errorString() + " " + QString::fromUtf8(body.left(256));
        reply->deleteLater();
        cb(body, error);
    });
    return reply;
}
QNetworkReply *ConversationNetwork::chat(const QString &base, const QString &model,
                                         const QJsonArray &messages, Text progress,
                                         std::function<void(QString, QString)> done,
                                         const QString &apiKey)
{
    const auto url = routeUrl(base, "/chat/completions");
    if (!allowed(url) || model.trimmed().isEmpty())
    {
        done({}, QStringLiteral("Choose a model in the talk settings and enter a valid HTTP or HTTPS address."));
        return nullptr;
    }
    QJsonObject body{{"model", model},
                     {"stream", true},
                     {"messages", messages},
                     {"chat_template_kwargs", QJsonObject{{"enable_thinking", false}}}};
    auto *r = network.post(makeRequest(url, apiKey),
                           QJsonDocument(body).toJson(QJsonDocument::Compact));
    struct Stream
    {
        QByteArray line, whole;
        QString text, error;
        bool sse = false;
    };
    auto state = std::make_shared<Stream>();
    auto consume = [r, state, progress] {
        auto part = r->readAll();
        if (state->whole.size() < 256 * 1024)
            state->whole += part.left(256 * 1024 - state->whole.size());
        state->line += part;
        for (qsizetype cut; (cut = state->line.indexOf('\n')) >= 0;)
        {
            auto line = state->line.first(cut).trimmed();
            state->line.remove(0, cut + 1);
            if (!line.startsWith("data:"))
                continue;
            state->sse = true;
            line = line.sliced(5).trimmed();
            if (line == "[DONE]")
                continue;
            auto data = QJsonDocument::fromJson(line).object();
            state->text += content(data, "delta");
            if (data.contains("error"))
                state->error = data["error"].toObject().value("message").toString("model error");
            if (state->text.size() > 65536)
            {
                state->error = "reply too long";
                r->abort();
                return;
            }
            if (progress)
                progress(visible(state->text));
        }
        if (state->line.size() > 256 * 1024)
        {
            state->error = "reply too large";
            r->abort();
        }
    };
    connect(r, &QIODevice::readyRead, this, consume);
    connect(r, &QNetworkReply::finished, this, [r, state, consume, done] {
        consume();
        auto obj = QJsonDocument::fromJson(state->whole).object();
        const QString answer = visible(state->sse ? state->text : content(obj, "message"));
        QString error = state->error;
        if (r->error() != QNetworkReply::NoError ||
            r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200)
            error =
                r->errorString() + " " + obj.value("error").toObject().value("message").toString();
        else if (error.isEmpty() && answer.isEmpty())
            error = QStringLiteral("The model returned no reply.");
        r->deleteLater();
        done(answer, error);
    });
    return r;
}
} // namespace mmp::qtapp
