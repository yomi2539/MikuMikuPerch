// SPDX-License-Identifier: GPL-3.0-only
#include "GraphicsDevice.hpp"
#include <QApplication>
#include <algorithm>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QMessageBox>
#include <QSettings>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <QUrl>

namespace mmp::qtapp {
namespace {
QSettings preferences()
{
    return QSettings(QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)).filePath("desktop.ini"),QSettings::IniFormat);
}
}
void selectLinuxRenderDevice()
{
#ifdef Q_OS_LINUX
    if(!qEnvironmentVariableIsSet("DRI_PRIME")){
        const auto device=preferences().value("Graphics/Device").toByteArray();
        if(!device.isEmpty())qputenv("DRI_PRIME",device);
    }
#endif
}
void showGraphicsDevice(QWidget &parent)
{
    QDialog dialog(&parent);dialog.setWindowTitle(QObject::tr("图形设备"));
    auto *layout=new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(QObject::tr("当前 OpenGL 设备：%1").arg(qApp->property("perchGraphicsDevice").toString())));
    auto *devices=new QComboBox(&dialog);devices->setObjectName("graphicsDeviceChoice");
    devices->addItem(QObject::tr("系统默认"),QString());
#ifdef Q_OS_LINUX
    const QDir drm("/sys/class/drm");
    for(const auto &entry:drm.entryList({"card*"},QDir::Dirs|QDir::NoDotAndDotDot)){
        if(entry.contains('-'))continue;
        QFile uevent(drm.filePath(entry+"/device/uevent"));if(!uevent.open(QIODevice::ReadOnly))continue;
        QString pci,device;
        for(const auto &line:uevent.readAll().split('\n')){
            if(line.startsWith("PCI_SLOT_NAME="))pci=QString::fromLatin1(line.mid(14));
            if(line.startsWith("PCI_ID="))device=QString::fromLatin1(line.mid(7));
        }
        if(!pci.isEmpty()){
            auto value=pci;value.replace(':','_').replace('.','_');
            devices->addItem(QString("%1 / %2 (%3)").arg(entry,device,pci),"pci-"+value);
        }
    }
#elif defined(Q_OS_WIN)
    devices->addItem(QObject::tr("由 Windows 选择节能 GPU"),"1");
    devices->addItem(QObject::tr("由 Windows 选择高性能 GPU"),"2");
#endif
    layout->addWidget(devices);auto settings=preferences();
    devices->setCurrentIndex(std::max(0,devices->findData(settings.value("Graphics/Device",QString()).toString())));
    layout->addWidget(new QLabel(QObject::tr("设备选择在下次启动时生效。"),&dialog));
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
    layout->addWidget(buttons);QObject::connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    QObject::connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    if(dialog.exec()!=QDialog::Accepted)return;
    const auto choice=devices->currentData().toString();
#ifdef Q_OS_WIN
    QSettings policy("HKEY_CURRENT_USER\\Software\\Microsoft\\DirectX\\UserGpuPreferences",QSettings::NativeFormat);
    const auto exe=QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
    QStringList flags=policy.value(exe).toString().split(';',Qt::SkipEmptyParts);
    flags.erase(std::remove_if(flags.begin(),flags.end(),[](const QString &f){return f.startsWith("GpuPreference=");}),flags.end());
    if(!choice.isEmpty())flags.append("GpuPreference="+choice);
    if(flags.isEmpty())policy.remove(exe);else policy.setValue(exe,flags.join(';')+';');
    policy.sync();
    if(policy.status()!=QSettings::NoError){QMessageBox::warning(&parent,dialog.windowTitle(),QObject::tr("无法保存 Windows 图形首选项。"));return;}
#endif
    settings.setValue("Graphics/Device",choice);settings.sync();
    if(settings.status()!=QSettings::NoError)QMessageBox::warning(&parent,dialog.windowTitle(),QObject::tr("无法保存图形设备设置。"));
}
void showProjectReleases(QWidget &parent)
{
    if(!QDesktopServices::openUrl(QUrl("https://github.com/yomi2539/MikuMikuPerch/releases")))
        QMessageBox::information(&parent,QObject::tr("版本与更新"),"https://github.com/yomi2539/MikuMikuPerch/releases");
}
}
