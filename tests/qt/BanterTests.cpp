// SPDX-License-Identifier: MIT
#include "DesktopPet.hpp"
#include "pmx/OriginalModel.hpp"
#include "services/Conversation.hpp"
#include "services/CharacterPersona.hpp"
#include "services/ConversationMouth.hpp"
#include <QAction>
#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QScreen>
#include <QSettings>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <cstdio>
using namespace mmp;
using namespace mmp::qtapp;
namespace
{
void check(bool pass, const char *why)
{
    if (!pass)
        throw std::runtime_error(why);
}
void wait(const std::function<bool()> &condition, int ms, const char *why,
          const std::function<void()> &failureDetails = {})
{
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms && !condition())
    {
        QApplication::processEvents(QEventLoop::AllEvents, 15);
        QThread::msleep(3);
    }
    const bool passed = condition();
    if (!passed && failureDetails)
        failureDetails();
    check(passed, why);
}
struct Actor
{
    std::shared_ptr<Character> character;
    DesktopPet pet;
    Conversation chat;
    int ticks = 0;
    qint64 longestConversationCallMs = 0;
    double conversationSeconds = 0, longestTick = 0;
    Actor(const std::filesystem::path &path, const std::filesystem::path &shaders)
        : character(openOriginalModel(path)), pet(character, shaders, [] {}),
          chat(
              pet, character, pet.motionController(), [this] { return pet.activity(); },
              [this](int dx) { pet.startWalk(dx); }, [this] { pet.stand(); })
    {
        pet.findChild<QAction *>("petAutoWalk")->setChecked(false);
        pet.findChild<QAction *>("petAutoPerch")->setChecked(false);
        pet.motionController().setAutomatic(false);
        // This test requires visible actors; an unrelated fullscreen CI desktop must not
        // pause their conversation clocks. Fullscreen suppression has its own surface test.
        pet.setStayInFullScreen(true);
        pet.setConversationHandlers([this] { chat.openTalk(); },
                                    [this](bool head) { chat.clicked(head); },
                                    [this](double dt) {
                                        ++ticks;
                                        conversationSeconds += dt;
                                        longestTick = std::max(longestTick, dt);
                                        QElapsedTimer call;
                                        call.start();
                                        chat.tick(dt);
                                        const auto milliseconds = call.elapsed();
                                        longestConversationCallMs = std::max(longestConversationCallMs, milliseconds);
                                        if (milliseconds >= 1000)
                                        {
                                            const auto *bubble = pet.findChild<QWidget *>("petSpeechBubble");
                                            const auto details = QJsonDocument(QJsonObject{
                                                {"milliseconds", double(milliseconds)},
                                                {"speech", bubble ? bubble->property("speechText").toString() : QString{}}})
                                                                     .toJson(QJsonDocument::Compact);
                                            std::fprintf(stderr, "slow conversation tick %s\n", details.constData());
                                            std::fflush(stderr);
                                        }
                                    });
        pet.show();
    }
    Vec3 hipDirection() const
    {
        auto state = character->CurrentState();
        return TransformVector(state->scene.WorldMatrices().at(size_t(state->rig.Bone("hip"))),
                               {0, 0, 1});
    }
    void diagnose(const char *name) const
    {
        const auto *bubble = pet.findChild<QWidget *>("petSpeechBubble");
        const auto frame = pet.confirmedGeometry(), screen = pet.screen()->availableGeometry();
        const QJsonObject fields{
            {"visible", pet.isVisible()}, {"desktopVisible", pet.visibleOnDesktop()},
            {"activity", int(pet.activity())}, {"banter", pet.property("banterActive").toBool()},
            {"dozing", character->Dozing()},
            {"geometry", QJsonArray{frame.x(), frame.y(), frame.width(), frame.height()}},
            {"screen", QJsonArray{screen.x(), screen.y(), screen.width(), screen.height()}},
            {"dpr", pet.devicePixelRatioF()}, {"conversationTicks", ticks},
            {"conversationSeconds", conversationSeconds}, {"longestTick", longestTick},
            {"longestConversationCallMs", double(longestConversationCallMs)},
            {"bubbleVisible", bubble && bubble->isVisible()},
            {"speech", bubble ? bubble->property("speechText").toString() : QString{}}};
        const auto bytes = QJsonDocument(fields).toJson(QJsonDocument::Compact);
        std::fprintf(stderr, "%s %s\n", name, bytes.constData());
    }
};
} // namespace
int main(int argc, char **argv)
{
    QTemporaryDir dir;
    qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
    qputenv("XDG_DATA_HOME", dir.path().toUtf8());
    QApplication app(argc, argv);
    app.setApplicationName("PetBanterTest-" + QFileInfo(dir.path()).fileName());
    QStandardPaths::setTestModeEnabled(true);
    try
    {
        check(argc >= 3, "pass a PMX and shader directory");
        // Silent speech must derive mouth shapes without blocking the UI thread.
        spoken::SilentMouth reading;
        for (const auto &text : {QStringLiteral("A."), QStringLiteral("Turn 1."), QStringLiteral("Turn 6.")})
        {
            std::fprintf(stderr, "begin silent reading %s\n", text.toUtf8().constData());
            std::fflush(stderr);
            QElapsedTimer conversion;
            conversion.start();
            reading.set(text);
            const auto milliseconds = conversion.elapsed();
            const auto details = QJsonDocument(QJsonObject{
                {"text", text}, {"milliseconds", double(milliseconds)},
                {"duration", reading.duration}}).toJson(QJsonDocument::Compact);
            std::fprintf(stderr, "silent reading %s\n", details.constData());
            std::fflush(stderr);
            check(milliseconds < 1000, "silent speech reading blocked the UI thread");
        }
        QTcpServer llm;
        check(llm.listen(QHostAddress::LocalHost), "could not listen for local chat");
        QStringList prompts, turnNames;
        QList<int> requestTimes;
        QList<QPointer<QTcpSocket>> sockets;
        QElapsedTimer life;
        life.start();
        QObject::connect(&llm, &QTcpServer::newConnection, &app, [&] {
            auto *socket = llm.nextPendingConnection();
            sockets.append(socket);
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                auto bytes = socket->peek(65536);
                auto end = bytes.indexOf("\r\n\r\n");
                if (end < 0)
                    return;
                qsizetype length = 0;
                for (auto line : bytes.first(end).split('\n'))
                    if (line.toLower().startsWith("content-length:"))
                        length = line.mid(15).trimmed().toInt();
                if (bytes.size() < end + 4 + length)
                    return;
                socket->readAll();
                auto messages = QJsonDocument::fromJson(bytes.mid(end + 4, length))
                                    .object()["messages"]
                                    .toArray();
                prompts << messages.last().toObject()["content"].toString();
                turnNames << messages.first()
                                 .toObject()["content"]
                                 .toString()
                                 .section(QStringLiteral("「"), 1, 1)
                                 .section(QStringLiteral("」"), 0, 0);
                requestTimes << int(life.elapsed());
                QJsonArray choices{QJsonObject{
                    {"message",
                     QJsonObject{{"content", QString("Turn %1.").arg(prompts.size())}}}}};
                auto data =
                    QJsonDocument(QJsonObject{{"choices", choices}}).toJson(QJsonDocument::Compact);
                const auto response =
                    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                    QByteArray::number(data.size()) + "\r\n\r\n" + data;
                socket->setProperty("requestBodyBytes", length);
                socket->setProperty("responseBytes", response.size());
                socket->setProperty("acceptedResponseBytes", socket->write(response));
                socket->disconnectFromHost();
            });
        });
        QSettings prefs(QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
                            .filePath("desktop.ini"),
                        QSettings::IniFormat);
        prefs.setValue("talk/model", "test");
        prefs.setValue("talk/endpoint",
                       "http://127.0.0.1:" + QString::number(llm.serverPort()) + "/v1");
        prefs.setValue("talk/initiative", false);
        prefs.setValue("talk/memory", false);
        prefs.sync();
        const QString fixture = QString::fromLocal8Bit(argv[1]);
        QString p1 = dir.filePath("Kohane.pmx"), p2 = dir.filePath("An.pmx");
        if (argc > 4)
        {
            p1 = fixture;
            p2 = QString::fromLocal8Bit(argv[4]);
        }
        else
            check(QFile::copy(fixture, p1) && QFile::copy(fixture, p2), "failed to copy PMX pair");
        check(CharacterPersona(p1.toStdWString()).save("Kohane", "A friendly test mascot.") && CharacterPersona(p2.toStdWString()).save("An", "A friendly test mascot."), "cannot name the synthetic pair");
        Actor first(std::filesystem::path(p1.toStdU16String()), argv[2]),
            second(std::filesystem::path(p2.toStdU16String()), argv[2]);
        const auto screen = first.pet.screen()->availableGeometry();
        auto floor = screen.bottom() + 1 - first.pet.height();
        first.pet.move(screen.left() + 30, floor);
        second.pet.move(screen.left() + std::min(650, screen.width() / 2), floor);
        QApplication::processEvents();
        // Drawing less often must not slow the lifetime of a spoken line.
        first.pet.setPetOptions(first.pet.height(), 5, true, true, true, true, true);
        first.chat.say("A.");
        auto *timedBubble = first.pet.findChild<QWidget *>("petSpeechBubble");
        check(timedBubble && timedBubble->isVisible(), "timed speech did not appear");
        wait([&] { return !timedBubble->isVisible(); }, 6500,
             "low frame rate stretched speech lifetime");
        first.pet.setPetOptions(first.pet.height(), 60, true, true, true, true, true);
        const int startX = second.pet.confirmedGeometry().center().x();
        const auto a0 = first.hipDirection(), b0 = second.hipDirection();
        // Explicitly requesting a conversation also works after prolonged OS idle.
        first.pet.setProperty("desktopInputIdleSeconds", 900);
        second.pet.setProperty("desktopInputIdleSeconds", 900);
        check(first.chat.startBanter(), "pair declined banter");
        bool approached = false, opposite = false, visible = false, captured = false;
        wait(
            [&] {
                approached |= std::abs(second.pet.confirmedGeometry().center().x() - startX) > 12;
                const auto a = first.hipDirection(), b = second.hipDirection();
                opposite |= (a.x - a0.x) * (b.x - b0.x) < -.015f;
                for (auto *w : QApplication::topLevelWidgets())
                    if (w->objectName() == "petSpeechBubble" && w->isVisible() &&
                        !w->property("speechText").toString().isEmpty())
                    {
                        visible = true;
                        check(screen.contains(w->geometry()),
                              "speech bubble left the available screen");
                        if (argc > 3 && !captured &&
                            w->property("speechText").toString().endsWith("2."))
                        {
                            captured = first.pet.screen()->grabWindow(0).save(
                                QString::fromLocal8Bit(argv[3]));
                        }
                    }
                return !first.pet.property("banterActive").toBool();
            },
            argc > 4 ? 180000 : 55000, "banter did not finish", [&] {
                first.diagnose("first actor");
                second.diagnose("second actor");
                QJsonArray times;
                for (const int time : requestTimes) times.append(time);
                const auto timeline = QJsonDocument(QJsonObject{
                    {"turnNames", QJsonArray::fromStringList(turnNames)}, {"requestTimesMs", times},
                    {"lastPrompt", prompts.isEmpty() ? QString{} : prompts.last()}})
                                          .toJson(QJsonDocument::Compact);
                std::fprintf(stderr, "model timeline %s\n", timeline.constData());
                for (const auto socket : sockets)
                    if (socket)
                    {
                        const auto bytes = socket->peek(65536);
                        const auto details = QJsonDocument(QJsonObject{
                            {"state", int(socket->state())},
                            {"bufferedBytes", double(socket->bytesAvailable())},
                            {"queuedResponseBytes", double(socket->bytesToWrite())},
                            {"requestBodyBytes", socket->property("requestBodyBytes").toDouble()},
                            {"responseBytes", socket->property("responseBytes").toDouble()},
                            {"acceptedResponseBytes", socket->property("acceptedResponseBytes").toDouble()},
                            {"hasRequestHeader", bytes.contains("\r\n\r\n")},
                            {"requestPrefix", QString::fromUtf8(bytes.left(1000))},
                            {"error", socket->errorString()}}).toJson(QJsonDocument::Compact);
                        std::fprintf(stderr, "model socket %s\n", details.constData());
                    }
                std::fflush(stderr);
            });
        check(approached, "second PMX never moved toward the first");
        check(opposite, "both PMX hips did not turn toward each other");
        check(visible && prompts.size() >= 4 && prompts.size() <= 6,
              "did not speak 4–6 visible lines");
        for (int i = 1; i < prompts.size(); ++i)
        {
            check(turnNames[i - 1] != turnNames[i], "the same actor spoke twice");
            check(prompts[i].contains(QString("Turn %1.").arg(i)),
                  "previous line missing from the next request");
            check(requestTimes[i] - requestTimes[i - 1] >= 600, "next line cut in too soon");
        }
        check(prompts.last().contains(QStringLiteral("最后一轮")),
              "final line was not prompted to close");
        check(!prefs.value("talk/recentBanter").toList().isEmpty(), "topic and opener not saved");
        first.chat.openTalk();
        auto *input = first.pet.findChild<QWidget *>("petTalk");
        check(input && input->isVisible(), "talk input did not open");
        if (!screen.contains(input->geometry()) || input->height() > 40)
            qWarning() << "input" << input->geometry() << "desktop" << screen << "pet"
                       << first.pet.confirmedGeometry();
        check(screen.contains(input->geometry()) && input->height() <= 40,
              "input not compact or on screen");
        check(std::abs(input->geometry().bottom() - first.pet.confirmedGeometry().bottom()) < 8,
              "input not at the speaker's feet");
        QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(input, &esc);
        check(!input->isVisible(), "Escape did not close chat");
        std::printf("two PMX actors approached and turned, took %lld alternating model-backed "
                    "turns, displayed speech and foot-anchored input\n",
                    static_cast<long long>(prompts.size()));
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)).removeRecursively();
    QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
        .removeRecursively();
}
