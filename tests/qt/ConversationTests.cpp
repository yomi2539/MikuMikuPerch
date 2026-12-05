// SPDX-License-Identifier: MIT
#include "../../src/Bond.hpp"
#include "../../src/Memory.hpp"
#include "Character.hpp"
#include "pmx/OriginalModel.hpp"
#include "services/CharacterData.hpp"
#include "services/CharacterPersona.hpp"
#include "services/Conversation.hpp"
#include "services/ConversationApi.hpp"
#include "services/ConversationMouth.hpp"
#include "services/ConversationNetwork.hpp"
#include "services/ConversationTextFiles.hpp"
#include "services/ConversationVoice.hpp"
#include <QApplication>
#include <QDataStream>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QPointer>
#include <QSettings>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <cstdio>

using namespace mmp;
using namespace mmp::qtapp;
using namespace MikuMikuPerch;
namespace
{
void need(bool b, const char *message)
{
    if (!b)
        throw std::runtime_error(message);
}
void wait(const std::function<bool()> &predicate, const char *message)
{
    QElapsedTimer t;
    t.start();
    while (!predicate() && t.elapsed() < 8000)
    {
        QApplication::processEvents(QEventLoop::AllEvents, 30);
        QThread::msleep(2);
    }
    need(predicate(), message);
}
} // namespace
int main(int argc, char **argv)
{
    QTemporaryDir dir;
    qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
    qputenv("XDG_DATA_HOME", dir.path().toUtf8());
    QApplication app(argc, argv);
    app.setApplicationName("MmpConversationTest-" + QFileInfo(dir.path()).fileName());
    QStandardPaths::setTestModeEnabled(true);
    try
    {
        need(argc == 3, "pass character profile and idle directory");
        QWidget widget;
        const auto file = std::filesystem::path(argv[1]);
        std::shared_ptr<Character> character =
            openOriginalModel(file);
        PetMotion motion(QString::fromLocal8Bit(argv[2]));
        character->Update(.03,
                          [&](RigBridge &r, RigPose &p, double dt) { motion.apply(r, p, dt); });
        if (file.extension() == ".pmx")
        {
            auto advance = [&](int count) {
                for (int i = 0; i < count; ++i)
                    character->Update(1. / 30., [&](RigBridge &r, RigPose &p, double dt) {
                        motion.apply(r, p, dt);
                    });
            };
            auto bone = [&](const char *name) {
                Vec3 p;
                need(character->BonePosition(name, p), "PMX semantic joint missing");
                return p;
            };
            motion.setAutomatic(false);
            advance(30);
            auto left = bone("leftHand"), right = bone("rightHand"), hip = bone("hip");
            need(motion.preview("wave"), "PMX wave preview failed");
            advance(30);
            need(std::max(Length(bone("leftHand") - left), Length(bone("rightHand") - right)) >
                     .08f,
                 "PMX solver did not move a wrist");
            motion.setActivity(PetActivity::Sit);
            advance(35);
            need(bone("hip").y < hip.y - .15f, "PMX pelvis did not lower for sitting");
            motion.setActivity(PetActivity::Hang);
            advance(35);
            need(bone("head").y < hip.y, "PMX head did not reach the window edge");
            motion.setActivity(PetActivity::Idle);
            advance(35);
        }
        int distance = 0, sessions = 0, queries = 0, waves = 0;
        QList<QByteArray> prompts;
        bool delayWav = false;
        QPointer<QTcpSocket> delayed;
        QByteArray wav;
        QDataStream sound(&wav, QIODevice::WriteOnly);
        sound.setByteOrder(QDataStream::LittleEndian);
        constexpr int count = 16000;
        sound.writeRawData("RIFF", 4);
        sound << quint32(36 + count * 2);
        sound.writeRawData("WAVEfmt ", 8);
        sound << quint32(16) << quint16(1) << quint16(1) << quint32(16000) << quint32(32000)
              << quint16(2) << quint16(16);
        sound.writeRawData("data", 4);
        sound << quint32(count * 2);
        for (int i = 0; i < count; ++i)
            sound << qint16(1200 * std::sin(i * .08));

        QTcpServer model;
        need(model.listen(QHostAddress::LocalHost), "fake model port unavailable");
        QObject::connect(&model, &QTcpServer::newConnection, &app, [&] {
            auto *socket = model.nextPendingConnection();
            QObject::connect(
                socket, &QTcpSocket::readyRead, socket,
                [socket, &sessions, &queries, &waves, &wav, &prompts, &delayWav, &delayed] {
                    auto data = socket->peek(256 * 1024);
                    const auto end = data.indexOf("\r\n\r\n");
                    if (end < 0)
                        return;
                    for (const auto &line : data.first(end).split('\n'))
                        if (line.toLower().startsWith("content-length:") &&
                            data.size() < end + 4 + line.sliced(15).trimmed().toInt())
                            return;
                    socket->readAll();
                    if (data.startsWith("POST /audio_query") || data.startsWith("POST /synthesis"))
                    {
                        QByteArray result;
                        if (data.startsWith("POST /audio_query"))
                        {
                            ++queries;
                            result =
                                R"({"speedScale":1,"prePhonemeLength":0,"accent_phrases":[{"moras":[{"text":"ア","vowel":"a","vowel_length":1}]}]})";
                        }
                        else
                        {
                            ++waves;
                            if (delayWav)
                            {
                                delayed = socket;
                                return;
                            }
                            result = wav;
                        }
                        socket->write("HTTP/1.1 200 OK\r\nContent-Length: " +
                                      QByteArray::number(result.size()) + "\r\n\r\n" + result);
                        socket->disconnectFromHost();
                        return;
                    }
                    ++sessions;
                    prompts.append(data.mid(end + 4));
                    const auto result = QByteArray(
                        "data: "
                        "{\"choices\":[{\"delta\":{\"content\":\"<think>hidden</think>Hi\"}}]}\n\n"
                        "data: {\"choices\":[{\"delta\":{\"content\":\" there\"}}]}\n\ndata: "
                        "[DONE]\n\n");
                    socket->write(
                        "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nContent-Length: " +
                        QByteArray::number(result.size()) + "\r\n\r\n" + result);
                    socket->disconnectFromHost();
                });
        });
        QSettings prefs(QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
                            .filePath("desktop.ini"),
                        QSettings::IniFormat);
        prefs.setValue("talk/endpoint",
                       "http://127.0.0.1:" + QString::number(model.serverPort()) + "/v1");
        prefs.setValue("talk/model", "test");
        prefs.setValue("talk/initiative", false);
        prefs.setValue("talk/voiceFolder", "PRIVATE_SETTINGS_CANARY");
        prefs.sync();
        Conversation service(
            widget, character, motion, [] { return PetActivity::Idle; },
            [&](int d) { distance = d; }, [] {});
        QMenu menu;
        service.populateMenu(menu);
        service.openTalk();
        auto *input = widget.findChild<QLineEdit *>("petTalkInput");
        need(input, "talk dialog failed to open");
        input->setText("PRIVATE_CHAT_CANARY");
        QMetaObject::invokeMethod(input, "returnPressed");
        QLabel *bubble = nullptr;
        for (auto *w : QApplication::topLevelWidgets())
            if (w->objectName() == "petSpeechBubble")
                bubble = qobject_cast<QLabel *>(w);
        need(bubble, "missing bubble");
        wait(
            [&] {
                service.tick(.08);
                return bubble->property("speechText").toString() == "Hi there";
            },
            "streamed local model reply did not reach bubble");
        need(sessions == 1, "local request number incorrect");
        service.clicked(true);
        Bond persisted;
        std::wstring issue;
        auto modelPath =
            QString::fromStdU16String(character->IdentityPath().u16string()).toStdWString();
        persisted.Load(modelPath, issue);
        need(issue.empty() && persisted.Points() == 3,
             "original signed bond file did not round-trip");
        CharacterMemory memory;
        memory.Load(modelPath);
        memory.Add(L"likes green tea", TodayDate());
        need(memory.Save(), "memory save failed");
        CharacterMemory restored;
        restored.Load(modelPath);
        need(restored.Recall(L"tea", 300).find(L"green tea") != std::wstring::npos,
             "memory recall did not round-trip");
        CharacterPersona profile(modelPath);
        need(profile.save(QStringLiteral("小雪"), QStringLiteral("喜欢茶\n用自然的语气。")),
             "character persona write failed");
        const CharacterPersona reloaded(modelPath);
        need(reloaded.read("Name") == QStringLiteral("小雪") &&
                 reloaded.read("Persona").contains('\n'),
             "original UTF-16 persona format failed");
        auto sjis = dir.filePath("notes.sjis.txt");
        QFile textFile(sjis);
        need(textFile.open(QIODevice::WriteOnly), "cannot write text fixture");
        textFile.write(QByteArray::fromHex("82b182f182c982bf82cd"));
        textFile.close();
        QString imported;
        need(readConversationText(sjis, imported) && imported == QStringLiteral("こんにちは"),
             "Shift-JIS import failed");
        spoken::SilentMouth silent;
        silent.set(QStringLiteral("あいうえおん"));
        std::array<float, 6> peaks{};
        for (double t = 0; t <= silent.duration; t += .01)
        {
            auto m = silent.sample(t);
            for (size_t i = 0; i < 6; ++i)
                peaks[i] = std::max(peaks[i], m[i]);
        }
        need(std::all_of(peaks.begin(), peaks.end(), [](float p) { return p > .01f; }),
             "silent morae did not animate all six original mouth shapes");
        ConversationNetwork local;
        ConversationVoice synth(local);
        synth.synthesize("http://127.0.0.1:" + QString::number(model.serverPort()), 3, 1,
                         QStringLiteral("あ"));
        try
        {
            wait(
                [&] {
                    return queries == 1 && waves == 1 &&
                           (synth.fraction() > 0 || !synth.error.isEmpty());
                },
                "VOICEVOX-compatible synthesis did not play the WAV");
        }
        catch (const std::exception &)
        {
            std::fprintf(stderr,
                         "audio query requests=%d, synthesis responses=%d, active=%d, progress=%f, "
                         "error=%s\n",
                         queries, waves, int(synth.active()), synth.fraction(),
                         qPrintable(synth.error));
            throw;
        }
        need(synth.error.isEmpty(), qPrintable(synth.error));
        need(synth.mouth()[0] > .1f, "synthesized vowel did not reach lip sync");
        wait([&] { return !synth.active(); }, "WAV playback did not finish");
        delayWav = true;
        synth.synthesize("http://127.0.0.1:" + QString::number(model.serverPort()), 3, 1,
                         QStringLiteral("あ"));
        wait([&] { return bool(delayed); }, "second voice request did not reach synthesis");
        synth.stop();
        delayed->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(wav.size()) +
                       "\r\n\r\n" + wav);
        delayed->disconnectFromHost();
        QElapsedTimer settling;
        settling.start();
        wait([&] { return settling.elapsed() > 120; }, "late response event loop stalled");
        need(!synth.active() && synth.fraction() == 0, "late synthesis restarted cancelled speech");
        QString error;
        auto &api = ConversationApi::instance();
        need(!api.enabled() && api.listen(0, error), "loopback API should be off until enabled");
        QNetworkAccessManager client;
        client.setProxy(QNetworkProxy::NoProxy);
        auto call = [&](const QByteArray &method, QString path, QByteArray body = {},
                        bool browser = false, bool binary = false) {
            QNetworkRequest request(QUrl("http://127.0.0.1:" + QString::number(api.port()) + path));
            request.setHeader(QNetworkRequest::ContentTypeHeader,
                              binary ? "application/octet-stream" : "application/json");
            if (browser)
                request.setRawHeader("Origin", "https://example.invalid");
            auto *reply = client.sendCustomRequest(request, method, body);
            wait([reply] { return reply->isFinished(); }, "API timed out");
            auto result =
                std::pair{reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(),
                          QJsonDocument::fromJson(reply->readAll()).object()};
            reply->deleteLater();
            return result;
        };
        need(call("GET", "/state").second["characters"].toArray().size() == 1,
             "API character registry missing");
        need(call("GET", "/gestures").second["gestures"].toArray().size() == 37,
             "API gesture names missing");
        need(call("POST", "/gesture", R"({"name":"wave"})").first == 200, "API gesture failed");
        need(call("POST", "/walk", R"({"dx":-75})").first == 200 && distance == -75,
             "API relative walk failed");
        need(call("POST", "/walk?dx=21").first == 200 && distance == 21,
             "API queried distance failed");
        need(call("GET", "/state", {}, true).first == 403, "API accepted browser origin");
        need(call("POST", "/talk?character=9", R"({"text":"x"})").first == 404,
             "invalid character accepted");
        need(call("POST", "/say", R"({"text":"voice test","feeling":"smile"})").first == 200,
             "API speech failed");
        for (int i = 0; i < 90; ++i)
            service.tick(.03);
        QJsonObject corrupt{
            {"text", "invalid sound"},
            {"audio", QString::fromLatin1(QByteArray("RIFF0123WAVEgarbage").toBase64())}};
        need(call("POST", "/say", QJsonDocument(corrupt).toJson()).first == 400,
             "invalid WAV contents accepted");
        QJsonObject valid{{"text", "valid sound"}, {"audio", QString::fromLatin1(wav.toBase64())}};
        need(call("POST", "/say", QJsonDocument(valid).toJson()).first == 200,
             "valid WAV contents rejected");
        auto *events = client.get(QNetworkRequest(
            QUrl("http://127.0.0.1:" + QString::number(api.port()) + "/events?chat=external")));
        wait([&] { return events->bytesAvailable() > 0; }, "SSE hello missing");
        need(events->readAll().contains("external"), "external takeover missing");
        service.talk("An external chat");
        wait([&] { return events->bytesAvailable() > 0; }, "SSE chat was not forwarded");
        need(events->readAll().contains("answeredBy\":\"external") && sessions == 1,
             "external chat also called the model");
        QFile vmd(QDir(QString::fromLocal8Bit(argv[2])).filePath("kneebend.vmd"));
        need(vmd.open(QIODevice::ReadOnly), "missing packaged VMD");
        auto payload = vmd.readAll();
        need(call("POST", "/motion?character=1", payload, false, true).first == 200,
             "raw API VMD failed");
        need(call("POST", "/motion", payload, false, true).first == 409,
             "second raw API VMD replaced active motion");
        auto stepped = [&] {
            character->Update(.03,
                              [&](RigBridge &r, RigPose &p, double dt) { motion.apply(r, p, dt); });
            service.tick(.03);
        };
        for (int i = 0; i < 20; ++i)
            stepped();
        need(call("GET", "/state")
                 .second["characters"]
                 .toArray()[0]
                 .toObject()["motionPlaying"]
                 .toBool(),
             "opened VMD absent from API state");
        need(call("POST", "/motion/stop").first == 200, "API VMD stop failed");
        for (int i = 0; i < 30; ++i)
            stepped();
        wait([&] { return events->bytesAvailable() > 0; }, "motion-end event missing");
        need(events->readAll().contains("motionEnd"), "motion-end event mismatch");
        service.clicked(false);
        wait([&] { return events->bytesAvailable() > 0; }, "SSE click missing");
        need(events->readAll().contains("body"), "SSE clicked part missing");
        events->abort();
        api.close();
        need(!ConversationNetwork::allowed(QUrl("file:///tmp/file")),
             "non-HTTP LLM address accepted");
        need(!ConversationNetwork::allowed(QUrl("http://user:pass@example.invalid")),
             "credentialed LLM address accepted");
        need(ConversationNetwork::allowed(QUrl("https://example.invalid/v1")),
             "remote HTTPS LLM address rejected");
        std::puts("streamed chat, signed bond, memory recall, speech, API commands, local origin "
                  "rules and external-chat events passed");
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
        .removeRecursively();
    QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)).removeRecursively();
}
