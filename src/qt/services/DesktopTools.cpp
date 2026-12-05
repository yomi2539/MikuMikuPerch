// SPDX-License-Identifier: GPL-3.0-only
#include "DesktopToolsPlatform.hpp"
#include "OriginalSettings.hpp"
#include "DesktopTools_p.hpp"
#include <QApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QMenu>
#include <QMessageBox>
#include <QScreen>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QSystemTrayIcon>
#include <QTextStream>
#include <QToolTip>
#include <algorithm>

namespace mmp::qtapp
{

DesktopTools::Impl::Impl(DesktopTools &owner, Clock timeSource)
    : owner(owner),
      settings(QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
                   .filePath("desktop.ini"),
               QSettings::IniFormat),
      hotkey([this] { this->owner.capture(); })
{
    currentTime = timeSource ? std::move(timeSource) : [] { return QDateTime::currentDateTime(); };
    calendarAddress = loadOriginalSettings(settings, QDir(QCoreApplication::applicationDirPath()));
    if (!settings.contains("Mascot/ToonFolder") && settings.contains("Mascot/ToonDir"))
        settings.setValue("Mascot/ToonFolder", settings.value("Mascot/ToonDir"));
    settings.sync();
    initializeDesktopLanguage();
    planner.Load();
    phaseEnd = settings.value("focus/end").toLongLong();
    round = settings.value("focus/round").toInt();
    resting = settings.value("focus/resting").toBool();
    const auto secret = option("CalendarAddress").toString();
    if (!secret.isEmpty())
        calendarAddress =
            QString::fromStdWString(MikuMikuPerch::UnprotectText(secret.toStdWString()));
    nextRest = currentTime().addSecs(option("RestMinutes", 60).toInt() * 60);
    QObject::connect(&clock, &QTimer::timeout, &owner, [this] { tick(); });
    clock.start(1000);
    auto rememberPositions = [this] {
        for (int i = 0; i < pets.size(); ++i)
            if (pets[i])
            {
                const auto group = i == 0 ? QString("Mascot") : QString("Mascot%1").arg(i + 1);
                const auto key = group + "/X";
                if (settings.value(key, -1).toInt() != pets[i]->x())
                    settings.setValue(key, pets[i]->x());
            }
    };
    QObject::connect(qApp, &QCoreApplication::aboutToQuit, &owner, rememberPositions);
    auto *save = new QTimer(&owner);
    QObject::connect(save, &QTimer::timeout, &owner, rememberPositions);
    save->start(5000);
}
DesktopTools::Impl::~Impl()
{
    for (auto pet : pets)
        if (pet)
            if (auto *tray = pet->findChild<QSystemTrayIcon *>())
                if (auto *context = tray->contextMenu())
                {
                    context->clear();
                    context->addActions(pet->actionsMenu()->actions());
                }
    for (auto pet : pets)
        if (pet)
            pet->scaleChanged = {};
    delete plannerWindow.data();
    delete settingsWindow.data();
    delete alarmChoice.data();
}
QVariant DesktopTools::Impl::option(const QString &key, const QVariant &fallback) const
{
    return settings.value("Mascot/" + key, fallback);
}
void DesktopTools::Impl::put(const QString &key, const QVariant &value)
{
    settings.setValue("Mascot/" + key, value);
}

DesktopTools::DesktopTools(QObject *parent, Clock clock) : QObject(parent), d(std::make_unique<Impl>(*this, std::move(clock)))
{
}
DesktopTools::~DesktopTools() = default;
void DesktopTools::bindUpdates(Updates &updates)
{
    d->updates = &updates;
    updates.setAutomaticChecks(d->option("UpdateCheck", true).toBool());
}
void DesktopTools::bindVisits(Visits &visits)
{
    d->visits = &visits;
    visits.setEnabled(d->option("VisitEnabled", true).toBool());
}
QStringList DesktopTools::savedCharacters() const
{
    QStringList models;
    for (int i = 1; i <= 6; ++i)
    {
        const auto group = i == 1 ? QString("Mascot") : QString("Mascot%1").arg(i);
        const auto file = d->settings.value(group + "/Model").toString();
        if (file.isEmpty())
            break;
        const QFileInfo info(QDir(QCoreApplication::applicationDirPath()), file);
        if (info.isFile())
            models << info.absoluteFilePath();
    }
    return models;
}
void DesktopTools::saveCharacters(const QStringList &files)
{
    for (int i = 1; i <= 6; ++i)
    {
        const auto group = i == 1 ? QString("Mascot") : QString("Mascot%1").arg(i);
        d->settings.setValue(group + "/Model", files.value(i - 1));
    }
    d->settings.sync();
}
void DesktopTools::Impl::applyOptions()
{
    if(visits)visits->setEnabled(option("VisitEnabled",true).toBool());
    const int pixels = std::clamp(option("Height", 300).toInt(), 100, 4000) *
                       std::clamp(option("Scale", 100).toInt(), 50, 600) / 100;
    for (auto pet : pets)
    {
        if (!pet)
            continue;
        pet->setScaleReference(option("Height", 300).toInt(), option("Scale", 100).toInt());
        pet->setStayInFullScreen(option("StayInFullScreen", false).toBool());
        pet->setMotionBlur(option("MotionBlur", false).toBool());
        pet->setQuality(option("SelfShadow", true).toBool(), option("Msaa", 4).toInt());
        pet->setSupersampling(option("Ssaa", 2).toInt());
        pet->setPhysicsFilter(std::clamp(option("PhysicsFilter", 3).toInt(), 0, 3));
        pet->setPhysicsQuality(std::clamp(option("PhysicsFps", 60).toInt(), 30, 240),
                               std::clamp(option("PhysicsIterations", 10).toInt(), 1, 100));
        pet->setDrawingOptions(
            option("LightAzimuth", 12).toInt(), option("LightElevation", 25).toInt(),
            option("MaxTextureSize", 1024).toInt(), option("EdgeScale", 1.).toFloat());
        pet->setPetOptions(pixels, option("Fps", 30).toInt(), option("Topmost", true).toBool(),
                           option("Physics", true).toBool(), option("Blink", true).toBool(),
                           option("Breath", true).toBool(), option("LookAtMouse", true).toBool(),
                           option("NoDoze", false).toBool());
        for (const auto &[action, key] :
             {std::pair{"petAutoWalk", "AutoBehavior"}, std::pair{"petAutoPerch", "WindowMode"}})
        {
            auto *item = pet->findChild<QAction *>(action);
            const QSignalBlocker block(item);
            item->setChecked(item->isEnabled() && !option("StayPut", false).toBool() &&
                             option(key, QString::fromLatin1(key) == "AutoBehavior").toBool());
        }
    }
}
void DesktopTools::Impl::updateTrays()
{
    for (int i = 0; i < pets.size(); ++i)
        if (pets[i])
            pets[i]->actionsMenu()->setTitle(QString("%1. %2").arg(i + 1).arg(
                QFileInfo(pets[i]->modelPath()).completeBaseName()));
    for (int i = 0; i < pets.size(); ++i)
    {
        if (!pets[i])
            continue;
        auto *tray = pets[i]->findChild<QSystemTrayIcon *>("petTray");
        auto *menu = pets[i]->actionsMenu();
        auto *context = tray->contextMenu();
        if (!context)
        {
            context = new QMenu(pets[i]);
            QObject::connect(context, &QMenu::aboutToShow, menu, &QMenu::aboutToShow);
            tray->setContextMenu(context);
        }
        context->clear();
        if (i == 0 && pets.size() > 1)
        {
            for (auto peer : pets)
                if (peer) context->addMenu(peer->actionsMenu());
        }
        else context->addActions(menu->actions());
        tray->setVisible(i == 0);
    }
}
void DesktopTools::bind(DesktopPet &pet, std::function<void()> addCharacter,
                        std::function<void()> removeCharacter,
                        std::function<void(const QString &)> announce, DesktopPet *replacing,
                        std::function<void(MikuMikuPerch::BondAction)> reward)
{
    const int previousSlot = replacing ? d->pets.indexOf(replacing) : -1;
    if (previousSlot >= 0)
        d->pets[previousSlot] = &pet;
    else
        d->pets << &pet;
    if (announce)
        d->announcers.insert(&pet, std::move(announce));
    if (reward)
        d->rewarders.insert(&pet, std::move(reward));
    connect(&pet, &QObject::destroyed, this, [this, ptr = &pet] {
        d->pets.removeAll(nullptr);
        d->announcers.remove(ptr);
        d->rewarders.remove(ptr);
        d->updateTrays();
    });
    auto *menu = pet.actionsMenu();
    auto *characters = menu->addMenu(tr("角色"));
    auto *add = characters->addAction(tr("添加角色…"), &pet, std::move(addCharacter));
    auto *remove = characters->addAction(tr("移除此角色"), &pet, std::move(removeCharacter));
    add->setObjectName("addDesktopCharacter");
    remove->setObjectName("removeDesktopCharacter");
    connect(characters, &QMenu::aboutToShow, this, [this, add, remove] {
        add->setEnabled(d->pets.size() < 6);
        remove->setEnabled(d->pets.size() > 1);
    });
    menu->addAction(tr("桌宠设置…"), this, [this] { d->showSettings(); })
        ->setObjectName("desktopSettings");
    menu->addAction(tr("计划、计时与专注…"), this, [this] { d->showPlanner(); })
        ->setObjectName("desktopPlanner");
    auto *timers = menu->addMenu(tr("计时器"));
    for (const int minutes : {3, 5, 10, 15, 25, 30, 60})
        timers->addAction(tr("%1 分钟").arg(minutes), this, [this, minutes] {
            MikuMikuPerch::PlanRequest request;
            request.kind = MikuMikuPerch::PlanRequest::Kind::Timer;
            request.seconds = minutes * 60;
            request.due = MikuMikuPerch::Now() + request.seconds;
            notify(d->plan(request));
        })->setObjectName(QString("timerPreset_%1").arg(minutes));
    timers->addSeparator();
    auto *stopTimers = timers->addAction(tr("停止全部计时器"), this, [this] {
        MikuMikuPerch::PlanRequest request;
        request.kind = MikuMikuPerch::PlanRequest::Kind::CancelTimers;
        notify(d->plan(request));
    });
    stopTimers->setObjectName("stopAllTimers");
    connect(timers, &QMenu::aboutToShow, this, [this, stopTimers] {
        stopTimers->setEnabled(std::any_of(d->planner.Alarms().begin(), d->planner.Alarms().end(),
                                         [](const auto &alarm) { return alarm.timerSeconds > 0; }));
    });
    auto *album = menu->addMenu(tr("相册"));
    auto *shot = album->addAction(tr("拍下这一刻"), this, [this] { capture(); });
    shot->setObjectName("captureMoment");
    if (d->pets.size() == 1 && !d->hotkey.set(d->option("AlbumHotkey", 1875).toInt()))
        QTimer::singleShot(0, this,
                           [this] { notify(tr("相册快捷键无法注册，可在桌宠设置中更改。")); });
    album->addAction(tr("打开相册文件夹"), this, [this] {
        QDir().mkpath(d->albumDir());
        QDesktopServices::openUrl(QUrl::fromLocalFile(d->albumDir()));
    });
    pet.scaleChanged = [this](int percent) {
        d->put("Scale", std::clamp(percent, 50, 600));
        d->applyOptions();
    };
    for (const auto &[action, key] :
         {std::pair{"petAutoWalk", "AutoBehavior"}, std::pair{"petAutoPerch", "WindowMode"}})
        connect(pet.findChild<QAction *>(action), &QAction::toggled, this,
                [this, key](bool checked) {
                    d->put(key, checked);
                    if (checked)
                        d->put("StayPut", false);
                    d->applyOptions();
                });
    d->applyOptions();
    d->updateTrays();
    const int slot = d->pets.indexOf(&pet) + 1;
    const auto group = slot == 1 ? QString("Mascot") : QString("Mascot%1").arg(slot);
    int x = d->settings.value(group + "/X", -1).toInt();
    if (x == -1 && slot > 1)
    {
        const QRect area = pet.screen()->availableGeometry();
        const int span = std::max(1, area.width() - pet.width());
        const int offset = (pet.width() * slot * 3 / 4) % span;
        x = area.left() + ((pet.x() - area.left() - offset + span) % span);
    }
    if (x != -1 &&
        QGuiApplication::screenAt(QPoint(x + pet.width() / 2, pet.y() + pet.height() / 2)))
        pet.move(x, pet.y());
}
void DesktopTools::notify(const QString &text)
{
    if (text.isEmpty())
        return;
    for (auto pet : d->pets)
    {
        if (!pet || !pet->visibleOnDesktop())
            continue;
        if (auto *tray = pet->findChild<QSystemTrayIcon *>();
            tray && QSystemTrayIcon::supportsMessages())
            tray->showMessage(tr("桌宠提醒"), text, QSystemTrayIcon::Information, 8000);
        const auto speaker = d->announcers.constFind(pet.data());
        if (speaker != d->announcers.cend())
            speaker.value()(text);
        else
            QToolTip::showText(pet->geometry().topRight(), text, pet, {}, 8000);
        break;
    }
}
bool DesktopTools::focusing() const
{
    return d->phaseEnd && !d->resting;
}
QString DesktopTools::handlePlannerRequest(const QString &text)
{
    return d->plan(
        MikuMikuPerch::ReadPlanRequest(text.toStdWString(), MikuMikuPerch::Now()));
}
void DesktopTools::capture(bool automatic, const QString &label)
{
    d->savePhoto(automatic, label);
}
} // namespace mmp::qtapp
