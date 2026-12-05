// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <mmp/sdk/Plugin.hpp>
#include <QObject>
#include <QList>
#include <QStringList>
#include <memory>
class QMenu;
class QWidget;
namespace mmp::plugins {
struct PluginRecord {
 QString id,name,version,path,error;
 bool enabled=true,loaded=false;
};
// Discovery and command/UI methods run on the GUI thread. load() is CPU-only
// and may run concurrently; a copied provider entry retains its plugin root.
class PluginManager final : public QObject {
 Q_OBJECT
 public:
 explicit PluginManager(mmp::sdk::HostServices&,QObject*parent=nullptr);
 ~PluginManager() override;
 void registerBuiltin(std::shared_ptr<mmp::sdk::AvatarProvider>);
 void discover(const QStringList&directories);
 QList<PluginRecord> records()const;
 QString fileFilters()const;
 mmp::sdk::AvatarRef load(const QUrl&,mmp::sdk::Cancel,QString*error,QString providerId={});
 void populateMenu(QMenu&,mmp::sdk::AvatarRef avatar={});
 bool invoke(QString qualifiedCommand,mmp::sdk::AvatarRef avatar={});
 // Changes apply to discovery in the next manager/startup, without unloading.
 void setEnabled(QString pluginId,bool);
 // Returned widgets belong to parent and retain their plugin root.
 QList<QWidget*> settingsWidgets(QWidget*parent);
 QWidget *settingsWidget(const QString &pluginId,QWidget *parent);
 // Extracts a .zip/.tar/.tar.gz plugin archive into the user plugins
 // directory and discovers it immediately. The archive root must contain
 // plugin.json. Returns false with *error on failure.
 bool installPlugin(const QString &archivePath,QString *error=nullptr);
 // Deletes the plugin package and its scoped directories, then unregisters
 // its providers and commands. Already loaded avatars keep their leases.
 bool removePlugin(const QString &pluginId,QString *error=nullptr);
 Q_SIGNALS:
 void recordsChanged();
 private:
 struct Impl;
 std::unique_ptr<Impl> impl_;
};
}
