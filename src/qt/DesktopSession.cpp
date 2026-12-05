// SPDX-License-Identifier: GPL-3.0-only
#include "Character.hpp"
#include "DesktopPet.hpp"
#include "pmx/OriginalModel.hpp"
#include "PmxProvider.hpp"
#include "services/Conversation.hpp"
#include "services/DesktopTools.hpp"
#include "services/DesktopToolsPlatform.hpp"
#include "services/GraphicsDevice.hpp"
#include "services/Updates.hpp"
#include "services/Visits.hpp"
#include <QAction>
#include <QMenu>
#include "PluginManager.hpp"
#include "PluginSettingsWindow.hpp"
#include <QThread>
#include <atomic>

#include <QApplication>
#include <QDialog>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QCommandLineParser>
#include <QDir>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QMessageBox>
#include <QPointer>
#include <QProgressDialog>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QScreen>
#include <QStandardPaths>
#include <QTimer>
#include <QLockFile>
#include <QLocalServer>
#include <QLocalSocket>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtConcurrentRun>
#include <cstdio>
#include <cwctype>
#include <algorithm>
#include <utility>

#include "DesktopSession.hpp"

namespace mmp::qtapp
{
namespace
{
using namespace mmp;
using namespace mmp::qtapp;
namespace fs = std::filesystem;

struct LoadResult
{
    mmp::sdk::AvatarRef character;
    QString error;
};

QString modelIdentity(const fs::path &path)
{
    const QFileInfo file(QString::fromStdU16String(path.u16string()));
    auto identity = file.canonicalFilePath();
    if (identity.isEmpty()) identity = file.absoluteFilePath();
#ifdef Q_OS_WIN
    identity = identity.toCaseFolded();
#endif
    return identity;
}

} // namespace

struct DesktopSession::Impl : public QObject,public mmp::sdk::HostServices
{
    struct Companion {
        mmp::sdk::AvatarRef character;
        std::unique_ptr<DesktopPet> pet;
        std::unique_ptr<Conversation> chat;
    };
  public:
    explicit Impl(fs::path directory, QObject *parent, ModelLoader loader, SurfacesFactory surfaces)
        : QObject(parent), shaders(std::move(directory)), updates(this), modelLoader(std::move(loader)),
          surfacesFactory(std::move(surfaces)), plugins(*this,this)
    {
        plugins.registerBuiltin(std::make_shared<PmxProvider>());
        QStringList paths{QDir(QCoreApplication::applicationDirPath()).filePath("plugins"),QDir(dataDirectory()).filePath("plugins")};
        paths.append(qEnvironmentVariable("MMP_PLUGIN_PATH").split(QDir::listSeparator(),Qt::SkipEmptyParts));plugins.discover(paths);
        tools.bindUpdates(updates);
        tools.bindVisits(visits);
        updates.setNotificationHandler([this](const QString &text) { updateNotices.append(text); deliverUpdateMessages(); });
        updates.setOfferHandler([this](const QString &text, std::function<void(bool)> answer) {
            if (updateDecision) finishUpdateDecision(false);
            updateOffer = text; updateDecision = std::move(answer);
            deliverUpdateMessages();
        });
        updates.setRestartHandler([this](std::function<void()> complete) {
            auto *timer = new QTimer(this);
            auto quiet = std::make_shared<QElapsedTimer>();
            connect(timer, &QTimer::timeout, this, [this, timer, quiet, complete = std::move(complete)] {
                if (!updateNotices.isEmpty() || anyoneTalking()) { quiet->invalidate(); return; }
                if (!quiet->isValid()) quiet->start();
                if (quiet->elapsed() >= 800) { timer->stop(); timer->deleteLater(); complete(); }
            });
            timer->start(100);
        });
        auto *messages = new QTimer(this);
        connect(messages, &QTimer::timeout, this, [this] { deliverUpdateMessages(); });
        messages->start(500);
        updates.start();
    }

    ~Impl()override{
        visits.stop();
        for(auto &[id,companion]:pets)visits.unbind(*companion->pet);
        for(auto &[id,request]:pending)request.cancelled->store(true);
        for(auto watcher:workers)if(watcher)watcher->waitForFinished();
        closeWindows({});
    }
    void start(const QString &file,bool details)
    {
        if(!file.isEmpty()){load(fs::path(file.toStdU16String()),details);return;}
        const auto saved=tools.savedCharacters();
        if(saved.isEmpty())choose();else for(const auto&p:saved)load(fs::path(p.toStdU16String()),false);
    }
    void command(const QString&value){
        if(value=="manage"){auto*w=new mmp::plugins::PluginSettingsWindow(plugins);w->setAttribute(Qt::WA_DeleteOnClose);registerWindow(w);w->show();return;}
        if(!pending.empty()&&pets.empty()){startupCommand=value;return;}
        if(!plugins.invoke(value,pets.empty()?mmp::sdk::AvatarRef{}:pets.begin()->second->character))tools.notify(tr("插件命令不可用：%1").arg(value));
    }
    void activate(const QString &file,bool details)
    {
        if(!file.isEmpty())
        {
            const auto requested=QFileInfo(file).absoluteFilePath();
            for(const auto &[id,p]:pets)
                if(modelIdentity(p->character->IdentityPath())==modelIdentity(fs::path(requested.toStdU16String())))
                { p->pet->raise();if(details)showDetails(id);return; }
            load(fs::path(requested.toStdU16String()),details);
        }
        else if(!pets.empty())pets.begin()->second->pet->raise();
    }
    void choose(unsigned id = 0)
    {
        const auto path = QFileDialog::getOpenFileName(nullptr, tr("打开桌宠模型"), {},
            plugins.fileFilters());
        if (!path.isEmpty()) load(fs::path(path.toStdU16String()),false,id);
        else if(pets.empty() && pending.empty())qApp->quit();
    }

    void load(fs::path file, bool openDetails, unsigned id = 0)
    {
        file=fs::absolute(file).lexically_normal().make_preferred();
        const auto identity = modelIdentity(file);
        for (const auto &[key, companion] : pets)
            if (modelIdentity(companion->character->IdentityPath()) == identity)
            {
                if (key == id)
                {
                    pending.erase(id);
                    if (openDetails) showDetails(id);
                }
                else tools.notify(tr("这个模型已经在桌面上。"));
                return;
            }
        for (const auto &[key, request] : pending)
            if (key != id && request.identity == identity)
            {
                tools.notify(tr("这个模型正在载入。"));
                return;
            }
        if (!id) {
            size_t count=pets.size();
            for (auto [key,ticket]:pending) if (!pets.contains(key)) ++count;
            if (count >= 6) { tools.notify(tr("最多可同时显示 6 个角色。"));return; }
            id=++nextId;
        }
        const unsigned ticket=++generation;
        if(auto old=pending.find(id);old!=pending.end())old->second.cancelled->store(true);
        auto cancelled=std::make_shared<std::atomic_bool>(false);pending[id]={ticket,identity,cancelled};
        auto *watcher=new QFutureWatcher<LoadResult>(this);workers.push_back(watcher);
        auto *progress=new QProgressDialog(tr("正在载入角色…"),tr("取消"),0,0);
        progress->setWindowTitle(tr("桌面角色"));progress->setAutoClose(false);progress->show();
        connect(progress,&QProgressDialog::canceled,this,[this,id,ticket] {
            if(current(id,ticket)){pending.at(id).cancelled->store(true);pending.erase(id);}
            if(pets.empty() && pending.empty())qApp->quit();
        });
        connect(watcher,&QFutureWatcher<LoadResult>::finished,this,[=,this] {
            auto result=watcher->result();watcher->deleteLater();
            finishLoading(id,ticket,file,openDetails,std::move(result),progress);

        });
        watcher->setFuture(QtConcurrent::run([this,file,loader=modelLoader,cancelled] {
            try {
                QString error;auto character=loader?loader(file):plugins.load(QUrl::fromLocalFile(QString::fromStdU16String(file.u16string())),[cancelled]{return cancelled->load();},&error);
                if(character&&character->thread()!=qApp->thread())character->moveToThread(qApp->thread());
                return LoadResult{std::move(character),error};
            }catch(const std::exception&e){return LoadResult{{},QString::fromUtf8(e.what())};}
        }));
    }
  private:
    void finishLoading(unsigned id, unsigned ticket, const fs::path &file, bool openDetails,
                       LoadResult result, QPointer<QProgressDialog> progress)
    {
        if (!current(id,ticket)) { if(progress){progress->hide();progress->deleteLater();} return; }
        const bool earlierNewActor = !pets.contains(id) && std::any_of(pending.begin(), pending.end(),
            [this,id](const auto &request) { return request.first < id && !pets.contains(request.first); });
        // Constructing an actor registers its API, conversation and saved-position slot.
        // Keep those registrations in request order even when workers finish out of order.
        if (QApplication::activeModalWidget() || earlierNewActor)
        {
            QTimer::singleShot(100, this, [this,id,ticket,file,openDetails,result=std::move(result),progress]() mutable {
                finishLoading(id,ticket,file,openDetails,std::move(result),progress);
            });
            return;
        }
        if(progress){progress->hide();progress->deleteLater();}
        pending.erase(id);
            try {
                if(!result.character)throw AssetError(result.error.toStdString());
                DesktopPet *replacing = nullptr;
                Conversation *previousChat = nullptr;
                QRect oldGeometry;
                if (auto previous = pets.find(id); previous != pets.end())
                {
                    replacing = previous->second->pet.get();
                    previousChat = previous->second->chat.get();
                    oldGeometry = replacing->confirmedGeometry();
                }
                auto next=std::make_unique<Companion>();
                next->character=std::move(result.character);
                next->pet=std::make_unique<DesktopPet>(next->character,shaders,[this,id]{showDetails(id);},[this,id]{choose(id);},surfacesFactory?surfacesFactory():nullptr);
                auto &pet=*next->pet;
                next->chat=std::make_unique<Conversation>(pet,next->character,pet.motionController(),
                    [&pet]{return pet.activity();},[&pet](int dx){pet.startWalk(dx);},[&pet]{pet.stand();}, previousChat);
                auto *chat=next->chat.get();
                chat->populateMenu(*pet.actionsMenu());
                chat->setPlannerHandler([this,chat,id](const QString &s){
                    if (answerUpdate(id, s)) return true;
                    auto reply=tools.handlePlannerRequest(s);
                    if(reply.isEmpty())return false;chat->say(reply);return true;});
                chat->setWindowHandlers([&pet](int dx){pet.startWalk(dx,true);},[&pet]{return pet.onWindow();},[this]{return tools.focusing();});
                pet.setConversationHandlers([chat]{chat->openTalk();},[chat](bool head){chat->clicked(head);},
                                            [chat](double dt){chat->tick(dt);}, [chat]{return chat->busy();});
                chat->setMilestonePhoto([this](const QString &label){tools.capture(true,label);});
                pet.actionsMenu()->addAction(tr("图形设备…"),&pet,[&pet]{showGraphicsDevice(pet);});
                updates.populateMenu(*pet.actionsMenu(), &pet);
                pet.actionsMenu()->addAction(tr("重置全部角色的姿势与物理"), this, [this] {
                    for (auto &[otherId, other] : pets) other->pet->resetPose();
                })->setObjectName("resetAllPets");
                plugins.populateMenu(*pet.actionsMenu(),next->character);
                pet.actionsMenu()->addAction(tr("插件…"),this,[this]{command("manage");});
                if(replacing)visits.unbind(*replacing);
                visits.bind(pet,chat->name(),[chat](const QString &text){chat->say(text);});
                tools.bind(pet,[this]{choose();},[this,id]{QTimer::singleShot(0,this,[this,id]{remove(id);});},[chat](const QString &s){chat->say(s);}, replacing,
                           [chat](MikuMikuPerch::BondAction action){chat->award(action);});
                if (replacing)
                    pet.move(oldGeometry.x() + oldGeometry.width() / 2 - pet.width() / 2,
                             oldGeometry.bottom() + 1 - pet.height());
                if(auto action=pet.findChild<QAction*>("openAvatarDetails"))action->setVisible(plugins.hasPrimary(next->character));
                if(replacing)closeWindows(mmp::sdk::avatarIdentity(pets.at(id)->character->info()));
                if (updateAsker == id) finishUpdateDecision(false);
                pet.show();pets[id]=std::move(next);
                saveModels();
                if(!startupCommand.isEmpty()){const auto command=std::exchange(startupCommand,{});plugins.invoke(command,pets[id]->character);}
                if(openDetails)showDetails(id);
            } catch(const std::exception &e) {
                QMessageBox::critical(nullptr,tr("无法打开角色"),QString::fromUtf8(e.what()));
                if(pets.empty() && pending.empty())QCoreApplication::exit(1);
            }
    }
    bool anyoneTalking() const
    {
        for (const auto &[id, companion] : pets)
        {
            if (companion->pet->property("banterActive").toBool()) return true;
            if (auto *bubble = companion->pet->findChild<QWidget *>("petSpeechBubble"); bubble && bubble->isVisible()) return true;
        }
        return false;
    }
    bool freeToOffer(const Companion &companion) const
    {
        const auto &pet = *companion.pet;
        if (!pet.visibleOnDesktop() || pet.property("desktopInputIdleSeconds").toInt() >= 90) return false;
        if (pet.activity() != PetActivity::Idle && pet.activity() != PetActivity::Sit && pet.activity() != PetActivity::Lie) return false;
        return true;
    }
    void deliverUpdateMessages()
    {
        if (updateChoice)
            if (auto asker = pets.find(updateAsker); asker != pets.end())
            {
                const auto &pet = *asker->second->pet;
                const auto area = pet.screen()->availableGeometry();
                const auto head = pet.speechHead();
                updateChoice->move(std::clamp(head.x() - updateChoice->width() / 2, area.left(), std::max(area.left(), area.right() - updateChoice->width() + 1)),
                                   std::clamp(pet.geometry().bottom() - updateChoice->height(), area.top(), std::max(area.top(), area.bottom() - updateChoice->height() + 1)));
            }
        if (anyoneTalking()) return;
        for (auto &[id, companion] : pets)
        {
            if (!freeToOffer(*companion)) continue;
            if (!updateNotices.isEmpty())
            {
                companion->chat->say(updateNotices.takeFirst());
                return;
            }
            if (!updateDecision || updateOffer.isEmpty() || updateChoice) return;
            updateAsker = id;
            companion->chat->say(updateOffer); updateOffer.clear();
            auto *choice = new QDialog(companion->pet.get(), Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
            updateChoice = choice; choice->setAttribute(Qt::WA_DeleteOnClose);
            choice->setObjectName("petUpdateChoice");
            auto *buttons = new QHBoxLayout(choice);
            auto *yes = new QPushButton(tr("是，更新")), *no = new QPushButton(tr("暂不更新"));
            yes->setObjectName("acceptPetUpdate"); no->setObjectName("declinePetUpdate");
            buttons->addWidget(yes); buttons->addWidget(no);
            connect(yes, &QPushButton::clicked, this, [this] { finishUpdateDecision(true); });
            connect(no, &QPushButton::clicked, this, [this] { finishUpdateDecision(false); });
            connect(choice, &QDialog::rejected, this, [this] { finishUpdateDecision(false); });
            choice->adjustSize();
            const auto head = companion->pet->speechHead();
            choice->move(head.x() - choice->width() / 2, companion->pet->geometry().bottom() - choice->height());
            choice->show();
            return;
        }
    }
    bool answerUpdate(unsigned id, const QString &text)
    {
        if (!updateDecision || updateAsker != id) return false;
        const auto value = text.trimmed().toLower();
        static const QRegularExpression yes(QStringLiteral("^(?:yes(?: please)?|update(?: now)?|sure|ok(?:ay)?|是(?:的)?|好(?:的)?|更新(?:吧|一下)?|はい|うん|更新して)[.!?。！？、，\\s]*$"));
        static const QRegularExpression no(QStringLiteral("^(?:no|not now|later|取消|不用|不要|稍后|いいえ|今はしない)[.!?。！？、，\\s]*$"));
        if (!yes.match(value).hasMatch() && !no.match(value).hasMatch()) return false;
        finishUpdateDecision(yes.match(value).hasMatch());
        return true;
    }
    void finishUpdateDecision(bool accepted)
    {
        if (accepted)
            if (auto asker = pets.find(updateAsker); asker != pets.end()) updates.showDialog(asker->second->pet.get());
        auto answer = std::exchange(updateDecision, {});
        updateOffer.clear(); updateAsker = 0;
        if (updateChoice) { updateChoice->hide(); updateChoice->deleteLater(); updateChoice.clear(); }
        if (answer) answer(accepted);
    }
    bool current(unsigned id,unsigned ticket)const {auto it=pending.find(id);return it!=pending.end() && it->second.ticket==ticket;}
    void saveModels() {
        QStringList models;
        for(const auto &[id,p]:pets)models<<QString::fromStdU16String(p->character->IdentityPath().u16string());
        tools.saveCharacters(models);
    }
    void remove(unsigned id) {
        if (updateAsker == id) finishUpdateDecision(false);
        if(auto i=pending.find(id);i!=pending.end())i->second.cancelled->store(true);
        if(auto i=pets.find(id);i!=pets.end()){
            visits.unbind(*i->second->pet);
            closeWindows(mmp::sdk::avatarIdentity(i->second->character->info()));
        }
        pending.erase(id);pets.erase(id);saveModels();
        if(pets.empty() && pending.empty())qApp->quit();
    }
    void showDetails(unsigned id){auto i=pets.find(id);if(i!=pets.end())plugins.invokePrimary(i->second->character);}
    void openSource(const QUrl&source,const QString&replace={})override{
        if(!source.isLocalFile()){notify(tr("这个提供者尚未提供远程角色加载。"));return;}
        unsigned id=0;for(const auto &[key,pet]:pets)if(mmp::sdk::avatarIdentity(pet->character->info())==replace)id=key;
        load(fs::path(source.toLocalFile().toStdU16String()),false,id);
    }
    void notify(const QString&text)override{tools.notify(text);}
    mmp::sdk::AvatarRef avatar(const QString&id)const override{
        for(const auto &[key,pet]:pets)if(mmp::sdk::avatarIdentity(pet->character->info())==id)return pet->character;
        return {};
    }
    bool validateFrame(const QString&id,const mmp::sdk::AvatarRef&candidate,QString*error)override{
        for(const auto &[key,pet]:pets)if(mmp::sdk::avatarIdentity(pet->character->info())==id){try{pet->pet->validateFrame(candidate);return true;}catch(const std::exception&e){if(error)*error=QString::fromUtf8(e.what());return false;}}
        if(error)*error=tr("角色已移除或替换。");return false;
    }
    QString applicationDirectory()const override{return QCoreApplication::applicationDirPath();}
    QString dataDirectory()const override{return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);}
    QString configurationDirectory()const override{return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);}
    void registerWindow(QWidget*w,const QString&id={})override{if(w)pluginWindows.push_back({w,id});}
    void closeWindows(const QString&id){for(auto&entry:pluginWindows)if(entry.first&&(id.isEmpty()||entry.second==id))delete entry.first.data();std::erase_if(pluginWindows,[](const auto&entry){return !entry.first;});}
    fs::path shaders;
    DesktopTools tools;
    Visits visits;
    Updates updates;
    ModelLoader modelLoader;
    SurfacesFactory surfacesFactory;
    mmp::plugins::PluginManager plugins;
    std::vector<QPointer<QFutureWatcher<LoadResult>>> workers;
    std::vector<std::pair<QPointer<QWidget>,QString>> pluginWindows;
    QString startupCommand;
    QStringList updateNotices;
    QString updateOffer;
    std::function<void(bool)> updateDecision;
    QPointer<QDialog> updateChoice;
    unsigned updateAsker = 0;
    std::map<unsigned,std::unique_ptr<Companion>> pets;
    struct Pending {unsigned ticket;QString identity;std::shared_ptr<std::atomic_bool> cancelled;};
    std::map<unsigned,Pending> pending;
    unsigned generation=0,nextId=0;
};

DesktopSession::DesktopSession(std::filesystem::path shaders, QObject *parent, ModelLoader loader,
                               SurfacesFactory surfaces)
    : QObject(parent), impl(std::make_unique<Impl>(std::move(shaders), this, std::move(loader),
                                                  std::move(surfaces))) {}
DesktopSession::~DesktopSession() = default;
void DesktopSession::start(const QString &file, bool details) { impl->start(file, details); }
void DesktopSession::activate(const QString &file, bool details) { impl->activate(file, details); }
void DesktopSession::command(const QString&value){impl->command(value);}
void DesktopSession::choose(unsigned id) { impl->choose(id); }
void DesktopSession::load(std::filesystem::path file, bool details, unsigned id) { impl->load(std::move(file), details, id); }
} // namespace mmp::qtapp
