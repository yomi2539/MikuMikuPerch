// SPDX-License-Identifier: GPL-3.0-only
#include "../../src/Calendar.hpp"
#include "../../src/Planner.hpp"
#include "DesktopPet.hpp"
#include "pmx/OriginalModel.hpp"
#include "services/CharacterData.hpp"
#include "services/DesktopTools.hpp"
#include "services/DesktopToolsPlatform.hpp"
#include "services/Updates.hpp"
#include "QtTestSupport.hpp"
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QLineEdit>
#include <QMenu>
#ifdef Q_OS_LINUX
#include <QDBusInterface>
#include <QDBusObjectPath>
#include <QDBusReply>
#endif
#include <QPushButton>
#include <QScopeGuard>
#include <QScreen>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextStream>
#include <QThread>
#include <QTimer>
#include <QUuid>
#include <cstdio>
#include <stdexcept>

namespace
{
void require(bool good, const char *description)
{
    if (!good)
        throw std::runtime_error(description);
}
template <typename T> T *child(QWidget &parent, const char *name)
{
    auto *object = parent.findChild<T *>(name);
    require(object, name);
    return object;
}
QDialog *dialog(const QString &title)
{
    for (auto *w : QApplication::topLevelWidgets())
        if (w->isVisible() && w->objectName() == title)
            return qobject_cast<QDialog *>(w);
    return nullptr;
}
} // namespace
int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    try
    {
        require(argc == 3, "usage: tools-test MODEL.pmx SHADERS");
        QTemporaryDir temp;
        require(temp.isValid(), "no temp dir");
        QStandardPaths::setTestModeEnabled(true);
        app.setOrganizationName("");
        app.setApplicationName("DesktopToolsTest" + QUuid::createUuid().toString(QUuid::Id128));
        QDir data(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation));
        QDir config(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation));
        const auto cleanup = qScopeGuard([&] {
            data.removeRecursively();
            config.removeRecursively();
        });
        require(data.mkpath(".") && config.mkpath("."), "cannot create test directories");
        QSettings initial(config.filePath("desktop.ini"), QSettings::IniFormat);
        const bool globalShortcut = qEnvironmentVariableIsSet("MMP_TEST_GLOBAL_SHORTCUT");
        initial.setValue("Mascot/AlbumHotkey", globalShortcut ? 0x77b : 0);
        initial.setValue("Mascot/AlbumFolder", temp.filePath("album"));
        initial.setValue("Mascot/ShutterSound", false);
        initial.setValue("Mascot/Language", "zh_CN");
        initial.sync();
        QFile old(data.filePath("planner.txt"));
        require(old.open(QFile::WriteOnly), "cannot write old planner data");
        old.write("todo\t2020-01-01\tfrom the original planner\t\t\n");
        old.close();
        const auto path = QString::fromLocal8Bit(argv[1]);
        auto model = std::shared_ptr<mmp::Character>(
            mmp::qtapp::openOriginalModel(path.toStdU16String()));
        mmp::qtapp::DesktopPet pet(model, QString::fromLocal8Bit(argv[2]).toStdU16String(),
                                     [] {}, std::make_unique<mmptest::Surfaces>());
        const QString screenshots = qEnvironmentVariable("MMP_TEST_RENDER_OPTIONS");
        if (!screenshots.isEmpty())
        {
            require(QDir().mkpath(screenshots), "cannot create image proof directory");
            mmp::qtapp::QtRenderer renderer(QString::fromLocal8Bit(argv[2]).toStdU16String());
            const auto modelState = model->CurrentState();
            auto light = model->Lighting();
            const auto shot = [&](const QString &name) {
                auto image = renderer.render(*modelState, light, {400, 500});
                require(image.save(QDir(screenshots).filePath(name + ".png")),
                        "cannot write rendering proof");
                return image;
            };
            const auto changes = [](const QImage &a, const QImage &b) {
                int n = 0;
                for (int y = 0; y < a.height(); ++y)
                    for (int x = 0; x < a.width(); ++x)
                        if (a.pixel(x, y) != b.pixel(x, y))
                            ++n;
                return n;
            };
            renderer.setQuality(false, 1);
            const auto base = shot("1x-no-shadow");
            require(base == shot("repeat"), "pose or material changed between identical renders");
            renderer.setQuality(false, 4);
            const auto msaa = shot("4x-no-shadow");
            renderer.setQuality(true, 4);
            const auto shaded = shot("4x-shadow");
            renderer.setMaterialOptions(0, 0);
            const auto outlined = shot("no-outline");
            renderer.setMaterialOptions(32, 0);
            const auto limited = shot("textures-32");
            light.direction = {-.9f, .2f, .1f};
            const auto relit = shot("changed-light");
            std::printf("render pixel differences: 4x MSAA %d, self-shadow %d, outlines %d, "
                        "texture cap %d, light %d\n",
                        changes(base, msaa), changes(msaa, shaded), changes(shaded, outlined),
                        changes(outlined, limited), changes(limited, relit));
            require(base != msaa && msaa != shaded && shaded != outlined && outlined != limited &&
                        limited != relit,
                    "render option did not affect PMX pixels");
        }
        mmp::qtapp::DesktopTools tools;
        mmp::qtapp::Updates updates;
        tools.bindUpdates(updates);
        int added = 0;
        tools.bind(pet, [&] { ++added; }, [] {});
        pet.show();
        QEventLoop wait;
        QTimer::singleShot(100, &wait, &QEventLoop::quit);
        wait.exec();
        if (qEnvironmentVariable("MMP_TEST_DESKTOP_ACTION") != "timers")
        {
            child<QAction>(pet, "petAutoWalk")->setChecked(false);
            child<QAction>(pet, "petAutoPerch")->setChecked(false);
            for (const auto &[action, sign] : {std::pair{"walkPetLeft", -1}, std::pair{"walkPetRight", 1}})
            {
                const int before = pet.confirmedGeometry().x();
                child<QAction>(pet, action)->trigger();
                QElapsedTimer travel;
                travel.start();
                while ((pet.confirmedGeometry().x() - before) * sign < 4 && travel.elapsed() < 2500)
                {
                    QApplication::processEvents();
                    QThread::msleep(3);
                }
                require((pet.confirmedGeometry().x() - before) * sign >= 4,
                        "directional walk menu moved the pet in the wrong direction");
                pet.stand();
            }
        }
        child<QAction>(pet, "addDesktopCharacter")->trigger();
        require(added == 1, "add character action");
        tools.saveCharacters({path, path});
        require(tools.savedCharacters().size() == 2, "model list save");
        require(
            tools.handlePlannerRequest("show my to-do list").contains("from the original planner"),
            "legacy TSV data not read");
        child<QAction>(pet, "desktopPlanner")->trigger();
        auto *planner = dialog("desktopPlannerDialog");
        require(planner, "Qt planner did not open");
        auto *task = child<QLineEdit>(*planner, "newTodo");
        task->setText("finish testing");
        QMetaObject::invokeMethod(task, "returnPressed");
        MikuMikuPerch::Planner reload;
        reload.Load();
        require(reload.Todos().size() == 2, "to-do not saved");
        child<QPushButton>(*planner, "startCountdown")->click();
        reload.Load();
        require(reload.Alarms().size() == 1 && reload.Alarms()[0].timerSeconds == 300,
                "timer not saved");
        child<QPushButton>(*planner, "startCountdown")->click();
        for (auto *button : planner->findChildren<QPushButton *>())
            if (button->text() == QStringLiteral("添加提醒")) button->click();
        reload.Load();
        require(reload.Alarms().size() == 3, "two timers and a reminder were not saved");
        child<QAction>(pet, "timerPreset_3")->trigger();
        child<QAction>(pet, "timerPreset_60")->trigger();
        reload.Load();
        require(reload.Alarms().size() == 5 &&
                    std::any_of(reload.Alarms().begin(), reload.Alarms().end(),
                                [](const auto &alarm) { return alarm.timerSeconds == 180; }) &&
                    std::any_of(reload.Alarms().begin(), reload.Alarms().end(),
                                [](const auto &alarm) { return alarm.timerSeconds == 3600; }),
                "quick timer menus did not create the selected countdown durations");
        child<QAction>(pet, "stopAllTimers")->trigger();
        reload.Load();
        require(reload.Alarms().size() == 1 && reload.Alarms()[0].timerSeconds == 0,
                "stop-all menu did not remove timers while preserving the reminder");
        require(!tools.handlePlannerRequest("start focus mode").isEmpty() && tools.focusing(),
                "focus start");
        tools.handlePlannerRequest("stop focus mode");
        require(!tools.focusing(), "focus stop");
        planner->close();
        child<QAction>(pet, "desktopSettings")->trigger();
        auto *settings = dialog("desktopSettingsDialog");
        require(settings, "Qt settings did not open");
        child<QSpinBox>(*settings, "settingHeight")->setValue(350);
        child<QLineEdit>(*settings, "settingToonFolder")->setText(temp.path());
        child<QCheckBox>(*settings, "settingUpdateCheck")->setChecked(false);
        auto *locale = child<QComboBox>(*settings, "settingLanguage");
        locale->setCurrentIndex(locale->findData("en"));
        settings->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
        require(pet.height() == 350, "settings not applied to pet");
        require(child<QAction>(pet, "walkPet")->text() == "Take a walk",
                "English not applied to existing pet menu");
        initial.sync();
        require(initial.value("Mascot/Language").toString() == "en",
                "language choice was not saved");
        require(initial.value("Mascot/ToonFolder").toString() == temp.path(), "shared toon folder not saved");
        require(!updates.automaticChecks(), "update setting not applied to live service");
        mmp::qtapp::setDesktopLanguage("ja");
        require(child<QAction>(pet, "walkPet")->text() == QStringLiteral("少し歩く"),
                "Japanese not applied to existing pet menu");
        mmp::qtapp::setDesktopLanguage("zh_CN");
        require(child<QAction>(pet, "walkPet")->text() == QStringLiteral("走一走"),
                "Chinese menu not restored");
        const std::pair<const char *, const char *> pluginTranslations[] = {
            {"Plugins", "插件"},
            {"Enable or disable plugins for the next application startup. Right-click an entry to remove the plugin.", "插件将在下次启动应用时启用或停用。右键点击条目可移除插件。"},
            {"Drop a plugin package anywhere in this window to import it.", "将插件包拖到此窗口任意位置即可导入。"},
            {"Release to import the plugin package.", "释放以导入插件包。"},
            {"Enabled", "启用"}, {"Name", "名称"}, {"Version", "版本"}, {"Path", "路径"},
            {"Status", "状态"}, {"Error", "错误"},
            {"Import plugin…", "导入插件…"}, {"Remove plugin", "移除插件"},
            {"Loaded", "已加载"}, {"Unavailable", "不可用"}, {"Not loaded", "未加载"},
            {"Disabled", "已禁用"},
            {"Plugin replaced. Restart MikuMikuPerch for the new version to take effect.", "插件已替换。重启 MikuMikuPerch 后新版本生效。"}};
        for (const auto &[source, translated] : pluginTranslations)
            require(QCoreApplication::translate("PluginSettingsWindow", source) == translated,
                    "plugin page lacks Chinese translation");
#ifdef Q_OS_LINUX
        if (qEnvironmentVariableIsSet("MMP_TEST_AUTOSTART"))
        {
            const auto saved = QStandardPaths::isTestModeEnabled();
            QStandardPaths::setTestModeEnabled(false);
            const auto oldConfig = qgetenv("XDG_CONFIG_HOME");
            qputenv("XDG_CONFIG_HOME", temp.path().toUtf8());
            const auto restore = qScopeGuard([&] {
                if (oldConfig.isNull())
                    qunsetenv("XDG_CONFIG_HOME");
                else
                    qputenv("XDG_CONFIG_HOME", oldConfig);
                QStandardPaths::setTestModeEnabled(saved);
            });
            auto toggleLogin = [&](bool enabled) {
                QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
                child<QAction>(pet, "desktopSettings")->trigger();
                auto *form = dialog("desktopSettingsDialog");
                require(form, "settings dialog not opened");
                child<QCheckBox>(*form, "startAtLogin")->setChecked(enabled);
                form->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
            };
            toggleLogin(true);
            require(mmp::qtapp::registeredAtLogin(), "XDG login entry not enabled");
            QFile entry(temp.filePath("autostart/MikuMikuPerch.desktop"));
            require(entry.open(QFile::ReadOnly) &&
                        entry.readAll().contains(QCoreApplication::applicationFilePath().toUtf8()),
                    "XDG login entry does not launch current program");
            toggleLogin(false);
            require(!QFileInfo::exists(entry.fileName()), "XDG login entry not removed");
        }
#endif
        if (globalShortcut)
        {
#ifdef Q_OS_LINUX
            QDBusInterface service("org.kde.kglobalaccel", "/kglobalaccel", "org.kde.KGlobalAccel");
            const QDBusReply<QDBusObjectPath> path =
                service.call("getComponent", "MikuMikuPerch");
            require(path.isValid() && !path.value().path().isEmpty(),
                    "global shortcut not registered");
            QDBusInterface component("org.kde.kglobalaccel", path.value().path(),
                                     "org.kde.kglobalaccel.Component");
            const QDBusReply<void> result = component.call("invokeShortcut", "albumCapture");
            require(result.isValid(), "global shortcut invocation failed");
#endif
            QElapsedTimer limit;
            limit.start();
            while (limit.elapsed() < 3000 && !QFileInfo::exists(temp.filePath("album/album.txt")))
            {
                QApplication::processEvents();
                QThread::msleep(5);
            }
        }
        else
            tools.capture();
        QDir manual(temp.filePath("album/manual"));
        require(manual.entryList({"*.png"}).size() == 2, "missing clean or annotated PNG");
        require(QFileInfo(temp.filePath("album/album.txt")).size() > 0, "album index not written");
        const auto now = QDateTime::currentDateTimeUtc();
        const auto date = now.toString("yyyyMMdd'T'hhmmss'Z'");
        auto ics =
            QString("BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\nUID:test\r\nDTSTART:%1\r\nSUMMARY:"
                    "Recurrence\r\nRRULE:FREQ=DAILY;COUNT=3\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n")
                .arg(date)
                .toStdString();
        require(MikuMikuPerch::ReadCalendar(ics, now.toSecsSinceEpoch() - 60,
                                                   now.addDays(4).toSecsSinceEpoch())
                        .size() == 3,
                "calendar recurrence");
        require(
            !MikuMikuPerch::CheckCalendarAddress(L"https://example.com/calendar/ical/a.ics")
                 .empty(),
            "calendar host validation");
        std::puts("Qt desktop tools passed: characters, persisted settings, original planner data, "
                  "timer, to-do, focus, album pair, calendar recurrence");
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
