// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <mmp/sdk/Plugin.hpp>
#include <QObject>
#include <QList>
#include <QStringList>
#include <memory>
class QMenu;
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
 // Extracts a .zip/.tar/.tar.gz plugin archive into the user plugins/<id>
 // directory. Replacing an existing plugin leaves the running instance alone,
 // sets *restartRequired and takes effect on the next startup; a new plugin is
 // discovered immediately. The archive root must contain plugin.json.
 // Returns false with *error on failure.
 bool installPlugin(const QString &archivePath,QString *error=nullptr,bool *restartRequired=nullptr);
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
