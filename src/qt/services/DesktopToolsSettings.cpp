// SPDX-License-Identifier: GPL-3.0-only
#include "DesktopToolsPlatform.hpp"
#include "DesktopTools_p.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>

namespace mmp::qtapp
{
void DesktopTools::Impl::showSettings()
{
    if (settingsWindow)
    {
        settingsWindow->showNormal();
        settingsWindow->raise();
        settingsWindow->activateWindow();
        return;
    }
    auto *dialog = new QDialog;
    settingsWindow = dialog;
    dialog->setObjectName("desktopSettingsDialog");
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QObject::tr("桌宠设置"));
    auto *layout = new QVBoxLayout(dialog);
    auto *tabs = new QTabWidget;
    layout->addWidget(tabs);
    auto tab = [tabs](const QString &name) {
        auto *page = new QWidget;
        tabs->addTab(page, name);
        return new QFormLayout(page);
    };
    using Values = QList<std::pair<QString, std::function<QVariant()>>>;
    Values values;
    auto number = [this, &values](QFormLayout *form, const char *key, const QString &label,
                                  int fallback, int lo, int hi) {
        auto *spin = new QSpinBox;
        spin->setRange(lo, hi);
        spin->setValue(option(key, fallback).toInt());
        spin->setObjectName(QString("setting") + key);
        form->addRow(label, spin);
        values.push_back({key, [spin] { return spin->value(); }});
    };
    auto toggle = [this, &values](QFormLayout *form, const char *key, const QString &label,
                                  bool fallback) {
        auto *box = new QCheckBox(label);
        box->setChecked(option(key, fallback).toBool());
        box->setObjectName(QString("setting") + key);
        form->addRow(box);
        values.push_back({key, [box] { return box->isChecked(); }});
    };
    auto *appearance = tab(QObject::tr("显示"));
    auto *language = new QComboBox;
    language->setObjectName("settingLanguage");
    language->addItem(QObject::tr("跟随系统"), "");
    language->addItem("简体中文", "zh_CN");
    language->addItem("日本語", "ja");
    language->addItem("English", "en");
    language->setCurrentIndex(std::max(0, language->findData(option("Language").toString())));
    appearance->addRow(QObject::tr("界面语言"), language);
    auto *login = new QCheckBox(QObject::tr("登录时启动"));
    login->setObjectName("startAtLogin");
    login->setChecked(registeredAtLogin());
    appearance->addRow(login);
    number(appearance, "Height", QObject::tr("基础高度（像素）"), 300, 100, 4000);
    number(appearance, "Scale", QObject::tr("显示比例（%）"), 100, 50, 600);
    number(appearance, "Fps", QObject::tr("每秒帧数"), 30, 5, 120);
    number(appearance, "LightAzimuth", QObject::tr("MMD 灯光方位（度）"), 12, -180, 180);
    number(appearance, "LightElevation", QObject::tr("MMD 灯光仰角（度）"), 25, 5, 90);
    number(appearance, "MaxTextureSize", QObject::tr("最大纹理尺寸（0 保留原图）"), 1024, 0, 16384);
    auto *edge = new QDoubleSpinBox;
    edge->setRange(0., 10.);
    edge->setSingleStep(.1);
    edge->setValue(option("EdgeScale", 1.).toDouble());
    appearance->addRow(QObject::tr("轮廓线倍率"), edge);
    values.push_back({"EdgeScale", [edge] { return edge->value(); }});
    toggle(appearance, "StayInFullScreen", QObject::tr("其他应用全屏时仍显示桌宠"), false);
    toggle(appearance, "VisitEnabled", QObject::tr("启用访问（同一网络中互访和联机游戏）"), true);
    toggle(appearance, "Topmost", QObject::tr("总在最前"), true);
    toggle(appearance, "MotionBlur", QObject::tr("动作模糊"), false);
    toggle(appearance, "SelfShadow", QObject::tr("MMD 自阴影"), true);
    auto *msaa = new QComboBox;
    for (int level : {1, 2, 4, 8})
        msaa->addItem(level == 1 ? QObject::tr("禁用") : QString("%1×").arg(level), level);
    const int selected = msaa->findData(option("Msaa", 4).toInt());
    msaa->setCurrentIndex(selected < 0 ? 2 : selected);
    msaa->setObjectName("settingMsaa");
    appearance->addRow(QObject::tr("多重采样抗锯齿"), msaa);
    values.push_back({"Msaa", [msaa] { return msaa->currentData(); }});
    auto *ssaa = new QComboBox;
    for (int level : {1, 2, 3, 4})
        ssaa->addItem(level == 1 ? QObject::tr("禁用") : QString("%1×").arg(level), level);
    const int ssaaSelected = ssaa->findData(option("Ssaa", 2).toInt());
    ssaa->setCurrentIndex(ssaaSelected);
    ssaa->setObjectName("settingSsaa");
    appearance->addRow(QObject::tr("超采样（SSAA）"), ssaa);
    values.push_back({"Ssaa", [ssaa] { return ssaa->currentData(); }});
    auto *toonFolder = new QLineEdit(option("ToonFolder", option("ToonDir")).toString());
    toonFolder->setObjectName("settingToonFolder");
    toonFolder->setPlaceholderText(QObject::tr("默认使用模型所在目录"));
    auto *toonRow = new QHBoxLayout;
    toonRow->addWidget(toonFolder);
    auto *toonBrowse = new QPushButton(QObject::tr("浏览…"));
    toonBrowse->setObjectName("browseToonFolder");
    toonRow->addWidget(toonBrowse);
    appearance->addRow(QObject::tr("共享 Toon 纹理目录"), toonRow);
    QObject::connect(toonBrowse, &QPushButton::clicked, dialog, [dialog, toonFolder] {
        const auto path = QFileDialog::getExistingDirectory(dialog, QObject::tr("选择共享 Toon 纹理目录"), toonFolder->text());
        if (!path.isEmpty()) toonFolder->setText(path);
    });
    appearance->addRow(new QLabel(QObject::tr("共享 Toon 目录在下次载入模型时生效。")));
    values.push_back({"ToonFolder", [toonFolder] { return toonFolder->text().trimmed(); }});
    auto *motion = tab(QObject::tr("动作与物理"));
    auto *filter = new QComboBox;
    filter->setObjectName("settingPhysicsFilter");
    filter->addItem(QObject::tr("禁用"), 0);
    filter->addItem(QObject::tr("弱"), 1);
    filter->addItem(QObject::tr("中等"), 2);
    filter->addItem(QObject::tr("强"), 3);
    filter->setCurrentIndex(std::clamp(option("PhysicsFilter", 3).toInt(), 0, 3));
    motion->addRow(QObject::tr("MMD 物理抖动过滤"), filter);
    values.push_back({"PhysicsFilter", [filter] { return filter->currentData(); }});
    number(motion, "PhysicsFps", QObject::tr("MMD 物理帧率"), 60, 30, 240);
    number(motion, "PhysicsIterations", QObject::tr("MMD 物理求解迭代"), 10, 1, 100);
    toggle(motion, "Physics", QObject::tr("头发与衣物物理"), true);
    toggle(motion, "Blink", QObject::tr("眨眼"), true);
    toggle(motion, "Breath", QObject::tr("呼吸"), true);
    toggle(motion, "LookAtMouse", QObject::tr("视线跟随鼠标"), true);
    toggle(motion, "AutoBehavior", QObject::tr("自动散步"), true);
    toggle(motion, "WindowMode", QObject::tr("自动跟随活动窗口"), false);
    toggle(motion, "NoDoze", QObject::tr("闲置时保持清醒"), false);
    toggle(motion, "StayPut", QObject::tr("停在原处"), false);
    auto *secretary = tab(QObject::tr("秘书与日历"));
    number(secretary, "FocusMinutes", QObject::tr("每轮专注（分钟）"), 25, 1, 240);
    number(secretary, "FocusBreakMinutes", QObject::tr("轮间休息（分钟）"), 5, 1, 120);
    number(secretary, "RestMinutes", QObject::tr("活动提醒间隔（分钟，0 关闭）"), 60, 0, 600);
    toggle(secretary, "MorningSummary", QObject::tr("早间计划摘要"), true);
    auto *address = new QLineEdit(calendarAddress);
    address->setEchoMode(QLineEdit::Password);
    address->setClearButtonEnabled(true);
    address->setObjectName("calendarSecret");
    secretary->addRow(QObject::tr("Google 日历私密 iCal 地址"), address);
    number(secretary, "CalendarLeadMinutes", QObject::tr("日历提前提醒（分钟，0 关闭）"), 10, 0,
           120);
    auto *album = tab(QObject::tr("相册"));
    auto *key = new QKeySequenceEdit(albumShortcut(option("AlbumHotkey", 1875).toInt()));
    album->addRow(QObject::tr("全局拍照快捷键"), key);
    toggle(album, "ShutterSound", QObject::tr("快门声音"), true);
    auto *folder = new QLineEdit(option("AlbumFolder").toString());
    folder->setObjectName("albumFolder");
    folder->setPlaceholderText(albumDir());
    auto *row = new QHBoxLayout;
    row->addWidget(folder);
    auto *browse = new QPushButton(QObject::tr("浏览…"));
    row->addWidget(browse);
    album->addRow(QObject::tr("照片保存目录"), row);
    QObject::connect(browse, &QPushButton::clicked, dialog, [dialog, folder] {
        const auto path =
            QFileDialog::getExistingDirectory(dialog, QObject::tr("选择相册目录"), folder->text());
        if (!path.isEmpty())
            folder->setText(path);
    });
    auto *updatePage = tab(QObject::tr("更新"));
    toggle(updatePage, "UpdateCheck", QObject::tr("启动后及每天检查新版本"), true);
    auto *checkUpdates = new QPushButton(QObject::tr("立即检查"));
    checkUpdates->setObjectName("settingCheckUpdatesNow");
    checkUpdates->setEnabled(updates);
    updatePage->addRow(checkUpdates);
    QObject::connect(checkUpdates, &QPushButton::clicked, dialog, [this, dialog] {
        if (updates) { updates->showDialog(dialog); updates->checkNow(); }
    });
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    QObject::connect(
        buttons, &QDialogButtonBox::accepted, dialog,
        [this, values, folder, address, key, dialog, language, login] {
            auto fail = [dialog](const QString &error) {
                QMessageBox::warning(dialog, QObject::tr("桌宠设置"), error);
            };
            const auto url = address->text().trimmed();
            const auto sharedToon = dialog->findChild<QLineEdit *>("settingToonFolder")->text().trimmed();
            if (!sharedToon.isEmpty() && !QFileInfo(sharedToon).isDir())
            {
                fail(QObject::tr("共享 Toon 纹理目录不存在。"));
                return;
            }
            if (!url.isEmpty())
            {
                const auto problem = MikuMikuPerch::CheckCalendarAddress(url.toStdWString());
                if (!problem.empty())
                {
                    fail(QString::fromStdWString(problem));
                    return;
                }
            }
            const int shortcut = encodeAlbumShortcut(key->keySequence());
            if (shortcut < 0)
            {
                fail(QObject::tr("请选择由字母、数字或功能键组成的一组快捷键。"));
                return;
            }
            if (!hotkey.set(shortcut))
            {
                hotkey.set(option("AlbumHotkey", 1875).toInt());
                fail(QObject::tr("快捷键已被占用或桌面环境不支持。"));
                return;
            }
            put("AlbumHotkey", shortcut);
            if (folder->text().trimmed() != option("AlbumFolder").toString())
            {
                const auto error = setAlbumDir(folder->text().trimmed());
                if (!error.isEmpty())
                {
                    fail(error);
                    return;
                }
            }
            if (url != calendarAddress)
            {
                const auto stored = MikuMikuPerch::ProtectText(url.toStdWString());
                if (!url.isEmpty() && stored.empty())
                {
                    fail(QObject::tr("无法将日历地址保存到系统密钥库。"));
                    return;
                }
                put("CalendarAddress", QString::fromStdWString(stored));
                calendarAddress = url;
                if (fetching)
                {
                    auto reply = fetching;
                    fetching.clear();
                    reply->abort();
                }
                nextRefresh = {};
                events.clear();
                announced.clear();
                calendarStatus.clear();
            }
            if (const auto error = registerAtLogin(login->isChecked()); !error.isEmpty())
            {
                fail(error);
                return;
            }
            put("Language", language->currentData().toString());
            for (const auto &[key, value] : values)
                put(key, value());
            settings.sync();
            if (settings.status() != QSettings::NoError)
            {
                fail(QObject::tr("无法写入设置文件。"));
                return;
            }
            nextRest = QDateTime::currentDateTime().addSecs(option("RestMinutes", 60).toInt() * 60);
            applyOptions();
            if (updates) updates->setAutomaticChecks(option("UpdateCheck", true).toBool());
            refreshPlanner();
            setDesktopLanguage(language->currentData().toString());
            dialog->accept();
        });
    dialog->show();
}
} // namespace mmp::qtapp
