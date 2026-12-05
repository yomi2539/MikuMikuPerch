// SPDX-License-Identifier: MIT
#include "Conversation.hpp"
#include "../../Bond.hpp"
#include "../../Memory.hpp"
#include "../../VoicevoxCore.hpp"
#include <mmp/sdk/Avatar.hpp>
#include "../DesktopPet.hpp"
#include "CharacterData.hpp"
#include "CharacterPersona.hpp"
#include "OriginalSettings.hpp"
#include "ConversationApi.hpp"
#include "ConversationBubble.hpp"
#include "ConversationMouth.hpp"
#include "ConversationNetwork.hpp"
#include "ConversationTextFiles.hpp"
#include "ConversationVoice.hpp"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRandomGenerator>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QSpinBox>
#include <QTemporaryFile>
#include <QUrlQuery>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <cmath>

namespace mmp::qtapp
{
using namespace MikuMikuPerch;
namespace
{
QSettings settings()
{
    return QSettings(QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
                         .filePath("desktop.ini"),
                     QSettings::IniFormat);
}
QString textSetting(QString key, QString fallback = {})
{
    return settings().value("talk/" + key, fallback).toString();
}
bool flag(QString key, bool fallback)
{
    return settings().value("talk/" + key, fallback).toBool();
}
QString from(const std::wstring &s)
{
    return QString::fromStdWString(s);
}
const QStringList stages = {QStringLiteral("初次见面"), QStringLiteral("熟人"),
                            QStringLiteral("朋友"), QStringLiteral("亲密朋友"),
                            QStringLiteral("知己")};
const QStringList emotions = {"neutral", "smile", "surprise", "troubled", "angry", "sad", "shy"};
QString activityName(PetActivity a)
{
    switch (a)
    {
    case PetActivity::Idle:
        return "idle";
    case PetActivity::Walk:
        return "walk";
    case PetActivity::Run:
        return "run";
    case PetActivity::Jump:
        return "jump";
    case PetActivity::Sit:
        return "sit";
    case PetActivity::Hang:
        return "hang";
    case PetActivity::Lie:
        return "lie";
    case PetActivity::Fall:
        return "fall";
    case PetActivity::Held:
        return "grabbed";
    }
    return "idle";
}
QJsonObject message(QString who, QString text)
{
    return {{"role", who}, {"content", text}};
}
QString filePath(const std::filesystem::path &path)
{
    return QString::fromStdU16String(path.u16string());
}
} // namespace

namespace
{
const QStringList topics = {"the season and the weather",
                            "favorite foods and snacks",
                            "something on your mind lately",
                            "what you would like to do on a day off",
                            "life on the desktop",
                            "the owner of this computer (who always talks to you)",
                            "something you have long wanted to ask the other",
                            "something about this time of day",
                            "favorite music and songs",
                            "a little memory",
                            "a view you would like to see",
                            "something you are not good with",
                            "if you could go out into the human world for a day",
                            "a word you learned recently",
                            "something you like about the other",
                            "your ideal way to take a break",
                            "what you can see from inside the screen (icons, windows)",
                            "a childhood dream",
                            "a small blunder",
                            "a favorite phrase or saying",
                            "a place you would like to go",
                            "which animal you would each be",
                            "something you did your best at today",
                            "something you are good at",
                            "a little secret (as much as you can tell)",
                            "favorite colors and clothes",
                            "if you could use one spell",
                            "morning person or night owl",
                            "something that made you laugh lately",
                            "something to try together",
                            "a seasonal event you like",
                            "what you do on a sleepless night",
                            "a small happiness",
                            "games and play",
                            "books and stories",
                            "how to spend a rainy day",
                            "favorite drinks",
                            "something to say behind the owner's back (kindly)",
                            "space and stars",
                            "a favorite spot on the desktop",
                            "a dream for the future",
                            "something about today's date (a day of note or a seasonal event)",
                            "a bit of trivia",
                            "idle chit-chat about nothing in particular",
                            "imitating each other"};
const QStringList openers = {"by asking a question",
                             "with a small boast",
                             "by teasing them a little",
                             "with a quiz",
                             "by confiding a small worry",
                             "with something you noticed lately",
                             "by complimenting them",
                             "with a \"what if\"",
                             "by asking something you two may disagree on",
                             "with something that just came to mind",
                             "with a suggestion or an invitation",
                             "by musing aloud"};
} // namespace
struct Conversation::Impl final : QObject
{
    QPointer<QWidget> pet;
    mmp::sdk::AvatarRef character;
    PetMotion &motion;
    std::function<PetActivity()> activity;
    std::function<void(int)> walk, run;
    std::function<bool()> onWindow, focusing;
    std::function<void()> stand;
    std::function<bool(const QString &)> planner;
    std::wstring path;
    QString characterName, speakingStyle;
    QString speakerSetting() const
    {
        return modelVoiceSpeakerKey(NativePath(path));
    }
    int speakerId() const
    {
        return settings().value(speakerSetting(), 3).toInt();
    }
    Bond bond;
    CharacterMemory memory;
    std::vector<std::pair<bool, std::wstring>> exchanges;
    ConversationNetwork net;
    ConversationVoice voice{net};
    ConversationApi::CharacterEndpoint endpoint;
    static quint64 nextBubbleOrder()
    {
        static quint64 order = 0;
        return ++order;
    }
    quint64 bubbleOrder = 0;
    QPointer<QDialog> input;
    QPointer<QLineEdit> edit;
    std::unique_ptr<ConversationBubble> bubble;
    QPointer<QNetworkReply> request;
    QString line;
    qsizetype spokenChars = 0, phraseEnd = 0;
    double revealed = 0;
    spoken::SilentMouth silent;
    QString photoAfterLine;
    std::function<void(const QString &)> milestonePhoto;
    bool streaming = false, synthLine = false, externalSound = false;
    QJsonArray history;
    quint64 generation = 0;
    double elapsed = 0, hold = 0, awaiting = 0, presence = 0;
    bool audioStarted = false, fromApi = false, hadMotion = false, held = false, dozing = false,
         extracting = false;
    QTimer memoryTimer;
    static QList<Impl *> &companions()
    {
        static QList<Impl *> all;
        return all;
    }
    double life = 0, nextInitiative = 15, nextChatter = 0, nextBanter = 0;
    bool welcomeBack = false;
    static double interval(int minutes)
    {
        return minutes > 0 ? minutes * 60. *
                                 (2. / 3. + QRandomGenerator::global()->generateDouble() * 2. / 3.)
                           : 1e30;
    }
    bool freeToSpeak(bool explicitlyRequested = false) const
    {
        return pet && pet->isVisible() &&
               (explicitlyRequested || pet->property("desktopInputIdleSeconds").toInt() < 90) &&
               !request && line.isEmpty() && awaiting <= 0 && (explicitlyRequested || !dozing) &&
               !(input && input->isVisible()) && (!focusing || !focusing()) &&
               activity() != PetActivity::Held && activity() != PetActivity::Fall;
    }
    void volunteer(QString situation, std::function<void(QString)> after = {})
    {
        if (ConversationApi::instance().externalChat())
        {
            event("speakFirst", {{"situation", situation}});
            return;
        }
        if (model().isEmpty())
            return;
        const auto runTag = generation;
        request = net.chat(
            llm(), model(),
            QJsonArray{
                message("system", speakingStyle),
                message("user",
                        situation + QStringLiteral(" 用角色的语气说一两句自然的话。只返回台词。"))},
            {}, [this, after, runTag](QString result, QString error) {
                if (generation != runTag)
                    return;
                request = nullptr;
                if (!error.isEmpty() || result.isEmpty())
                    return;
                speak(result);
                if (after)
                    after(result);
            },
            apiKey());
    }
    struct Meeting
    {
        QPointer<Impl> first, second, speaker;
        QStringList lines;
        int topic = 0, opener = 0, remaining = 0;
        double since = 0, next = 0;
        bool gathered = false, pending = false;
    };
    static Meeting &meeting()
    {
        static Meeting value;
        return value;
    }
    bool meetingMember() const
    {
        return meeting().first == this || meeting().second == this;
    }
    static int chooseTopic(int count, const QString &field, int recent)
    {
        const auto records = settings().value("talk/recentBanter").toList();
        QList<int> choices;
        for (int i = 0; i < count; ++i)
            choices << i;
        for (auto i = std::max(qsizetype(0), records.size() - recent); i < records.size(); ++i)
            choices.removeAll(records[i].toMap().value(field).toInt());
        if (choices.empty())
            return QRandomGenerator::global()->bounded(count);
        return choices.at(QRandomGenerator::global()->bounded(int(choices.size())));
    }
    void endMeeting(bool finished = false)
    {
        if (!meetingMember())
            return;
        const auto previous = std::exchange(meeting(), Meeting{});
        if (previous.first && previous.second && !previous.lines.empty())
        {
            auto records = settings().value("talk/recentBanter").toList();
            records.append(QVariantMap{{"a", from(previous.first->path)},
                                       {"b", from(previous.second->path)},
                                       {"topic", previous.topic},
                                       {"opener", previous.opener},
                                       {"lines", previous.lines.mid(0, 2).join(" / ").left(180)}});
            while (records.size() > 12)
                records.removeFirst();
            settings().setValue("talk/recentBanter", records);
        }
        for (auto actor : {previous.first, previous.second})
            if (actor)
            {
                actor->motion.setConversationPose(false, 0, 0);
                if (!finished && actor == previous.speaker)
                {
                    const auto shown = actor->bubble->property("speechText").toString();
                    actor->cancelTalk();
                    if (shown.isEmpty())
                        actor->bubble->hide();
                    else
                    {
                        actor->line = shown;
                        actor->display(shown);
                        actor->hold = std::clamp(3. + .09 * shown.size(), 3., 15.) + .25;
                    }
                }
                if (actor->pet)
                    actor->pet->setProperty("banterActive", false);
            }
    }
    bool beginMeeting(Impl *other, bool explicitlyRequested = false)
    {
        if (!other || other == this || meeting().first ||
            ConversationApi::instance().externalChat() || model().isEmpty() ||
            other->model().isEmpty() || !freeToSpeak(explicitlyRequested) || !other->freeToSpeak(explicitlyRequested) || !pet ||
            !other->pet)
            return false;
        const QRect r = geometry(), s = other->geometry(),
                    area = pet->screen()->availableGeometry();
        auto width = [](const QWidget &widget) {
            const auto *desktop = dynamic_cast<const DesktopPet *>(&widget);
            const int masked = (desktop ? desktop->inputRegion() : widget.mask()).boundingRect().width();
            return masked > 8 ? masked : widget.width();
        };
        const int gap = std::max(36, qRound((width(*pet) + width(*other->pet)) * .4));
        int sign = s.center().x() < r.center().x() ? -1 : 1;
        int destination = r.center().x() + sign * gap;
        if (destination < area.left() + s.width() / 2 || destination > area.right() - s.width() / 2)
            destination = r.center().x() - sign * gap;
        destination =
            std::clamp(destination, area.left() + s.width() / 2,
                       std::max(area.left() + s.width() / 2, area.right() - s.width() / 2));
        auto &m = meeting();
        m.first = this;
        m.second = other;
        m.speaker = this;
        m.since = life;
        m.remaining = QRandomGenerator::global()->bounded(4, 7);
        m.topic = chooseTopic(topics.size(), "topic", 8);
        m.opener = chooseTopic(openers.size(), "opener", 3);
        for (auto actor : {this, other})
        {
            if (explicitlyRequested) {
                actor->character->SetDozing(false);
                actor->dozing = false;
            }
            actor->motion.setConversationPose(true, 0, 0);
            actor->pet->setProperty("banterActive", true);
        }
        auto *first = dynamic_cast<DesktopPet *>(pet.data()),
             *second = dynamic_cast<DesktopPet *>(other->pet.data());
        if (first && second)
            second->approachForBanter(*first, destination);
        else if (std::abs(destination - s.center().x()) > 8)
            other->walk(destination - s.center().x());
        return true;
    }
    void meetingTick()
    {
        auto &m = meeting();
        if (m.first != this)
            return;
        if (!m.second || !pet)
        {
            endMeeting();
            return;
        }
        auto moving = [](PetActivity a) { return a == PetActivity::Walk || a == PetActivity::Run; };
        for (auto actor : {m.first, m.second})
        {
            const auto a = actor->activity();
            if (a == PetActivity::Held || (m.gathered && (moving(a) || a == PetActivity::Fall)) ||
                (actor->dozing && !actor->pet->property("banterActive").toBool()) || (actor->input && actor->input->isVisible()) ||
                (actor->focusing && actor->focusing()) ||
                ConversationApi::instance().externalChat())
            {
                endMeeting();
                return;
            }
        }
        if (!m.gathered)
        {
            if (life - m.since > 20)
            {
                endMeeting();
                return;
            }
            if (moving(activity()) || moving(m.second->activity()) ||
                m.second->activity() == PetActivity::Fall)
                return;
            m.gathered = true;
            m.next = life + .6;
        }
        auto face = [](Impl *self, Impl *peer) {
            constexpr float deg = 3.14159265f / 180;
            auto d = peer->headAnchor() - self->headAnchor();
            float up = std::clamp(std::atan2(float(-d.y()), float(std::max(1, std::abs(d.x())))),
                                  -30 * deg, 30 * deg);
            self->motion.setConversationPose(true, (d.x() > 0 ? -25.f : 25.f) * deg, up);
        };
        face(m.first, m.second);
        face(m.second, m.first);
        if (m.pending)
        {
            auto *speaker = m.speaker.data();
            if (speaker->request || (!speaker->line.isEmpty() && speaker->hold <= 0))
                return;
            if (!m.remaining)
            {
                endMeeting(true);
                return;
            }
            m.speaker = m.speaker == m.first ? m.second : m.first;
            m.pending = false;
            m.next = life + .7;
        }
        if (life < m.next)
            return;
        auto *speaker = m.speaker.data(),
             *peer = (m.speaker == m.first ? m.second : m.first).data();
        QString system =
            QStringLiteral(
                "你是「%1」。你的角色设定：%2。你正在桌面上同「%3」聊天，对方的设定：%4。主题：%"
                "5。日期与时间：%"
                "6。只写你自己的下一句台词（一到两句话），不要写名字、舞台说明或对方的台词。")
                .arg(speaker->characterName, speaker->speakingStyle, peer->characterName,
                     peer->speakingStyle, topics[m.topic],
                     QDateTime::currentDateTime().toString(Qt::ISODate));
        if (flag("memory", true))
            system += "\n" + from(speaker->memory.Recall(topics[m.topic].toStdWString(), 600));
        auto records = settings().value("talk/recentBanter").toList();
        int examples = 0;
        for (auto i = records.rbegin(); i != records.rend() && examples < 3; ++i)
        {
            auto r = i->toMap();
            if ((r["a"] == from(path) && r["b"] == from(m.second->path)) ||
                (r["b"] == from(path) && r["a"] == from(m.second->path)))
            {
                system += "\n避免重复这次对话：" + r.value("lines").toString();
                ++examples;
            }
        }
        QString prompt = m.lines.empty() ? "Start the conversation " + openers[m.opener]
                                         : m.lines.join("\n") + QStringLiteral("\n回应上一句。");
        if (m.remaining == 1)
            prompt += QStringLiteral("这是最后一轮，请自然地结束对话。");
        m.pending = true;
        auto token = speaker->generation;
        QPointer<Impl> guard = speaker;
        speaker->request = speaker->net.chat(
            speaker->llm(), speaker->model(),
            QJsonArray{message("system", system), message("user", prompt)}, {},
            [guard, token](QString reply, QString error) {
                if (!guard || guard->generation != token || meeting().speaker != guard)
                    return;
                guard->request = nullptr;
                reply = reply.trimmed().section('\n', 0, 0).trimmed();
                for (auto separator : {QStringLiteral(":"), QStringLiteral("：")})
                    if (reply.startsWith(guard->characterName + separator))
                        reply = reply.mid(guard->characterName.size() + 1).trimmed();
                if (reply.isEmpty() || !error.isEmpty())
                {
                    guard->endMeeting();
                    return;
                }
                guard->replyText(reply);
                auto clean = guard->line;
                if (clean.isEmpty())
                {
                    guard->endMeeting();
                    return;
                }
                meeting().lines.append(guard->characterName + QStringLiteral("：") + clean);
                --meeting().remaining;
                guard->speak(clean);
            },
            speaker->apiKey());
    }
    void initiative()
    {
        if (meeting().first || life < nextInitiative || companions().isEmpty() ||
            companions().front() != this)
            return;
        nextInitiative = life + 4.;
        if (!flag("initiative", true) ||
            (model().isEmpty() && !ConversationApi::instance().externalChat()))
            return;
        QList<Impl *> free;
        for (auto *c : companions())
            if (c->freeToSpeak())
                free.append(c);
        if (free.size() != companions().size())
            return;
        auto *speaker = free[QRandomGenerator::global()->bounded(int(free.size()))];
        if (welcomeBack)
        {
            welcomeBack = false;
            speaker->volunteer(QStringLiteral("对方刚刚回到电脑前，欢迎对方回来。"));
            return;
        }
        const int h = QTime::currentTime().hour();
        const QString slot = h >= 5 && h < 10     ? "morning"
                             : h >= 11 && h < 14  ? "noon"
                             : h >= 18 && h < 22  ? "evening"
                             : (h >= 23 || h < 3) ? "late"
                                                  : "";
        if (!slot.isEmpty())
        {
            const auto key = QDate::currentDate().toString(Qt::ISODate) + " " + slot;
            if (textSetting("lastGreeting") != key)
            {
                settings().setValue("talk/lastGreeting", key);
                speaker->volunteer("Offer a short " + slot + " greeting in the user's language.");
                return;
            }
        }
        const int chatter = settings().value("talk/chatterMinutes", 45).toInt(),
                  banter = settings().value("talk/banterMinutes", 30).toInt();
        if (!nextBanter)
            nextBanter = life + interval(banter);
        if (!nextChatter)
            nextChatter = life + interval(chatter);
        if (life >= nextBanter && free.size() > 1 && !ConversationApi::instance().externalChat())
        {
            nextBanter = life + interval(banter);
            free.removeAll(speaker);
            QPointer<Impl> peer = free[QRandomGenerator::global()->bounded(int(free.size()))];
            speaker->beginMeeting(peer);
        }
        else if (life >= nextChatter)
        {
            nextChatter = life + interval(chatter);
            speaker->volunteer(QStringLiteral("你在桌面上陪伴对方。根据现在的时间，聊一件小事。"));
        }
    }

    Impl(QWidget &widget, mmp::sdk::AvatarRef c, PetMotion &m,
         std::function<PetActivity()> a, std::function<void(int)> w, std::function<void()> s, Impl *replacing)
        : pet(&widget), character(std::move(c)), motion(m), activity(std::move(a)),
          walk(std::move(w)), stand(std::move(s))
    {
        const auto model = filePath(character->IdentityPath());
        path = model.toStdWString();
        const CharacterPersona profile(path);
        characterName = profile.read("Name");
        if (characterName.isEmpty())
            characterName = defaultName();
        speakingStyle = profile.read("Persona");
        if (speakingStyle.isEmpty())
            speakingStyle = defaultPersona();
        memory.Load(path);
        std::wstring issue;
        bond.Load(path, issue);
        exchanges = TakePendingExchanges(path);
        if (!exchanges.empty())
            SavePendingExchanges(path, exchanges);
        bubble = std::make_unique<ConversationBubble>(&widget);
        endpoint.state = [this] { return state(); };
        endpoint.gestures = [this] {
            QJsonArray choices;
            for (const auto &name : motion.gestureNames())
                choices.append(QJsonObject{{"name", name}, {"label", name}});
            return QJsonObject{{"ok", true},
                               {"gestures", choices},
                               {"feelings", QJsonArray::fromStringList(emotions)}};
        };
        endpoint.command = [this](QString route, QUrl url, QJsonObject body, QByteArray raw) {
            return command(route, url, body, raw);
        };
        auto &api = ConversationApi::instance();
        api.add(&endpoint, replacing ? &replacing->endpoint : nullptr);
        const auto slot = replacing ? companions().indexOf(replacing) : -1;
        if (slot >= 0) companions()[slot] = this;
        else companions().push_back(this);
        if (!api.enabled() && flag("api", false))
        {
            QString error;
            if (!api.listen(quint16(settings().value("talk/apiPort", 50080).toUInt()), error))
                qWarning("Cannot start desktop API: %s", qPrintable(error));
        }
        memoryTimer.setSingleShot(true);
        connect(&memoryTimer, &QTimer::timeout, this, [this] { extract(); });
        if (!exchanges.empty())
            memoryTimer.start(20000);
    }
    ~Impl() override
    {
        endMeeting();
        companions().removeAll(this);
        ConversationApi::instance().remove(&endpoint);
        SavePendingExchanges(path, exchanges);
        if (input)
            delete input;
        character->SetMouth({}, false);
    }
    void addBond(BondAction action)
    {
        if (flag("bond", true) && bond.Add(action))
            bond.Save();
    }
    void event(QByteArray name, QJsonObject data = {})
    {
        ConversationApi::instance().publish(&endpoint, name, data);
    }
    QString model() const
    {
        return textSetting("model");
    }
    QString defaultName() const
    {
        const auto &config = character->Configuration();
        if (config.contains("name") && !config.value("name").toString().isEmpty())
            return config.value("name").toString();
        return QFileInfo(filePath(character->IdentityPath())).completeBaseName();
    }
    QString defaultPersona() const
    {
        const auto &config = character->Configuration();
        if (config.contains("persona") && !config.value("persona").toString().isEmpty())
            return config.value("persona").toString();
        if (QLocale().language() == QLocale::Japanese)
            return QStringLiteral("デスクトップの上で暮らしている小さなマスコットとして、話しかけてくれた人とおしゃべりします。\n明るく親しみやすい話し言葉で、相手のことを気にかけます。\n一人称は「わたし」。");
        if (QLocale().language() == QLocale::Chinese)
            return QStringLiteral("住在桌面上的小小吉祥物，陪伴和自己说话的人聊天。\n用明朗、亲切的口语关心对方。");
        return QStringLiteral("A little mascot living on the desktop, chatting with whoever talks to her.\nCheerful and friendly, she speaks casually and cares about the other person.");
    }
    QString llm() const
    {
        return textSetting("endpoint", "http://127.0.0.1:11434/v1");
    }
    QString apiKey() const
    {
        return textSetting("apiKey");
    }
    QString voiceUrl() const
    {
        return textSetting("voiceEndpoint", "http://127.0.0.1:50021");
    }
    QJsonObject state() const
    {
        const auto a = activity();
        const QRect frame = geometry();
        return {{"name", characterName},
                {"model", from(path)},
                {"activity", activityName(a)},
                {"onWindow", onWindow ? onWindow()
                                      : a == PetActivity::Sit || a == PetActivity::Hang ||
                                            a == PetActivity::Lie},
                {"held", a == PetActivity::Held},
                {"talking", (!line.isEmpty() && hold <= 0) || request || awaiting > 0},
                {"motionPlaying", motion.playingOpenedMotion()},
                {"dozing", character->Dozing()},
                {"x", frame.center().x()},
                {"feetY", frame.bottom() + 1}};
    }
    QRect geometry() const
    {
        if (auto *desktop = dynamic_cast<DesktopPet *>(pet.data()))
            return desktop->confirmedGeometry();
        return pet ? pet->frameGeometry() : QRect{};
    }
    QPoint headAnchor() const
    {
        if (auto *desktop = dynamic_cast<DesktopPet *>(pet.data()))
            return desktop->speechHead();
        const auto r = geometry();
        return {r.center().x(), r.top() + r.height() / 6};
    }
    void position()
    {
        if (!pet)
            return;
        auto area = pet->screen()->availableGeometry();
        const auto bounds = geometry();
        if (input && input->isVisible())
        {
            const int w = std::min(340, area.width());
            input->setFixedSize(w, 34);
            input->move(std::clamp(bounds.center().x() - w / 2, area.left(), area.right() + 1 - w),
                        std::clamp(bounds.bottom() - 33, area.top(),
                                   std::max(area.top(), area.bottom() - 33)));
        }
        if (!bubble->isVisible())
            return;
        QList<QRect> avoid;
        for (auto *actor : companions())
            if (actor != this)
            {
                if (actor->pet && actor->pet->isVisible())
                    avoid.push_back(actor->geometry());
                if (actor->bubble && actor->bubble->isVisible() && actor->bubbleOrder < bubbleOrder)
                    avoid.push_back(actor->bubble->geometry());
            }
        // The PMX head joint is at the base of the skull. The original comic tail
        // points 13% of the standing height above it, leaving the face visible.
        const auto above = headAnchor() - QPoint(0, qRound(bounds.height() * .13));
        bubble->place(above, area, std::max(12, qRound(bounds.height() * .08)), avoid, life);
    }
    void display(QString text)
    {
        if (!bubble->isVisible())
            bubbleOrder = nextBubbleOrder();
        bubble->setProperty("speaker", characterName);
        bubble->setProperty("speechText", text);
        bubble->setAccessibleName(characterName + " " + text);
        bubble->fade(0);
        bubble->show();
        position();
    }
    void remember(bool user, const QString &said)
    {
        if (!flag("memory", true))
            return;
        exchanges.push_back({user, said.toStdWString()});
        if (exchanges.size() > 48)
            exchanges.erase(exchanges.begin());
        SavePendingExchanges(path, exchanges);
        memoryTimer.start(20000);
    }
    void extract()
    {
        if (extracting || !flag("memory", true) || exchanges.empty() || model().isEmpty())
            return;
        if (request)
        {
            memoryTimer.start(20000);
            return;
        }
        QString dialogue;
        const size_t count = exchanges.size();
        for (const auto &[user, text] : exchanges)
            dialogue += (user ? "User: " : "Character: ") + from(text) + "\n";
        auto instructions =
            QStringLiteral(
                "提取对话中用户明确说出的、值得长期记住的事实（喜好、名字、计划等）。每行一个简短事"
                "实。不要记录角色的话、猜测或普通问候。没有就只输出 NONE。今天是 ") +
            from(TodayDate());
        extracting = true;
        net.chat(llm(), model(),
                 QJsonArray{message("system", instructions), message("user", dialogue)}, {},
                 [this, count](QString notes, QString error) {
                     extracting = false;
                     if (!error.isEmpty())
                         return;
                     for (auto note : notes.split('\n', Qt::SkipEmptyParts))
                     {
                         note = note.trimmed();
                         if (note.startsWith("- ") || note.startsWith("* "))
                             note = note.sliced(2).trimmed();
                         if (note.isEmpty() || note.compare("NONE", Qt::CaseInsensitive) == 0 ||
                             note == QStringLiteral("无") || note == QStringLiteral("なし"))
                             continue;
                         memory.Add(note.toStdWString(), TodayDate());
                     }
                     if (!memory.Save())
                         return;
                     exchanges.erase(exchanges.begin(),
                                     exchanges.begin() + std::min(count, exchanges.size()));
                     SavePendingExchanges(path, exchanges);
                 },
                 apiKey());
    }
    void cancelTalk()
    {
        ++generation;
        if (request)
        {
            auto *old = request.data();
            request = nullptr;
            old->abort();
        }
        awaiting = 0;
        voice.stop();
        line.clear();
        photoAfterLine.clear();
        streaming = synthLine = externalSound = false;
        revealed = 0;
        spokenChars = phraseEnd = 0;
        hold = 0;
        character->SetMouth({}, false);
        character->SetExpression(0);
    }
    void speak(QString text, QByteArray audio = {}, int feeling = 0, bool synth = true)
    {
        cancelTalk();
        line = text.trimmed().left(4000);
        if (line.isEmpty())
            return;
        elapsed = 0;
        audioStarted = false;
        character->SetExpression(feeling);
        externalSound = !audio.isEmpty();
        synthLine = synth && !externalSound && flag("voice", false);
        if (externalSound)
            voice.play(std::move(audio));
        display(line.left(1));
    }
    void replyText(QString text)
    {
        text = text.trimmed();
        // Emotion markers belong to the face, not the bubble or the voice.
        if (text.startsWith('[') || text.startsWith(QChar(0xff3b)))
        {
            auto end = text.indexOf(']');
            if (end < 0)
                end = text.indexOf(QChar(0xff3d));
            if (end < 0 && text.size() < 20 && streaming)
                return;
            if (end > 0 && end < 20)
            {
                const auto tag = text.mid(1, end - 1).toLower();
                static const QStringList ja = {QStringLiteral("普通"), QStringLiteral("笑顔"),
                                               QStringLiteral("驚き"), QStringLiteral("困り"),
                                               QStringLiteral("怒り"), QStringLiteral("悲しみ"),
                                               QStringLiteral("照れ")};
                int feeling = emotions.indexOf(tag);
                if (feeling < 0)
                    feeling = ja.indexOf(tag);
                if (feeling >= 0)
                {
                    character->SetExpression(feeling);
                    text = text.mid(end + 1).trimmed();
                }
            }
        }
        line = text.left(4000);
    }
    void startPhrase()
    {
        if (phraseEnd > spokenChars || spokenChars >= line.size())
            return;
        const QString punctuation = QStringLiteral("。！？!?．.\n");
        qsizetype end = spokenChars;
        while (end < line.size() && end - spokenChars < 140)
        {
            if (punctuation.contains(line[end++]))
                break;
        }
        if (end == line.size() && streaming && end - spokenChars < 140 &&
            !punctuation.contains(line[end - 1]))
            return;
        phraseEnd = end;
        const auto phrase = line.mid(spokenChars, end - spokenChars);
        if (flag("voiceDirect", false))
            voice.synthesizeFiles(textSetting("voiceFolder"), speakerId(), phrase);
        else
            voice.synthesize(voiceUrl(), speakerId(),
                             settings().value("talk/styleStrength", 1.).toDouble(), phrase);
    }
    bool ask(QString said)
    {
        said = said.trimmed().left(1000);
        if (said.isEmpty())
            return false;
        endMeeting();
        cancelTalk();
        addBond(BondAction::Talk);
        auto &api = ConversationApi::instance();
        const bool handled = planner && planner(said);
        event("said", {{"text", said},
                       {"answeredBy", !handled && api.externalChat() ? "external" : "app"}});
        if (handled)
            return true;
        history.append(message("user", said));
        while (history.size() > 12)
            history.removeFirst();
        remember(true, said);
        if (api.externalChat())
        {
            awaiting = 60;
            display({});
            return true;
        }
        const auto who = textSetting("user");
        QString system = QStringLiteral("你是桌宠「") + characterName + QStringLiteral("」。") +
                         speakingStyle +
                         QStringLiteral("\n在桌面气泡里简洁对话。");
        system += QLocale().language() == QLocale::Japanese ? "\nReply in Japanese."
                  : QLocale().language() == QLocale::Chinese ? "\nReply in Simplified Chinese."
                                                          : "\nReply in English.";
        system += QStringLiteral("\n回复开头可放一个表情标签 [smile] [surprise] [troubled] [angry] "
                                 "[sad] [shy] [neutral]。");
        if (who.isEmpty())
            system += QStringLiteral("\n不要根据猜测给用户起名字。");
        if (!who.isEmpty())
            system += QStringLiteral("\n用户的称呼：") + who;
        if (flag("memory", true))
            system += "\n" + from(memory.Recall(said.toStdWString(), 1000));
        if (flag("bond", true))
            system += QStringLiteral("\n你们的关系是") + stages[bond.Stage()];
        QJsonArray messages{message("system", system)};
        for (const auto &entry : history)
            messages.append(entry);
        display({});
        streaming = true;
        synthLine = flag("voice", false);
        elapsed = 0;
        const auto run = generation;
        request = net.chat(
            llm(), model(), messages,
            [this, run](QString part) {
                if (generation == run)
                    replyText(part);
            },
            [this, run](QString reply, QString error) {
                if (generation != run)
                    return;
                request = nullptr;
                if (!error.isEmpty())
                {
                    speak(error, {}, 0, false);
                    return;
                }
                streaming = false;
                replyText(reply);
                if (line.isEmpty())
                {
                    bubble->hide();
                    return;
                }
                history.append(message("assistant", line));
                remember(false, line);
            },
            apiKey());
        return true;
    }
    void update(double dt)
    {
        if (dt < 0)
            return;
        position();
        if (!pet || pet->property("desktopInputIdleSeconds").toInt() < 90)
            presence += dt;
        life += dt;
        if (presence >= 5)
        {
            if (flag("bond", true) && bond.AddPresence(presence))
                bond.Save();
            presence = 0;
        }
        if (life >= 60 && presence == 0 && freeToSpeak() && flag("bond", true))
        {
            const auto due = bond.DueCelebration();
            if (!due.empty())
            {
                const auto key = from(due);
                QString text;
                if (key.startsWith("stage"))
                    text = QStringLiteral("我们已经是%1了！").arg(stages[bond.Stage()]);
                else if (key.startsWith("days"))
                    text = QStringLiteral("我们一起度过了 %1 天，谢谢你一直都在。").arg(key.mid(4));
                else if (key.startsWith("year"))
                    text = QStringLiteral("今天是我们相识 %1 周年的日子。").arg(key.mid(4));
                else if (key.startsWith("points"))
                    text = QStringLiteral("我们的亲密度达到 %1 点了！").arg(key.mid(6));
                if (!text.isEmpty())
                {
                    bond.Told(due);
                    bond.Save();
                    speak(text);
                    photoAfterLine = text;
                }
            }
        }
        const auto active = activity();
        if (held != (active == PetActivity::Held))
        {
            held = !held;
            event("held", {{"held", held}});
        }
        if (dozing != character->Dozing())
        {
            if (dozing)
                welcomeBack = true;
            dozing = !dozing;
            event("doze", {{"dozing", dozing}});
        }
        if (hadMotion && !motion.playingOpenedMotion())
        {
            event("motionEnd", {{"fromApi", fromApi}});
            fromApi = false;
        }
        hadMotion = motion.playingOpenedMotion();
        if (awaiting > 0)
        {
            awaiting -= dt;
            if (awaiting <= 0)
                bubble->hide();
        }
        meetingTick();
        initiative();
        if (line.isEmpty())
            return;
        if (hold > 0)
        {
            hold -= dt;
            if (hold < .25)
                bubble->fade(float(1. - hold / .25));
            if (hold <= 0)
            {
                line.clear();
                bubble->hide();
                character->SetExpression(0);
            }
            return;
        }
        elapsed += dt;
        std::array<float, 6> mouth{};
        if ((synthLine || externalSound) && !voice.error.isEmpty())
        {
            synthLine = externalSound = false;
            audioStarted = false;
        }
        if (synthLine)
        {
            if (phraseEnd > spokenChars && !voice.active())
                spokenChars = phraseEnd;
            startPhrase();
            revealed = std::max(revealed,
                                double(spokenChars) + (phraseEnd - spokenChars) * voice.fraction());
            mouth = voice.mouth();
        }
        else if (externalSound)
        {
            if (voice.active())
            {
                revealed = std::max(revealed, line.size() * voice.fraction());
                audioStarted = true;
                mouth = voice.mouth();
            }
            else if (audioStarted)
                revealed = line.size();
        }
        else
        {
            silent.set(line);
            revealed = std::max(revealed, line.size() * std::min(1., elapsed / silent.duration));
            mouth = silent.sample(elapsed);
        }
        const auto visible =
            line.left(std::clamp(qsizetype(std::ceil(revealed)), qsizetype(1), line.size()));
        if (visible != bubble->property("speechText").toString())
            display(visible);
        character->SetMouth(mouth, true);
        if (!streaming && revealed >= line.size() && !voice.active())
        {
            event("spoke", {{"text", line}});
            if (!photoAfterLine.isEmpty() && milestonePhoto)
                milestonePhoto(std::exchange(photoAfterLine, QString{}));
            hold = std::clamp(3. + .09 * line.size(), 3., 15.) + .25;
            character->SetMouth({}, false);
        }
    }
    ApiResult command(const QString &route, QUrl url, QJsonObject args, const QByteArray &raw)
    {
        const QUrlQuery query(url);
        for (auto key : {"dx", "x"})
            if (!args.contains(key) && query.hasQueryItem(key))
            {
                bool valid = false;
                double value = query.queryItemValue(key).toDouble(&valid);
                if (valid)
                    args[key] = value;
            }
        if (route == "/say" || route == "/talk")
        {
            const QString text = args["text"].toString();
            if (text.trimmed().isEmpty() || text.size() > 1000)
                return apiError(400, "text must contain 1 to 1000 characters");
            if (route == "/talk")
            {
                ask(text);
                return {};
            }
            QByteArray audio;
            if (args.contains("audio"))
            {
                auto decoded = QByteArray::fromBase64Encoding(
                    args["audio"].toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
                if (!decoded || decoded.decoded.isEmpty())
                    return apiError(400, "invalid audio base64");
                audio = std::move(decoded.decoded);
            }
            else if (args.contains("audioFile"))
            {
                QFile file(args["audioFile"].toString());
                if (!file.open(QIODevice::ReadOnly) || file.size() <= 0 ||
                    file.size() > 64 * 1024 * 1024)
                    return apiError(400, "cannot read audioFile");
                audio = file.readAll();
            }
            const auto feeling = std::max(0, int(emotions.indexOf(args["feeling"].toString())));
            if (!audio.isEmpty())
            {
                return {
                    200,
                    {},
                    [self = QPointer<Impl>(this), audio = std::move(audio), text,
                     feeling](ApiResult::Finish finish) mutable {
                        const auto token = self->generation;
                        ConversationVoice::decodeAudio(
                            std::move(audio), qApp,
                            [self, token, text, feeling, finish](QByteArray wav, QString error) {
                                if (!self)
                                {
                                    finish(404, apiError(404, "character no longer exists").json);
                                    return;
                                }
                                if (!error.isEmpty())
                                {
                                    finish(400, apiError(400, error).json);
                                    return;
                                }
                                if (self->generation != token)
                                {
                                    finish(
                                        409,
                                        apiError(409, "another line started during decoding").json);
                                    return;
                                }
                                self->endMeeting();
                                self->speak(text, std::move(wav), feeling);
                                finish(200, {{"ok", true}});
                            });
                    }};
            }
            endMeeting();
            speak(text, {}, feeling);
            return {};
        }
        if (route == "/gesture")
        {
            const auto name = args["name"].toString();
            if (!motion.gestureNames().contains(name))
                return apiError(400, "unknown gesture");
            if (motion.usesCustomIdle() || !motion.preview(name))
                return apiError(409, "character is busy");
            return {};
        }
        if (route == "/motion/stop")
        {
            if (motion.playingOpenedMotion())
                motion.stop();
            return {};
        }
        if (route == "/motion")
        {
            if (motion.playingOpenedMotion() || activity() == PetActivity::Held)
                return apiError(409, "character is busy");
            QTemporaryFile temp;
            QString file = args["path"].toString(), error;
            if (!raw.isEmpty())
            {
                if (!temp.open() || temp.write(raw) != raw.size() || !temp.flush())
                    return apiError(503, "cannot write temporary motion");
                file = temp.fileName();
                temp.close();
            }
            if (file.isEmpty())
                return apiError(400, "missing motion data or path");
            const bool onLedge = onWindow ? onWindow()
                                          : activity() == PetActivity::Sit ||
                                                activity() == PetActivity::Hang ||
                                                activity() == PetActivity::Lie;
            if (!onLedge && activity() != PetActivity::Idle)
            {
                stand();
                motion.setActivity(PetActivity::Idle);
            }
            if (!motion.playVmd(file, error, onLedge))
                return apiError(400, error);
            fromApi = hadMotion = true;
            return {};
        }
        const auto a = activity();
        if (a == PetActivity::Held || a == PetActivity::Fall)
            return apiError(409, "character is busy");
        if (!args["dx"].isDouble() && !args["x"].isDouble())
            return apiError(400, "provide x or dx");
        const int x = geometry().center().x();
        const double delta =
            args["x"].isDouble() ? args["x"].toDouble() - x : args["dx"].toDouble();
        const int distance = qRound(std::clamp(delta, -1000000., 1000000.));
        if (args.value("run").toBool() && run)
            run(distance);
        else
            walk(distance);
        return {200, {{"ok", true}, {"targetX", x + distance}}};
    }
    void configure();
    void memories();
};

Conversation::Conversation(QWidget &pet, mmp::sdk::AvatarRef c, PetMotion &m,
                           std::function<PetActivity()> a, std::function<void(int)> w,
                           std::function<void()> s, Conversation *replacing)
    : impl(std::make_unique<Impl>(pet, std::move(c), m, std::move(a), std::move(w), std::move(s),
                                  replacing ? replacing->impl.get() : nullptr))
{
}
Conversation::~Conversation() = default;
QString Conversation::name() const
{
    return impl->characterName;
}
QString Conversation::persona() const
{
    return impl->speakingStyle;
}
int Conversation::bondStage() const
{
    return impl->bond.Stage();
}
void Conversation::setWindowHandlers(std::function<void(int)> run, std::function<bool()> onWindow,
                                     std::function<bool()> focusing)
{
    impl->run = std::move(run);
    impl->onWindow = std::move(onWindow);
    impl->focusing = std::move(focusing);
}
void Conversation::setMilestonePhoto(std::function<void(const QString &)> handler)
{
    impl->milestonePhoto = std::move(handler);
}
void Conversation::setPlannerHandler(std::function<bool(const QString &)> handler)
{
    impl->planner = std::move(handler);
}
void Conversation::clicked(bool head)
{
    impl->addBond(BondAction::Click);
    impl->event("click", {{"part", head ? "head" : "body"}});
}
void Conversation::tick(double dt)
{
    impl->update(dt);
}
bool Conversation::talk(QString msg)
{
    return impl->ask(msg);
}
bool Conversation::busy() const
{
    return impl->request || !impl->line.isEmpty() || impl->awaiting > 0 || impl->meetingMember() ||
           (impl->input && impl->input->isVisible());
}
void Conversation::award(BondAction action)
{
    impl->addBond(action);
}
void Conversation::say(QString text, QString soundFile)
{
    impl->endMeeting();
    QByteArray bytes;
    if (!soundFile.isEmpty())
    {
        QFile f(soundFile);
        if (f.open(QIODevice::ReadOnly) && f.size() <= 64 * 1024 * 1024)
            bytes = f.readAll();
    }
    impl->speak(text, bytes);
}
void Conversation::rewrite(QString prompt, std::function<void(QString)> done)
{
    if (impl->model().isEmpty())
    {
        done({});
        return;
    }
    impl->net.chat(impl->llm(), impl->model(),
                   QJsonArray{message("system", impl->speakingStyle), message("user", prompt)}, {},
                   [done = std::move(done)](QString answer, QString error) {
                       done(error.isEmpty() ? answer : QString{});
                   },
                   impl->apiKey());
}
bool Conversation::startBanter()
{
    for (auto *other : Impl::companions())
        if (other != impl.get() && impl->beginMeeting(other, true))
            return true;
    return false;
}
void Conversation::openTalk()
{
    auto &p = *impl;
    if (!p.input)
    {
        p.input = new TalkInput(p.pet);
        p.input->setObjectName("petTalk");
        p.input->setWindowTitle(QStringLiteral("与 %1 交谈").arg(p.characterName));
        auto *row = new QHBoxLayout(p.input);
        row->setContentsMargins(5, 3, 5, 3);
        row->setSizeConstraint(QLayout::SetNoConstraint);
        p.edit = new QLineEdit;
        p.edit->setObjectName("petTalkInput");
        p.edit->setMaxLength(500);
        p.edit->setPlaceholderText(QStringLiteral("说句话（Enter 发送，Esc 关闭）"));
        row->addWidget(p.edit);
        QObject::connect(p.edit, &QLineEdit::returnPressed, p.input, [this] {
            if (talk(impl->edit->text()))
                impl->edit->clear();
        });
    }
    p.endMeeting();
    p.input->show();
    p.position();
    p.input->raise();
    p.input->activateWindow();
    p.edit->setFocus();
}
void Conversation::Impl::configure()
{
    QDialog dialog(pet);
    dialog.setObjectName("petTalkSettings");
    dialog.setWindowTitle(QStringLiteral("交谈与语音设置"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *panel = new QWidget;
    auto *form = new QFormLayout(panel);
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setWidget(panel);
    scroll->setFrameShape(QFrame::NoFrame);
    layout->addWidget(scroll);
    dialog.resize(540, std::min(760, pet->screen()->availableGeometry().height() - 30));
    auto *nameEdit = new QLineEdit(characterName);
    nameEdit->setObjectName("personaName");
    auto *personaEdit = new QPlainTextEdit(speakingStyle);
    personaEdit->setObjectName("personaText");
    personaEdit->setMaximumHeight(70);
    auto *userEdit = new QLineEdit(textSetting("user"));
    auto *personaActions = new QHBoxLayout;
    auto *importPersona = new QPushButton(QStringLiteral("导入角色设定…")),
         *exportPersona = new QPushButton(QStringLiteral("导出角色设定…"));
    auto *restorePersona = new QPushButton(QStringLiteral("恢复默认角色设定"));
    restorePersona->setObjectName("restorePersonaDefaults");
    personaActions->addWidget(restorePersona);
    personaActions->addWidget(importPersona);
    personaActions->addWidget(exportPersona);
    connect(restorePersona, &QPushButton::clicked, &dialog, [this, nameEdit, personaEdit] {
        nameEdit->setText(defaultName()); personaEdit->setPlainText(defaultPersona());
    });
    connect(importPersona, &QPushButton::clicked, &dialog, [&] {
        QString data;
        auto f = QFileDialog::getOpenFileName(&dialog, QStringLiteral("导入角色设定"), {},
                                              QStringLiteral("Text (*.txt);;All files (*)"));
        if (f.isEmpty())
            return;
        if (!readConversationText(f, data))
        {
            QMessageBox::warning(&dialog, QStringLiteral("导入失败"), f);
            return;
        }
        data.replace("\r\n", "\n");
        auto first = data.section('\n', 0, 0);
        if (first.startsWith("Name:", Qt::CaseInsensitive))
        {
            nameEdit->setText(first.mid(5).trimmed());
            data = data.mid(first.size()).trimmed();
        }
        personaEdit->setPlainText(data);
    });
    connect(exportPersona, &QPushButton::clicked, &dialog, [&] {
        auto f = QFileDialog::getSaveFileName(&dialog, QStringLiteral("导出角色设定"), {},
                                              QStringLiteral("Text (*.txt)"));
        if (!f.isEmpty() && !saveConversationText(f, "Name: " + nameEdit->text() + "\n\n" +
                                                         personaEdit->toPlainText() + "\n"))
            QMessageBox::warning(&dialog, QStringLiteral("导出失败"), f);
    });
    auto *host = new QLineEdit(llm());
    auto *keyEdit = new QLineEdit(textSetting("apiKey"));
    keyEdit->setEchoMode(QLineEdit::Password);
    auto *models = new QComboBox;
    models->setEditable(true);
    models->setEditText(model());
    auto *list = new QPushButton(QStringLiteral("获取模型列表"));
    auto *modelRow = new QHBoxLayout;
    modelRow->addWidget(models);
    modelRow->addWidget(list);
    form->addRow(QStringLiteral("角色名"), nameEdit);
    form->addRow(QStringLiteral("性格与说话方式"), personaEdit);
    form->addRow(personaActions);
    form->addRow(QStringLiteral("如何称呼你"), userEdit);
    form->addRow(QStringLiteral("模型服务地址"), host);
    form->addRow(QStringLiteral("API Key"), keyEdit);
    form->addRow(QStringLiteral("模型"), modelRow);
    auto *voiceOn = new QCheckBox(QStringLiteral("朗读回复"));
    voiceOn->setChecked(flag("voice", false));
    auto *voiceHost = new QComboBox;
    voiceHost->setEditable(true);
    voiceHost->addItems({"http://127.0.0.1:50021", "http://127.0.0.1:10101"});
    voiceHost->setCurrentText(voiceUrl());
    auto *direct = new QCheckBox(QStringLiteral("直接使用 VOICEVOX CORE 0.16 文件"));
    direct->setChecked(flag("voiceDirect", false));
    auto *folder = new QLineEdit(textSetting("voiceFolder"));
    auto *browse = new QPushButton(QStringLiteral("浏览…"));
    auto *folderRow = new QHBoxLayout;
    folderRow->addWidget(folder);
    folderRow->addWidget(browse);
    connect(browse, &QPushButton::clicked, &dialog, [&] {
        auto f = QFileDialog::getExistingDirectory(&dialog, QStringLiteral("VOICEVOX 安装目录"),
                                                   folder->text());
        if (!f.isEmpty())
            folder->setText(f);
    });
    auto *speaker = new QSpinBox;
    speaker->setRange(0, 2147483647);
    speaker->setValue(speakerId());
    auto *voiceList = new QPushButton(QStringLiteral("获取说话人列表"));
    auto *speakerRow = new QHBoxLayout;
    speakerRow->addWidget(speaker);
    speakerRow->addWidget(voiceList);
    form->addRow(voiceOn);
    form->addRow(QStringLiteral("VOICEVOX / AivisSpeech"), voiceHost);
    form->addRow(direct);
    form->addRow(QStringLiteral("VOICEVOX 安装目录"), folderRow);
    form->addRow(QStringLiteral("说话人 ID"), speakerRow);
    auto *strength = new QDoubleSpinBox;
    strength->setRange(0., 2.);
    strength->setSingleStep(.1);
    strength->setValue(settings().value("talk/styleStrength", 1.).toDouble());
    form->addRow(QStringLiteral("AivisSpeech 风格强度"), strength);
    auto *audition = new QPushButton(QStringLiteral("试听当前声音"));
    form->addRow(audition);
    ConversationVoice sample(net);
    connect(audition, &QPushButton::clicked, &dialog, [&] {
        const auto phrase = QStringLiteral("こんにちは。今日もよろしくね。");
        if (direct->isChecked())
            sample.synthesizeFiles(folder->text(), speaker->value(), phrase);
        else
            sample.synthesize(voiceHost->currentText(), speaker->value(), strength->value(),
                              phrase);
    });
    auto *initiativeOn = new QCheckBox(QStringLiteral("主动问候与闲聊"));
    initiativeOn->setChecked(flag("initiative", true));
    form->addRow(initiativeOn);
    auto *chatter = new QSpinBox;
    chatter->setRange(0, 1440);
    chatter->setSpecialValueText(QStringLiteral("关闭"));
    chatter->setValue(settings().value("talk/chatterMinutes", 45).toInt());
    auto *banter = new QSpinBox;
    banter->setRange(0, 1440);
    banter->setSpecialValueText(QStringLiteral("关闭"));
    banter->setValue(settings().value("talk/banterMinutes", 30).toInt());
    form->addRow(QStringLiteral("主动闲聊间隔（分钟）"), chatter);
    form->addRow(QStringLiteral("角色间交谈间隔（分钟）"), banter);
    auto *memoryOn = new QCheckBox(QStringLiteral("记住交谈内容"));
    memoryOn->setChecked(flag("memory", true));
    form->addRow(memoryOn);
    auto *bondOn = new QCheckBox(QStringLiteral("记录亲密度"));
    bondOn->setChecked(flag("bond", true));
    form->addRow(bondOn);
    auto *apiOn = new QCheckBox(QStringLiteral("启用本机 HTTP 控制接口"));
    apiOn->setChecked(ConversationApi::instance().enabled());
    auto *port = new QSpinBox;
    port->setRange(1, 65535);
    port->setValue(settings().value("talk/apiPort", 50080).toInt());
    form->addRow(apiOn);
    form->addRow(QStringLiteral("接口端口"), port);
    auto *status = new QLabel;
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    layout->addWidget(status);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    const QPointer<QDialog> alive = &dialog;
    connect(list, &QPushButton::clicked, &dialog, [=, this] {
        net.request(
            host->text(), "/models", {},
            [=](QByteArray bytes, QString error) {
                if (!alive)
                    return;
                if (!error.isEmpty())
                {
                    status->setText(error);
                    return;
                }
                const auto previous = models->currentText();
                models->clear();
                for (const auto &v : QJsonDocument::fromJson(bytes).object()["data"].toArray())
                    if (auto id = v.toObject()["id"].toString(); !id.isEmpty())
                        models->addItem(id);
                if (models->findText(previous) >= 0)
                    models->setCurrentText(previous);
                status->setText(QStringLiteral("Fetched %1 models").arg(models->count()));
            },
            true, keyEdit->text());
    });
    connect(voiceList, &QPushButton::clicked, &dialog, [=, this] {
        if (direct->isChecked())
        {
            using Voices = std::vector<std::pair<std::wstring, int>>;
            using Result = std::pair<std::wstring, Voices>;
            auto *worker = new QFutureWatcher<Result>(alive);
            connect(worker, &QFutureWatcher<Result>::finished, alive, [=] {
                const auto [error, voices] = worker->result();
                worker->deleteLater();
                if (!error.empty())
                {
                    status->setText(from(error));
                    return;
                }
                QMenu list;
                for (const auto &[name, id] : voices)
                    list.addAction(from(name))->setData(id);
                if (auto *choice =
                        list.exec(voiceList->mapToGlobal(QPoint(0, voiceList->height()))))
                    speaker->setValue(choice->data().toInt());
            });
            worker->setFuture(QtConcurrent::run([path = folder->text().toStdWString()] {
                Voices voices;
                auto error = VoicevoxCore::Voices(path, voices);
                return Result{error, std::move(voices)};
            }));
            return;
        }
        net.request(
            voiceHost->currentText(), "/speakers", {},
            [=](QByteArray bytes, QString error) {
                if (!alive)
                    return;
                if (!error.isEmpty())
                {
                    status->setText(error);
                    return;
                }
                QMenu list;
                for (const auto &entry : QJsonDocument::fromJson(bytes).array())
                    for (const auto &v : entry.toObject()["styles"].toArray())
                    {
                        const auto style = v.toObject();
                        auto *action = list.addAction(entry.toObject()["name"].toString() + " (" +
                                                      style["name"].toString() + ")");
                        action->setData(style["id"].toInt());
                    }
                if (auto *choice =
                        list.exec(voiceList->mapToGlobal(QPoint(0, voiceList->height()))))
                    speaker->setValue(choice->data().toInt());
            },
            true);
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&, this] {
        if (!ConversationNetwork::allowed(QUrl(host->text())) ||
            !ConversationNetwork::allowed(QUrl(voiceHost->currentText())))
        {
            status->setText(QStringLiteral("The model and voice addresses must be valid HTTP or HTTPS services."));
            return;
        }
        auto &api = ConversationApi::instance();
        QString error;
        if (apiOn->isChecked() && !api.listen(quint16(port->value()), error))
        {
            status->setText(error);
            return;
        }
        if (!apiOn->isChecked())
            api.close();
        auto conf = settings();
        conf.beginGroup("talk");
        conf.setValue("api", apiOn->isChecked());
        conf.setValue("apiPort", port->value());
        conf.setValue("user", userEdit->text());
        conf.setValue("endpoint", host->text());
        conf.setValue("apiKey", keyEdit->text());
        if (model() != models->currentText() || speakingStyle != personaEdit->toPlainText() ||
            characterName != nameEdit->text())
            history = {};
        conf.setValue("model", models->currentText());
        conf.setValue("voice", voiceOn->isChecked());
        settings().setValue(speakerSetting(), speaker->value());
        conf.setValue("voiceEndpoint", voiceHost->currentText());
        conf.setValue("voiceDirect", direct->isChecked());
        conf.setValue("voiceFolder", folder->text());
        conf.setValue("initiative", initiativeOn->isChecked());
        conf.setValue("banterMinutes", banter->value());
        conf.setValue("chatterMinutes", chatter->value());
        nextChatter = nextBanter = 0;
        conf.setValue("styleStrength", strength->value());
        conf.setValue("memory", memoryOn->isChecked());
        conf.setValue("bond", bondOn->isChecked());
        characterName = nameEdit->text();
        speakingStyle = personaEdit->toPlainText();
        if (!CharacterPersona(path).save(characterName, speakingStyle))
        {
            status->setText(QStringLiteral("Could not save the character persona."));
            return;
        }
        dialog.accept();
    });
    dialog.exec();
}
void Conversation::Impl::memories()
{
    QDialog dialog(pet);
    dialog.setWindowTitle(QStringLiteral("记忆与亲密度"));
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(QStringLiteral("%1 · %2 pts · together %3 days")
                                     .arg(stages[bond.Stage()])
                                     .arg(bond.Points())
                                     .arg(bond.DaysTogether())));
    auto *list = new QListWidget;
    layout->addWidget(list);
    auto *row = new QHBoxLayout;
    layout->addLayout(row);
    auto *note = new QLineEdit;
    note->setPlaceholderText(QStringLiteral("添加一条记忆"));
    note->setMaxLength(200);
    auto *add = new QPushButton(QStringLiteral("添加"));
    auto *remove = new QPushButton(QStringLiteral("删除选中"));
    row->addWidget(note);
    row->addWidget(add);
    row->addWidget(remove);
    auto reload = [&] {
        list->clear();
        for (const auto &e : memory.Entries())
        {
            auto *item = new QListWidgetItem(from(e.date) + "  " + from(e.text), list);
            item->setData(Qt::UserRole, e.id);
        }
    };
    reload();
    connect(add, &QPushButton::clicked, &dialog, [&] {
        if (memory.Add(note->text().toStdWString(), TodayDate()))
        {
            memory.Save();
            note->clear();
            reload();
        }
    });
    connect(remove, &QPushButton::clicked, &dialog, [&] {
        if (auto *selected = list->currentItem())
        {
            memory.Remove(selected->data(Qt::UserRole).toInt());
            memory.Save();
            reload();
        }
    });
    auto *tools = new QHBoxLayout;
    layout->addLayout(tools);
    auto *bulk = new QPushButton(QStringLiteral("批量添加…")),
         *exportMemory = new QPushButton(QStringLiteral("导出…")),
         *clear = new QPushButton(QStringLiteral("全部删除"));
    tools->addWidget(bulk);
    tools->addWidget(exportMemory);
    tools->addWidget(clear);
    connect(clear, &QPushButton::clicked, &dialog, [&] {
        if (QMessageBox::question(&dialog, QStringLiteral("删除记忆"),
                                  QStringLiteral("删除此角色的全部记忆？")) == QMessageBox::Yes)
        {
            memory.Clear();
            memory.Save();
            reload();
        }
    });
    connect(exportMemory, &QPushButton::clicked, &dialog, [&] {
        auto f = QFileDialog::getSaveFileName(&dialog, QStringLiteral("导出记忆"), {},
                                              QStringLiteral("Text (*.txt)"));
        if (f.isEmpty())
            return;
        QString data;
        for (const auto &e : memory.Entries())
            data += from(e.date) + "\t" + from(e.text) + "\n";
        if (!saveConversationText(f, data))
            QMessageBox::warning(&dialog, QStringLiteral("无法导出"), f);
    });
    connect(bulk, &QPushButton::clicked, &dialog, [&] {
        QDialog editor(&dialog);
        editor.setWindowTitle(QStringLiteral("批量添加记忆"));
        auto *box = new QVBoxLayout(&editor);
        auto *notes = new QPlainTextEdit;
        notes->setPlaceholderText(QStringLiteral("每行一条记忆，可用 YYYY-MM-DD 开头。"));
        box->addWidget(notes);
        auto *load = new QPushButton(QStringLiteral("从文本文件读取…"));
        box->addWidget(load);
        connect(load, &QPushButton::clicked, &editor, [&] {
            auto file = QFileDialog::getOpenFileName(&editor, QStringLiteral("导入记忆"), {},
                                                     QStringLiteral("Text (*.txt);;All files (*)"));
            if (file.isEmpty())
                return;
            QString data;
            if (readConversationText(file, data))
                notes->appendPlainText(data);
            else
                QMessageBox::warning(&editor, QStringLiteral("导入失败"), file);
        });
        auto *done = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        box->addWidget(done);
        connect(done, &QDialogButtonBox::accepted, &editor, &QDialog::accept);
        connect(done, &QDialogButtonBox::rejected, &editor, &QDialog::reject);
        if (editor.exec() != QDialog::Accepted)
            return;
        for (auto row : notes->toPlainText().split('\n', Qt::SkipEmptyParts))
        {
            row = row.trimmed();
            auto day = TodayDate();
            if (row.size() > 10 && row[10].isSpace() &&
                QDate::fromString(row.left(10), Qt::ISODate).isValid())
            {
                day = row.left(10).toStdWString();
                row = row.mid(11).trimmed();
            }
            memory.Add(row.toStdWString(), day);
        }
        memory.Save();
        reload();
    });
    dialog.resize(460, 280);
    dialog.exec();
}
void Conversation::populateMenu(QMenu &menu)
{
    auto *chat = menu.addMenu(QStringLiteral("交谈"));
    chat->setObjectName("petConversation");
    chat->addAction(QStringLiteral("说句话…"), impl.get(), [this] { openTalk(); })
        ->setObjectName("petTalkAction");
    chat->addAction(QStringLiteral("交谈与语音设置…"), impl.get(), [this] { impl->configure(); })
        ->setObjectName("petConfigureTalk");
    chat->addAction(QStringLiteral("记忆与亲密度…"), impl.get(), [this] { impl->memories(); });
    auto *pair =
        chat->addAction(QStringLiteral("和另一位角色聊天"), impl.get(), [this] { startBanter(); });
    QObject::connect(chat, &QMenu::aboutToShow, chat, [this, pair] {
        pair->setEnabled(Impl::companions().size() > 1 && !Impl::meeting().first &&
                         !impl->model().isEmpty());
    });
    chat->addAction(QStringLiteral("停止说话"), impl.get(), [this] {
        impl->cancelTalk();
        impl->bubble->hide();
    });
}
} // namespace mmp::qtapp
