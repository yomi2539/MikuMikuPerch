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
#include <QWidget>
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
 void discoverPackage(const QString&packageDirectory){
  const auto directory=absolutePath(packageDirectory);
  if(seenPaths.contains(directory))return;
  seenPaths.insert(directory);
  PluginRecord record;
  record.path=directory;
  record.id=QFileInfo(directory).fileName();record.name=record.id;
  auto finish=[&]{QMutexLocker lock(&mutex);records.push_back(record);};
  QFile manifestFile(QDir(directory).filePath("plugin.json"));
  if(!manifestFile.open(QIODevice::ReadOnly)){record.error=QStringLiteral("Missing or unreadable plugin.json");finish();return;}
  QJsonParseError parseError;auto manifestDocument=QJsonDocument::fromJson(manifestFile.readAll(),&parseError);
  if(parseError.error!=QJsonParseError::NoError||!manifestDocument.isObject()){record.error=QStringLiteral("Invalid plugin.json: ")+parseError.errorString();finish();return;}
  const auto manifest=manifestDocument.object();
  const QDir package(directory);
  QStringList libraryPaths;
  if(manifest.contains("library")){
   const auto library=manifest.value("library").toString();
   const auto path=absolutePath(package.filePath(library));
   if(library.isEmpty()||QDir::isAbsolutePath(library)||!path.startsWith(directory+QDir::separator())||!QFileInfo(path).isFile()){
    record.error=QStringLiteral("Manifest library must name an existing file inside the package");finish();return;
   }
   libraryPaths.push_back(path);
  }else{
   for(const auto&file:package.entryInfoList(QDir::Files,QDir::Name))if(QLibrary::isLibrary(file.fileName()))libraryPaths.push_back(file.absoluteFilePath());
  }
  if(libraryPaths.size()!=1){record.error=QStringLiteral("Plugin package must contain one library or declare its library");finish();return;}
  record.path=absolutePath(libraryPaths.first());
  auto module=guiOwned(new Module(record.path));
  const auto outer=module->loader.metaData();const auto metadata=outer.value("MetaData").toObject();
  if(outer.isEmpty()||metadata.isEmpty()){record.error=QStringLiteral("Library has no Qt plugin metadata");finish();return;}
  record.id=metadata.value("id").toString();record.name=metadata.value("name").toString();record.version=metadata.value("version").toString();
  if(!validId(record.id)||record.name.trimmed().isEmpty()||record.version.trimmed().isEmpty()){
   record.error=QStringLiteral("Invalid plugin ID, name or version");finish();return;
  }
  record.enabled=enabled(record.id);
  if(outer.value("IID").toString()!=QString::fromLatin1(MMP_PLUGIN_IID)){
   record.error=QStringLiteral("Plugin interface IID does not match this host");finish();return;
  }
  if(!metadata.value("sdkApi").isDouble()||metadata.value("sdkApi").toDouble()!=SdkApi){
   record.error=QStringLiteral("Unsupported or missing SDK API version");finish();return;
  }
  QString providerError;const auto declared=declaredProviders(metadata,&providerError);
  if(!providerError.isEmpty()){record.error=providerError;finish();return;}
  for(const auto*key:{"id","name","version","sdkApi","providers","capabilities"}){
   if(manifest.value(key)!=metadata.value(key)){record.error=QStringLiteral("Manifest differs from embedded metadata: ")+QString::fromLatin1(key);finish();return;}
  }
  if(pluginIds.contains(record.id)){record.error=QStringLiteral("Duplicate plugin ID: ")+record.id;finish();return;}
  pluginIds.insert(record.id);
  module->pluginId=record.id;
  if(!record.enabled){finish();return;}
  for(const auto&id:declared){
   if(std::any_of(providers.begin(),providers.end(),[&](const auto&entry){return entry.info.id==id;})){
    record.error=QStringLiteral("Provider ID already registered: ")+id;finish();return;
   }
  }
  try{
   QObject*root=module->loader.instance();
   if(!root){record.error=module->loader.errorString();finish();return;}
   module->plugin=qobject_cast<Plugin*>(root);
   if(!module->plugin){record.error=QStringLiteral("Plugin root does not implement the SDK interface");finish();return;}
   PluginContext context;
   context.host=&host;context.pluginId=record.id;context.resourceDirectory=directory;
   context.applicationDirectory=absolutePath(host.applicationDirectory());
   context.configurationDirectory=QDir(absolutePath(host.configurationDirectory())).filePath("plugins/"+record.id);
   context.dataDirectory=QDir(absolutePath(host.dataDirectory())).filePath("plugins/"+record.id);
   if(!QDir().mkpath(context.configurationDirectory)||!QDir().mkpath(context.dataDirectory)){
    record.error=QStringLiteral("Cannot create scoped plugin directories");finish();return;
   }
   QString initializationError;
   if(!module->plugin->initialize(context,&initializationError)){
    record.error=initializationError.isEmpty()?QStringLiteral("Plugin initialization failed"):initializationError;finish();return;
   }
   auto offered=module->plugin->providers();std::vector<ProviderEntry>newProviders;QStringList actualIds;
   for(auto&provider:offered){
    if(!provider){record.error=QStringLiteral("Plugin returned a null provider");finish();return;}
    auto information=provider->info();
    if(!declared.contains(information.id)||actualIds.contains(information.id)){
     record.error=QStringLiteral("Registered providers differ from embedded metadata");finish();return;
    }
    actualIds.push_back(information.id);newProviders.push_back({module,std::move(provider),std::move(information)});
   }
   if(actualIds.size()!=declared.size()){record.error=QStringLiteral("Plugin did not register every declared provider");finish();return;}
   auto offeredCommands=module->plugin->commands();std::vector<CommandEntry>newCommands;QSet<QString>commandIds;
   for(auto&command:offeredCommands){
    if(!validId(command.id)||commandIds.contains(command.id)||command.label.trimmed().isEmpty()||!command.invoke){
     record.error=QStringLiteral("Plugin returned an invalid or duplicate command");finish();return;
    }
    commandIds.insert(command.id);QString qualified=record.id+"/"+command.id;newCommands.push_back({module,std::move(command),std::move(qualified)});
   }
   {QMutexLocker lock(&mutex);providers.insert(providers.end(),newProviders.begin(),newProviders.end());commands.insert(commands.end(),newCommands.begin(),newCommands.end());modules.push_back(module);}
   record.loaded=true;
  }catch(...){record.error=QStringLiteral("Plugin initialization failed: ")+exceptionMessage();}
  finish();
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
 for(const auto&path:directories){
  QDir directory(absolutePath(path));if(!directory.exists())continue;
  if(isPackage(directory)){impl_->discoverPackage(directory.absolutePath());continue;}
  for(const auto&package:directory.entryInfoList(QDir::Dirs|QDir::NoDotAndDotDot,QDir::Name)){
   const QDir candidate(package.absoluteFilePath());
   if(isPackage(candidate))impl_->discoverPackage(package.absoluteFilePath());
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
QList<QWidget*> PluginManager::settingsWidgets(QWidget*parent){
 std::vector<std::shared_ptr<Module>>snapshot;{QMutexLocker lock(&impl_->mutex);snapshot=impl_->modules;}
 QList<QWidget*>result;
 for(const auto&module:snapshot){
  try{
   auto*widget=module->plugin->settingsWidget(parent);if(!widget)continue;
   if(widget->parentWidget()!=parent)widget->setParent(parent);
   QObject::connect(widget,&QObject::destroyed,[lease=module]{});result.push_back(widget);
  }catch(...){impl_->host.notify(QStringLiteral("Plugin settings failed: ")+exceptionMessage());}
 }
 return result;
}
QWidget *PluginManager::settingsWidget(const QString &pluginId,QWidget *parent){
 std::vector<std::shared_ptr<Module>>snapshot;{QMutexLocker lock(&impl_->mutex);snapshot=impl_->modules;}
 for(const auto&module:snapshot){
  if(module->pluginId!=pluginId||!module->plugin)continue;
  try{
   auto*widget=module->plugin->settingsWidget(parent);
   if(widget&&widget->parentWidget()!=parent)widget->setParent(parent);
   return widget;
  }catch(...){impl_->host.notify(QStringLiteral("Plugin settings failed: ")+exceptionMessage());return nullptr;}
 }
 return nullptr;
}
namespace {
bool copyPluginTree(const QString&source,const QString&destination,QString*error){
 const QDir from(source),to(destination);
 if(!QDir().mkpath(destination)){if(error)*error=QStringLiteral("cannot create %1").arg(destination);return false;}
 for(const auto&info:from.entryInfoList(QDir::Dirs|QDir::Files|QDir::NoDotAndDotDot,QDir::Name)){
  const auto target=to.filePath(info.fileName());
  if(info.isDir()){
   if(!copyPluginTree(info.absoluteFilePath(),target,error))return false;
  }else if(!QFile::copy(info.absoluteFilePath(),target)){
   if(error)*error=QStringLiteral("cannot copy %1").arg(info.fileName());return false;
  }
 }
 return true;
}
}
bool PluginManager::installPlugin(const QString &source,QString *error){
 QString packageDir,name;
 QTemporaryDir unpacked;
 const QFileInfo info(source);
 if(!info.isFile()||!isPluginArchivePath(source)){
  if(error)*error=QStringLiteral("select a .zip/.tar/.tar.gz plugin archive");return false;
 }
 if(!unpacked.isValid()){if(error)*error=QStringLiteral("cannot create a temporary directory");return false;}
 if(!extractPluginArchive(source,unpacked.path(),error))return false;
 if(!QFileInfo::exists(QDir(unpacked.path()).filePath("plugin.json"))){
  if(error)*error=QStringLiteral("the archive root must contain plugin.json");return false;
 }
 packageDir=unpacked.path();
 name=info.baseName();
 if(name.toLower().endsWith(".tar"))name.chop(4);
 if(name.isEmpty()||name=="."||name==".."||name.contains('/')||name.contains('\\')){
  if(error)*error=QStringLiteral("invalid plugin folder name");return false;
 }
 QString root=QDir(impl_->host.dataDirectory()).filePath("plugins");
 QDir().mkpath(root);
 QString target=QDir(root).filePath(name);
 for(int suffix=1;QFileInfo::exists(target);++suffix)target=QDir(root).filePath(name+"-"+QString::number(suffix));
 if(!copyPluginTree(packageDir,target,error))return false;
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
