// SPDX-License-Identifier: GPL-3.0-only
#include "PluginManager.hpp"
#include "PluginArchive.hpp"
#include <QAction>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLibrary>
#include <QMenu>
#include <QMutex>
#include <QMutexLocker>
#include <QPluginLoader>
#include <QRegularExpression>
#include <QSettings>
#include <QTemporaryDir>
#include <QThread>
#include <algorithm>
#include <exception>
#include <stdexcept>
namespace mmp::plugins {
using namespace mmp::sdk;
namespace {
// Destruction may be initiated by a worker. Keep both the avatar's shared
// handle and plugin root until their destruction actually runs on GUI.
template<class T> std::shared_ptr<T> guiOwned(T*value){
 return std::shared_ptr<T>(value,[](T*pointer){
  auto*application=QCoreApplication::instance();
  if(application&&QThread::currentThread()!=application->thread())
   QMetaObject::invokeMethod(application,[pointer]{delete pointer;},Qt::QueuedConnection);
  else delete pointer;
 });
}
struct Module {
 explicit Module(const QString&path):loader(path){loader.setLoadHints(loader.loadHints()|QLibrary::PreventUnloadHint);}
 QPluginLoader loader;
 Plugin*plugin=nullptr;
 QString pluginId;
};
struct ProviderEntry {
 std::shared_ptr<Module>module;
 std::shared_ptr<AvatarProvider>provider;
 ProviderInfo info;
};
struct CommandEntry {
 std::shared_ptr<Module>module;
 PluginCommand command;
 QString qualifiedId;
};
struct AvatarLease {std::shared_ptr<Module>module;AvatarRef avatar;};
AvatarRef leasedAvatar(AvatarRef avatar,const std::shared_ptr<Module>&module){
 if(!avatar||!module)return avatar;
 auto holder=guiOwned(new AvatarLease{module,std::move(avatar)});
 return AvatarRef(holder,holder->avatar.get());
}
QString exceptionMessage(){
 try{throw;}catch(const std::exception&exception){return QString::fromUtf8(exception.what());}catch(...){return QStringLiteral("Unknown plugin exception");}
}
bool validId(const QString&id){
 static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9_.-]*$"));
 return pattern.match(id).hasMatch();
}
QStringList declaredProviders(const QJsonObject&metadata,QString*error){
 QStringList result;
 if(!metadata.value("providers").isArray()){*error=QStringLiteral("Plugin metadata must declare a providers array");return result;}
 for(const auto&value:metadata.value("providers").toArray()){
  const QString id=value.toString();
  if(!value.isString()||!validId(id)||result.contains(id)){*error=QStringLiteral("Invalid or duplicate provider ID in metadata");return {};}
  result.push_back(id);
 }
 return result;
}
QStringList declaredDependencies(const QJsonObject&metadata,const QString&source,QString*error){
 QStringList result;
 if(!metadata.contains("dependencies"))return result;
 if(!metadata.value("dependencies").isArray()){*error=source+QStringLiteral(" dependencies must be declared as an array");return {};}
 for(const auto&value:metadata.value("dependencies").toArray()){
  const QString id=value.toString();
  if(!value.isString()||!validId(id)||result.contains(id)){*error=QStringLiteral("Invalid or duplicate dependency ID in ")+source;return {};}
  result.push_back(id);
 }
 return result;
}
bool matches(const QStringList&patterns,const QUrl&source){
 for(const auto&pattern:patterns){
  QRegularExpression expression(QRegularExpression::wildcardToRegularExpression(pattern),QRegularExpression::CaseInsensitiveOption);
  if(expression.match(source.fileName()).hasMatch())return true;
 }
 return false;
}
bool commandEnabled(const PluginCommand&command,const AvatarRef&avatar){
 if(command.perAvatar&&!avatar)return false;
 try{return !command.enabled||command.enabled(avatar);}catch(...){return false;}
}
bool runCommand(const PluginCommand&command,const AvatarRef&avatar,HostServices&host){
 if(!command.invoke||!commandEnabled(command,avatar))return false;
 try{command.invoke(avatar);return true;}
 catch(...){host.notify(QStringLiteral("Plugin command failed: ")+exceptionMessage());return false;}
}
QString absolutePath(const QString&path){QFileInfo information(path);auto canonical=information.canonicalFilePath();return canonical.isEmpty()?information.absoluteFilePath():canonical;}
}
struct PendingPackage {
 QString directory;
 PluginRecord record;
 QStringList dependencies,declaredProviders;
 std::shared_ptr<Module>module;
 int recordIndex=-1;
};
struct PluginManager::Impl {
 explicit Impl(HostServices&services):host(services),settingsPath(QDir(absolutePath(services.configurationDirectory())).filePath("plugins.ini")){}
 HostServices&host;
 QString settingsPath;
 mutable QMutex mutex;
 QList<PluginRecord>records;
 std::vector<ProviderEntry>providers;
 std::vector<CommandEntry>commands;
 std::vector<std::shared_ptr<Module>>modules;
 QSet<QString>seenPaths,pluginIds;
 bool enabled(const QString&id)const{QSettings settings(settingsPath,QSettings::IniFormat);return settings.value("plugins/"+id+"/enabled",true).toBool();}
 void updateRecord(int index,const PluginRecord&record){
  QMutexLocker lock(&mutex);if(index>=0&&index<records.size())records[index]=record;
 }
 bool recordFor(const QString&id,PluginRecord*result){
  QMutexLocker lock(&mutex);
  for(const auto&record:records)if(record.id==id){if(result)*result=record;return true;}
  return false;
 }
 std::unique_ptr<PendingPackage>inspectPackage(const QString&packageDirectory){
  const auto directory=absolutePath(packageDirectory);
  if(seenPaths.contains(directory))return {};
  seenPaths.insert(directory);
  auto item=std::make_unique<PendingPackage>();
  item->directory=directory;
  item->record.path=directory;
  item->record.id=QFileInfo(directory).fileName();item->record.name=item->record.id;
  auto reject=[&](const QString&message){item->record.error=message;return std::move(item);};
  QFile manifestFile(QDir(directory).filePath("plugin.json"));
  if(!manifestFile.open(QIODevice::ReadOnly))return reject(QStringLiteral("Missing or unreadable plugin.json"));
  QJsonParseError parseError;auto manifestDocument=QJsonDocument::fromJson(manifestFile.readAll(),&parseError);
  if(parseError.error!=QJsonParseError::NoError||!manifestDocument.isObject())return reject(QStringLiteral("Invalid plugin.json: ")+parseError.errorString());
  const auto manifest=manifestDocument.object();
  const QDir package(directory);
  QStringList libraryPaths;
  if(manifest.contains("library")){
   const auto library=manifest.value("library").toString();
   const auto path=absolutePath(package.filePath(library));
   if(library.isEmpty()||QDir::isAbsolutePath(library)||!path.startsWith(directory+QDir::separator())||!QFileInfo(path).isFile())
    return reject(QStringLiteral("Manifest library must name an existing file inside the package"));
   libraryPaths.push_back(path);
  }else{
   for(const auto&file:package.entryInfoList(QDir::Files,QDir::Name))if(QLibrary::isLibrary(file.fileName()))libraryPaths.push_back(file.absoluteFilePath());
  }
  if(libraryPaths.size()!=1)return reject(QStringLiteral("Plugin package must contain one library or declare its library"));
  item->record.path=absolutePath(libraryPaths.first());
  item->module=guiOwned(new Module(item->record.path));
  const auto outer=item->module->loader.metaData();const auto metadata=outer.value("MetaData").toObject();
  if(outer.isEmpty()||metadata.isEmpty())return reject(QStringLiteral("Library has no Qt plugin metadata"));
  auto&record=item->record;
  record.id=metadata.value("id").toString();record.name=metadata.value("name").toString();record.version=metadata.value("version").toString();
  if(!validId(record.id)||record.name.trimmed().isEmpty()||record.version.trimmed().isEmpty())
   return reject(QStringLiteral("Invalid plugin ID, name or version"));
  record.enabled=enabled(record.id);
  if(outer.value("IID").toString()!=QString::fromLatin1(MMP_PLUGIN_IID))
   return reject(QStringLiteral("Plugin interface IID does not match this host"));
  if(!metadata.value("sdkApi").isDouble()||metadata.value("sdkApi").toDouble()!=SdkApi)
   return reject(QStringLiteral("Unsupported or missing SDK API version"));
  QString providerError;item->declaredProviders=declaredProviders(metadata,&providerError);
  if(!providerError.isEmpty())return reject(providerError);
  QString manifestDependencyError,metadataDependencyError;
  const auto manifestDependencies=declaredDependencies(manifest,QStringLiteral("manifest"),&manifestDependencyError);
  if(!manifestDependencyError.isEmpty())return reject(manifestDependencyError);
  item->dependencies=declaredDependencies(metadata,QStringLiteral("metadata"),&metadataDependencyError);
  if(!metadataDependencyError.isEmpty())return reject(metadataDependencyError);
  for(const auto*key:{"id","name","version","sdkApi","providers","capabilities"}){
   if(manifest.value(key)!=metadata.value(key))return reject(QStringLiteral("Manifest differs from embedded metadata: ")+QString::fromLatin1(key));
  }
  if(manifestDependencies!=item->dependencies||manifest.contains("dependencies")!=metadata.contains("dependencies"))
   return reject(QStringLiteral("Manifest differs from embedded metadata: dependencies"));
  if(item->dependencies.contains(record.id))return reject(QStringLiteral("Plugin cannot depend on itself: ")+record.id);
  if(pluginIds.contains(record.id))return reject(QStringLiteral("Duplicate plugin ID: ")+record.id);
  pluginIds.insert(record.id);
  item->module->pluginId=record.id;
  return item;
 }
 bool loadPackage(PendingPackage&item){
  auto&record=item.record;
  for(const auto&id:item.declaredProviders){
   if(std::any_of(providers.begin(),providers.end(),[&](const auto&entry){return entry.info.id==id;})){
    record.error=QStringLiteral("Provider ID already registered: ")+id;updateRecord(item.recordIndex,record);return false;
   }
  }
  try{
   QObject*root=item.module->loader.instance();
   if(!root){record.error=item.module->loader.errorString();updateRecord(item.recordIndex,record);return false;}
   item.module->plugin=qobject_cast<Plugin*>(root);
   if(!item.module->plugin){record.error=QStringLiteral("Plugin root does not implement the SDK interface");updateRecord(item.recordIndex,record);return false;}
   PluginContext context;
   context.host=&host;context.pluginId=record.id;context.resourceDirectory=item.directory;
   context.applicationDirectory=absolutePath(host.applicationDirectory());
   context.configurationDirectory=QDir(absolutePath(host.configurationDirectory())).filePath("plugins/"+record.id);
   context.dataDirectory=QDir(absolutePath(host.dataDirectory())).filePath("plugins/"+record.id);
   if(!QDir().mkpath(context.configurationDirectory)||!QDir().mkpath(context.dataDirectory)){
    record.error=QStringLiteral("Cannot create scoped plugin directories");updateRecord(item.recordIndex,record);return false;
   }
   QString initializationError;
   if(!item.module->plugin->initialize(context,&initializationError)){
    record.error=initializationError.isEmpty()?QStringLiteral("Plugin initialization failed"):initializationError;updateRecord(item.recordIndex,record);return false;
   }
   auto offered=item.module->plugin->providers();std::vector<ProviderEntry>newProviders;QStringList actualIds;
   for(auto&provider:offered){
    if(!provider){record.error=QStringLiteral("Plugin returned a null provider");updateRecord(item.recordIndex,record);return false;}
    auto information=provider->info();
    if(!item.declaredProviders.contains(information.id)||actualIds.contains(information.id)){
     record.error=QStringLiteral("Registered providers differ from embedded metadata");updateRecord(item.recordIndex,record);return false;
    }
    actualIds.push_back(information.id);newProviders.push_back({item.module,std::move(provider),std::move(information)});
   }
   if(actualIds.size()!=item.declaredProviders.size()){
    record.error=QStringLiteral("Plugin did not register every declared provider");updateRecord(item.recordIndex,record);return false;
   }
   auto offeredCommands=item.module->plugin->commands();std::vector<CommandEntry>newCommands;QSet<QString>commandIds;
   for(auto&command:offeredCommands){
    if(!validId(command.id)||commandIds.contains(command.id)||command.label.trimmed().isEmpty()||!command.invoke){
     record.error=QStringLiteral("Plugin returned an invalid or duplicate command");updateRecord(item.recordIndex,record);return false;
    }
    commandIds.insert(command.id);QString qualified=record.id+"/"+command.id;newCommands.push_back({item.module,std::move(command),std::move(qualified)});
   }
   {QMutexLocker lock(&mutex);providers.insert(providers.end(),newProviders.begin(),newProviders.end());commands.insert(commands.end(),newCommands.begin(),newCommands.end());modules.push_back(item.module);}
   record.loaded=true;updateRecord(item.recordIndex,record);return true;
  }catch(...){record.error=QStringLiteral("Plugin initialization failed: ")+exceptionMessage();updateRecord(item.recordIndex,record);return false;}
 }
};
PluginManager::PluginManager(HostServices&host,QObject*parent):QObject(parent),impl_(std::make_unique<Impl>(host)){}
PluginManager::~PluginManager()=default;
void PluginManager::registerBuiltin(std::shared_ptr<AvatarProvider>provider){
 if(!provider)throw std::invalid_argument("builtin provider cannot be null");
 auto information=provider->info();if(!validId(information.id))throw std::invalid_argument("invalid builtin provider ID");
 QMutexLocker lock(&impl_->mutex);
 if(std::any_of(impl_->providers.begin(),impl_->providers.end(),[&](const auto&entry){return entry.info.id==information.id;}))throw std::invalid_argument("duplicate provider ID");
 impl_->providers.push_back({{},std::move(provider),std::move(information)});
}
void PluginManager::discover(const QStringList&directories){
 auto isPackage=[](const QDir&directory){
  if(QFileInfo::exists(directory.filePath("plugin.json")))return true;
  for(const auto&file:directory.entryList(QDir::Files))if(QLibrary::isLibrary(file))return true;
  return false;
 };
 QStringList packageDirectories;QSet<QString>queued;
 auto queuePackage=[&](const QString&path){
  const auto directory=absolutePath(path);
  if(impl_->seenPaths.contains(directory)||queued.contains(directory))return;
  queued.insert(directory);packageDirectories.push_back(directory);
 };
 for(const auto&path:directories){
  QDir directory(absolutePath(path));if(!directory.exists())continue;
  if(isPackage(directory)){queuePackage(directory.absolutePath());continue;}
  for(const auto&package:directory.entryInfoList(QDir::Dirs|QDir::NoDotAndDotDot,QDir::Name)){
   const QDir candidate(package.absoluteFilePath());
   if(isPackage(candidate))queuePackage(package.absoluteFilePath());
  }
 }
 std::vector<std::unique_ptr<PendingPackage>>pending;
 for(const auto&directory:packageDirectories)if(auto item=impl_->inspectPackage(directory))pending.push_back(std::move(item));
 {
  QMutexLocker lock(&impl_->mutex);
  for(auto&item:pending){item->recordIndex=impl_->records.size();impl_->records.push_back(item->record);}
 }
 std::vector<PendingPackage*>remaining;
 for(auto&item:pending)if(item->record.enabled&&item->record.error.isEmpty()&&item->module)remaining.push_back(item.get());
 while(!remaining.empty()){
  bool progressed=false;
  for(auto it=remaining.begin();it!=remaining.end();){
   auto&item=**it;bool waits=false;QString dependencyError;
   for(const auto&dependency:item.dependencies){
    PluginRecord dependencyRecord;
    if(impl_->recordFor(dependency,&dependencyRecord)&&dependencyRecord.loaded)continue;
    const auto waiting=std::find_if(remaining.begin(),remaining.end(),[&](const PendingPackage*candidate){
     return candidate!=&item&&candidate->record.id==dependency;
    });
    if(waiting!=remaining.end()){waits=true;continue;}
    if(!impl_->recordFor(dependency,&dependencyRecord))
     dependencyError=QStringLiteral("Missing required plugin dependency: ")+dependency;
    else if(!dependencyRecord.enabled)
     dependencyError=QStringLiteral("Required plugin dependency is disabled: ")+dependency;
    else if(!dependencyRecord.error.isEmpty())
     dependencyError=QStringLiteral("Required plugin dependency failed to load: ")+dependency;
    else
     dependencyError=QStringLiteral("Required plugin dependency is not loaded: ")+dependency;
    break;
   }
   if(!dependencyError.isEmpty()){
    item.record.error=dependencyError;impl_->updateRecord(item.recordIndex,item.record);
    it=remaining.erase(it);progressed=true;
   }else if(!waits){
    impl_->loadPackage(item);
    it=remaining.erase(it);progressed=true;
   }else ++it;
  }
  if(!progressed){
   QStringList ids;for(auto*item:remaining)ids.push_back(item->record.id);
   const auto message=QStringLiteral("Circular plugin dependency: ")+ids.join(QStringLiteral(", "));
   for(auto*item:remaining){item->record.error=message;impl_->updateRecord(item->recordIndex,item->record);}
   break;
  }
 }
 Q_EMIT recordsChanged();
}
QList<PluginRecord> PluginManager::records()const{QMutexLocker lock(&impl_->mutex);return impl_->records;}
QString PluginManager::fileFilters()const{
 std::vector<ProviderEntry>snapshot;{QMutexLocker lock(&impl_->mutex);snapshot=impl_->providers;}
 QStringList filters,patterns;
 for(const auto&entry:snapshot){
  if(entry.info.filePatterns.isEmpty())continue;
  auto name=entry.info.name;name.replace(";;"," ");
  filters.push_back(name+" ("+entry.info.filePatterns.join(' ')+")");
  for(const auto&pattern:entry.info.filePatterns)if(!patterns.contains(pattern))patterns.push_back(pattern);
 }
 if(!patterns.isEmpty())filters.prepend(tr("All supported avatars")+" ("+patterns.join(' ')+")");
 filters.push_back(tr("All files")+" (*)");return filters.join(";;");
}
AvatarRef PluginManager::load(const QUrl&source,Cancel cancelled,QString*error,QString providerId){
 if(error)error->clear();
 auto fail=[&](const QString&message)->AvatarRef{if(error)*error=message;return {};};
 std::vector<ProviderEntry>snapshot;{QMutexLocker lock(&impl_->mutex);snapshot=impl_->providers;}
 try{
  if(cancelled&&cancelled())return fail(QStringLiteral("Avatar load cancelled"));
  auto found=std::find_if(snapshot.begin(),snapshot.end(),[&](const auto&entry){return providerId.isEmpty()?matches(entry.info.filePatterns,source):entry.info.id==providerId;});
  if(found==snapshot.end())return fail(providerId.isEmpty()?QStringLiteral("No provider supports this source"):QStringLiteral("Unknown avatar provider: ")+providerId);
  QString loadError;auto avatar=found->provider->load(source,cancelled,&loadError);
  if(cancelled&&cancelled())return fail(QStringLiteral("Avatar load cancelled"));
  if(!avatar)return fail(loadError.isEmpty()?QStringLiteral("Avatar provider returned no avatar"):loadError);
  return leasedAvatar(std::move(avatar),found->module);
 }catch(...){return fail(QStringLiteral("Avatar load failed: ")+exceptionMessage());}
}
void PluginManager::populateMenu(QMenu&menu,AvatarRef avatar){
 std::vector<CommandEntry>snapshot;{QMutexLocker lock(&impl_->mutex);snapshot=impl_->commands;}
 for(const auto&entry:snapshot){
  if(entry.command.perAvatar&&!avatar)continue;
  auto*action=new QAction(entry.command.label,&menu);action->setData(entry.qualifiedId);action->setEnabled(commandEnabled(entry.command,avatar));
  auto*host=&impl_->host;
  QObject::connect(action,&QAction::triggered,action,[entry,avatar,host]{runCommand(entry.command,avatar,*host);});
  menu.addAction(action);
 }
}
bool PluginManager::invoke(QString qualifiedCommand,AvatarRef avatar){
 std::vector<CommandEntry>snapshot;{QMutexLocker lock(&impl_->mutex);snapshot=impl_->commands;}
 auto entry=std::find_if(snapshot.begin(),snapshot.end(),[&](const auto&candidate){return candidate.qualifiedId==qualifiedCommand;});
 return entry!=snapshot.end()&&runCommand(entry->command,avatar,impl_->host);
}
void PluginManager::setEnabled(QString pluginId,bool enabled){
 if(!validId(pluginId))return;
 QDir().mkpath(QFileInfo(impl_->settingsPath).absolutePath());
 QSettings settings(impl_->settingsPath,QSettings::IniFormat);settings.setValue("plugins/"+pluginId+"/enabled",enabled);settings.sync();
 {QMutexLocker lock(&impl_->mutex);for(auto&record:impl_->records)if(record.id==pluginId)record.enabled=enabled;}
 Q_EMIT recordsChanged();
}
namespace {
bool copyPluginTree(const QString&source,const QString&destination,QString*error,bool overwrite=false){
 const QDir from(source),to(destination);
 if(!QDir().mkpath(destination)){if(error)*error=QStringLiteral("cannot create %1").arg(destination);return false;}
 for(const auto&info:from.entryInfoList(QDir::Dirs|QDir::Files|QDir::NoDotAndDotDot,QDir::Name)){
  const auto target=to.filePath(info.fileName());
  if(info.isDir()){
   if(!copyPluginTree(info.absoluteFilePath(),target,error,overwrite))return false;
  }else{
   const QFileInfo existing(target);
   if(existing.exists()&&(existing.isDir()||!overwrite||!QFile::remove(target))){
    if(error)*error=QStringLiteral("cannot copy %1").arg(info.fileName());return false;
   }
   if(!QFile::copy(info.absoluteFilePath(),target)){
    if(error)*error=QStringLiteral("cannot copy %1").arg(info.fileName());return false;
   }
  }
 }
 return true;
}
bool readPluginId(const QString&directory,QString*id,QString*error){
 QFile manifest(QDir(directory).filePath("plugin.json"));
 if(!manifest.open(QIODevice::ReadOnly)){
  if(error)*error=QStringLiteral("the archive root must contain plugin.json");return false;
 }
 QJsonParseError parseError;
 const auto document=QJsonDocument::fromJson(manifest.readAll(),&parseError);
 if(parseError.error!=QJsonParseError::NoError||!document.isObject()){
  if(error)*error=QStringLiteral("invalid plugin.json: ")+parseError.errorString();return false;
 }
 const auto value=document.object().value("id").toString();
 if(!validId(value)){
  if(error)*error=QStringLiteral("invalid plugin ID in plugin.json");return false;
 }
 if(id)*id=value;
 return true;
}
}
bool PluginManager::installPlugin(const QString &source,QString *error,bool *restartRequired){
 if(restartRequired)*restartRequired=false;
 QTemporaryDir unpacked;
 const QFileInfo info(source);
 if(!info.isFile()||!isPluginArchivePath(source)){
  if(error)*error=QStringLiteral("select a .zip/.tar/.tar.gz plugin archive");return false;
 }
 if(!unpacked.isValid()){if(error)*error=QStringLiteral("cannot create a temporary directory");return false;}
 if(!extractPluginArchive(source,unpacked.path(),error))return false;
 QString pluginId;
 if(!readPluginId(unpacked.path(),&pluginId,error))return false;
 const QString root=QDir(impl_->host.dataDirectory()).filePath("plugins");
 if(!QDir().mkpath(root)){if(error)*error=QStringLiteral("cannot create the plugin directory");return false;}
 const QString target=QDir(root).filePath(pluginId);
 const bool targetIsPackage=QFileInfo::exists(QDir(target).filePath("plugin.json"));
 PluginRecord previous;
 const bool replacing=impl_->recordFor(pluginId,&previous)||targetIsPackage;
 QTemporaryDir staging(QDir(root).filePath(".mmp-install-XXXXXX"));
 if(!staging.isValid()){if(error)*error=QStringLiteral("cannot create a temporary directory");return false;}
 if(!copyPluginTree(unpacked.path(),staging.path(),error))return false;
 QTemporaryDir backup(QDir(root).filePath(".mmp-backup-XXXXXX"));
 QString backupPath;
 if(targetIsPackage){
  if(!backup.isValid()){if(error)*error=QStringLiteral("cannot create a temporary directory");return false;}
  backupPath=QDir(backup.path()).filePath(pluginId);
  if(!QDir().rename(target,backupPath)){
   if(error)*error=QStringLiteral("cannot replace plugin package %1").arg(target);return false;
  }
 }
 bool installed=false;
 if(QFileInfo::exists(target)){
  installed=copyPluginTree(staging.path(),target,error,true);
 }else{
  installed=QDir().rename(staging.path(),target);
  if(!installed&&error)*error=QStringLiteral("cannot install plugin package %1").arg(target);
 }
 if(!installed){
  if(!backupPath.isEmpty())QDir().rename(backupPath,target);
  return false;
 }
 if(replacing){
  if(restartRequired)*restartRequired=true;
  return true;
 }
 discover({root});
 return true;
}
bool PluginManager::removePlugin(const QString &pluginId,QString *error){
 PluginRecord target;std::shared_ptr<Module> module;
 {QMutexLocker lock(&impl_->mutex);
  for(const auto&record:impl_->records)if(record.id==pluginId)target=record;
  if(target.id.isEmpty()){if(error)*error=QStringLiteral("unknown plugin");return false;}
  for(const auto&entry:impl_->modules)if(entry->pluginId==pluginId){module=entry;break;}
 }
 QDir package(QFileInfo(target.path).absolutePath());
 while(!QFileInfo::exists(package.filePath("plugin.json"))){
  if(!package.cdUp()||package.path()==package.rootPath()){if(error)*error=QStringLiteral("cannot locate the plugin package");return false;}
 }
 const auto packagePath=package.absolutePath();
 if(!package.removeRecursively()){if(error)*error=QStringLiteral("cannot delete the plugin files");return false;}
 QDir(QDir(impl_->host.configurationDirectory()).filePath("plugins/"+pluginId)).removeRecursively();
 QDir(QDir(impl_->host.dataDirectory()).filePath("plugins/"+pluginId)).removeRecursively();
 {QMutexLocker lock(&impl_->mutex);
  impl_->records.erase(std::remove_if(impl_->records.begin(),impl_->records.end(),[&](const auto&record){return record.id==pluginId;}),impl_->records.end());
  impl_->providers.erase(std::remove_if(impl_->providers.begin(),impl_->providers.end(),[&](const auto&entry){return entry.module==module;}),impl_->providers.end());
  impl_->commands.erase(std::remove_if(impl_->commands.begin(),impl_->commands.end(),[&](const auto&entry){return entry.module==module;}),impl_->commands.end());
  if(module)impl_->modules.erase(std::remove(impl_->modules.begin(),impl_->modules.end(),module),impl_->modules.end());
  impl_->pluginIds.remove(pluginId);
  impl_->seenPaths.remove(packagePath);
 }
 QSettings(impl_->settingsPath,QSettings::IniFormat).remove("plugins/"+pluginId+"/enabled");
 Q_EMIT recordsChanged();
 return true;
}
}
