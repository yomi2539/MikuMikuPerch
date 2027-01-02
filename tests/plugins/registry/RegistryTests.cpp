// SPDX-License-Identifier: GPL-3.0-only
#include "plugin/PluginManager.hpp"
#include "plugin/PluginSettingsWindow.hpp"
#include <mmp/sdk/Plugin.hpp>
#include <QApplication>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QDir>
#include <QFile>
#include <QMimeData>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMenu>
#include <QSettings>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QUrl>
#include <future>
#include <cstring>
#include <zlib.h>
using namespace mmp::sdk;
using namespace mmp::plugins;
namespace {
void tarAppend(QByteArray &archive, const QString &name, const QByteArray &data)
{
 QByteArray header(512, '\0');
 auto field=[&](int offset,int length,const QByteArray &value){
  const auto copy=qMin(length-1,value.size());memcpy(header.data()+offset,value.constData(),copy);};
 QByteArray base=name.toUtf8();base.truncate(100);field(0,100,base);
 field(100,8,"0000644\0");field(108,8,"0000000\0");field(116,8,"0000000\0");
 auto octal=[&](quint64 value,int width){
  QByteArray digits=QByteArray::number(value,8);
  if(digits.size()>width)digits=digits.right(width);
  return QByteArray(width-digits.size(),'0')+digits;};
 field(124,12,octal(data.size(),11)+'\0');
 field(136,12,octal(0,11)+'\0');
 header[156]='0';field(257,6,"ustar\0");field(263,2,"00");
 memset(header.data()+148,' ',8);
 int sum=0;for(int i=0;i<512;++i)sum+=quint8(header.at(i));
 field(148,8,octal(sum,6)+'\0'+' ');
 archive+=header;archive+=data;
 archive+=QByteArray((512-data.size()%512)%512,'\0');
}
QByteArray tarArchive(const QString &folder)
{
 QByteArray archive;
 for(const auto &info:QDir(folder).entryInfoList(QDir::Files|QDir::NoDotAndDotDot))
  tarAppend(archive,info.fileName(),[&]{QFile f(info.absoluteFilePath());f.open(QIODevice::ReadOnly);return f.readAll();}());
 archive+=QByteArray(1024,'\0');
 return archive;
}
QByteArray gzipData(const QByteArray &input)
{
 z_stream stream{};deflateInit2(&stream,9,8,15+16,8,Z_DEFAULT_STRATEGY);
 QByteArray output;char buffer[1<<15];
 stream.next_in=reinterpret_cast<Bytef*>(const_cast<char*>(input.constData()));stream.avail_in=quint32(input.size());
 int status=Z_OK;while(status==Z_OK){stream.next_out=reinterpret_cast<Bytef*>(buffer);stream.avail_out=sizeof(buffer);
  status=deflate(&stream,Z_FINISH);output.append(buffer,sizeof(buffer)-stream.avail_out);}
 deflateEnd(&stream);return output;
}
void writeFile(const QString &path,const QByteArray &data){QFile f(path);if(!f.open(QIODevice::WriteOnly))qFatal("write failed");f.write(data);}
class TestHost final : public HostServices {
 public:
 explicit TestHost(QString root):root(std::move(root)){}
 void openSource(const QUrl&,const QString&)override{}
 void notify(const QString&message)override{notifications.push_back(message);}
 AvatarRef avatar(const QString&)const override{return {};}
 bool validateFrame(const QString&,const AvatarRef&candidate,QString*error)override{auto frame=candidate->render({QSize(80,100)});if(error)*error=frame.error;return !frame.image.isNull();}
 QString applicationDirectory()const override{return root+"/app";}
 QString dataDirectory()const override{return root+"/data";}
 QString configurationDirectory()const override{return root+"/config";}
 QString root;QStringList notifications;
};
class BuiltinProvider final : public AvatarProvider {
 public:
 ProviderInfo info()const override{return {"builtin.pmx","Native PMX",{"*.pmx"}};}
 AvatarRef load(const QUrl&,const Cancel&,QString*error)override{if(error)*error="builtin provider reached";return {};}
};
QString package(const QString&root,const QString&target,const QString&folder,QJsonObject overrides={}){
 const auto destination=root+"/"+folder;QDir().mkpath(destination);
 QDir libraries(QString::fromUtf8(FIXTURE_LIBRARY_DIR));const auto names=libraries.entryList({"*"+target+"*"},QDir::Files);if(names.size()!=1)qFatal("Missing fixture library");
 if(!QFile::copy(libraries.filePath(names.first()),destination+"/"+names.first()))qFatal("Cannot copy fixture library");
 QFile source(QString::fromUtf8(FIXTURE_METADATA_DIR)+"/"+target+"/FixtureMetadata.json");if(!source.open(QIODevice::ReadOnly))qFatal("Cannot read fixture metadata");
 auto metadata=QJsonDocument::fromJson(source.readAll()).object();for(auto it=overrides.begin();it!=overrides.end();++it)metadata[it.key()]=it.value();
 QFile manifest(destination+"/plugin.json");if(!manifest.open(QIODevice::WriteOnly))qFatal("Cannot write manifest");manifest.write(QJsonDocument(metadata).toJson());return destination;
}
PluginRecord record(const PluginManager&manager,const QString&id){for(const auto&entry:manager.records())if(entry.id==id)return entry;return {};}
}
class RegistryTests final : public QObject {
 Q_OBJECT
 private Q_SLOTS:
 void softwarePluginLoadsWithoutSkeleton(){
  QTemporaryDir temporary;TestHost host(temporary.path());package(temporary.path()+"/plugins","software_plugin","fixture.good");
  PluginManager manager(host);manager.registerBuiltin(std::make_shared<BuiltinProvider>());manager.discover({temporary.path()+"/plugins"});
  QVERIFY2(record(manager,"fixture.good").loaded,qPrintable(record(manager,"fixture.good").error));QVERIFY(manager.fileFilters().contains("*.soft2d"));QVERIFY(manager.fileFilters().contains("*.pmx"));
  QString error="stale";auto avatar=manager.load(QUrl::fromLocalFile(temporary.path()+"/character.soft2d"),{},&error);QVERIFY2(avatar,qPrintable(error));QVERIFY(error.isEmpty());QVERIFY(!avatar->humanoid());QVERIFY(!avatar->motion());
  auto frame=avatar->render({QSize(80,100)});QCOMPARE(frame.image.size(),QSize(80,100));QCOMPARE(frame.image.pixelColor(0,0).alpha(),0);QCOMPARE(frame.anchors["head"],QPointF(.5,.25));QCOMPARE(frame.anchors["ground"],QPointF(.5,.75));QVERIFY(frame.inputRegion.contains(QPoint(40,50)));QVERIFY(!frame.inputRegion.contains(QPoint(0,0)));
  AvatarInput input;input.mouth[0]=1;avatar->advance(.1,input);QCOMPARE(avatar->render({QSize(80,100)}).revision,quint64(1));
 }
 void pluginDependenciesLoadBeforeDependents(){
  QTemporaryDir temporary;TestHost host(temporary.path());const auto directory=temporary.path()+"/plugins";
  package(directory,"dependent_plugin","a_dependent");package(directory,"base_dependency_plugin","z_dependency");
  PluginManager manager(host);manager.discover({directory});
  const auto dependency=record(manager,"fixture.dependency"),dependent=record(manager,"fixture.dependent");
  QVERIFY2(dependency.loaded,qPrintable(dependency.error));QVERIFY2(dependent.loaded,qPrintable(dependent.error));
  QVERIFY(QFileInfo::exists(host.dataDirectory()+"/plugins/fixture.dependency/initialized"));
  QVERIFY(QFileInfo::exists(host.dataDirectory()+"/plugins/fixture.dependent/initialized"));
  QVERIFY(manager.fileFilters().contains("*.soft2d"));
 }
 void unresolvedDependenciesAreReportedWithoutLoadingDependents(){
  QTemporaryDir temporary;TestHost host(temporary.path());const auto directory=temporary.path()+"/plugins";
  package(directory,"missing_dependency_plugin","missing_dependency");
  package(directory,"failed_dependency_plugin","failed_dependent");
  package(directory,"init_failure_plugin","failed_base");
  package(directory,"cycle_a_plugin","cycle_a");
  package(directory,"cycle_b_plugin","cycle_b");
  package(directory,"base_dependency_plugin","disabled_dependency");
  package(directory,"dependent_plugin","disabled_dependent");
  PluginManager manager(host);manager.setEnabled("fixture.dependency",false);manager.discover({directory});
  const auto disabledDependency=record(manager,"fixture.dependency");
  QVERIFY(!disabledDependency.enabled);QVERIFY(!disabledDependency.loaded);QVERIFY(disabledDependency.error.isEmpty());
  const auto missing=record(manager,"fixture.missing-dependency");
  QVERIFY(!missing.loaded);QVERIFY(missing.error.contains("fixture.absent"));
  const auto failed=record(manager,"fixture.failed-dependency"),failedBase=record(manager,"fixture.initfail");
  QVERIFY(!failedBase.loaded);QVERIFY(!failedBase.error.isEmpty());
  QVERIFY(!failed.loaded);QVERIFY(failed.error.contains("fixture.initfail"));
  const auto disabledDependent=record(manager,"fixture.dependent");
  QVERIFY(!disabledDependent.loaded);QVERIFY(disabledDependent.error.contains("fixture.dependency"));
  for(const auto&id:{"fixture.missing-dependency","fixture.failed-dependency","fixture.dependent","fixture.cycle-a","fixture.cycle-b"}){
   const auto entry=record(manager,id);QVERIFY2(!entry.loaded,qPrintable(id));QVERIFY2(!entry.error.isEmpty(),qPrintable(id));
   QVERIFY(!QFileInfo::exists(host.dataDirectory()+"/plugins/"+id+"/initialized"));
  }
  QVERIFY(record(manager,"fixture.cycle-a").error.contains("Circular"));
  QVERIFY(record(manager,"fixture.cycle-b").error.contains("Circular"));
 }
 void dependencyManifestAndMetadataMustMatch(){
  QTemporaryDir temporary;TestHost host(temporary.path());const auto directory=temporary.path()+"/plugins";
  package(directory,"dependent_plugin","mismatch",{{"dependencies",QJsonArray{"fixture.other"}}});
  PluginManager manager(host);manager.discover({directory});
  QCOMPARE(manager.records().size(),1);
  QVERIFY(!manager.records().first().loaded);
  QVERIFY(manager.records().first().error.contains("dependencies"));
 }
 void rejectsInvalidPluginsWithoutLosingBuiltin(){
  QTemporaryDir temporary;TestHost host(temporary.path());const auto directory=temporary.path()+"/plugins";
  package(directory,"wrong_api_plugin","fixture.wrong-api");package(directory,"provider_conflict_plugin","fixture.conflict");package(directory,"init_failure_plugin","fixture.initfail");package(directory,"init_exception_plugin","fixture.throw");package(directory,"missing_resource_plugin","fixture.resources");package(directory,"provider_mismatch_plugin","fixture.mismatch");
  PluginManager manager(host);manager.registerBuiltin(std::make_shared<BuiltinProvider>());manager.discover({directory});QCOMPARE(manager.records().size(),6);
  for(const auto&entry:manager.records()){QVERIFY2(!entry.loaded,qPrintable(entry.id));QVERIFY2(!entry.error.isEmpty(),qPrintable(entry.id));}
  QString error;manager.load(QUrl::fromLocalFile("/model.pmx"),{},&error);QCOMPARE(error,QString("builtin provider reached"));QVERIFY(!manager.fileFilters().contains("*.soft2d"));
 }
 void rejectsDuplicateIdsAndManifestMismatch(){
  QTemporaryDir temporary;TestHost host(temporary.path());const auto directory=temporary.path()+"/plugins";
  package(directory,"software_plugin","fixture.good");package(directory,"duplicate_id_plugin","fixture.duplicate");
  PluginManager manager(host);manager.discover({directory});int loaded=0,errors=0;for(const auto&entry:manager.records()){loaded+=entry.loaded;errors+=!entry.error.isEmpty();}QCOMPARE(loaded,1);QCOMPARE(errors,1);
  QTemporaryDir mismatch;TestHost mismatchHost(mismatch.path());package(mismatch.path(),"software_plugin","fixture.good",{{"version","9.0"}});PluginManager mismatchManager(mismatchHost);mismatchManager.discover({mismatch.path()});QVERIFY(!mismatchManager.records().first().loaded);QVERIFY(!mismatchManager.records().first().error.isEmpty());
 }
 void disablePersistsForNextManager(){
  QTemporaryDir temporary;TestHost host(temporary.path());const auto directory=temporary.path()+"/plugins";package(directory,"software_plugin","fixture.good");
  {PluginManager manager(host);manager.discover({directory});manager.setEnabled("fixture.good",false);QVERIFY(!record(manager,"fixture.good").enabled);QVERIFY(record(manager,"fixture.good").loaded);QString error;QVERIFY(manager.load(QUrl::fromLocalFile("/model.soft2d"),{},&error));}
  PluginManager manager(host);manager.discover({directory});QVERIFY(!record(manager,"fixture.good").enabled);QVERIFY(!record(manager,"fixture.good").loaded);QVERIFY(record(manager,"fixture.good").error.isEmpty());QVERIFY(!manager.fileFilters().contains("*.soft2d"));
  manager.setEnabled("fixture.good",true);QVERIFY(!record(manager,"fixture.good").loaded);
 }
 void avatarsAndCommandsOutliveManager(){
  QTemporaryDir temporary;TestHost host(temporary.path());package(temporary.path(),"software_plugin","fixture.good");AvatarRef avatar;QMenu menu;
  {PluginManager manager(host);manager.discover({temporary.path()});QString error;avatar=manager.load(QUrl::fromLocalFile("/model.soft2d"),{},&error);QVERIFY(avatar);manager.populateMenu(menu,avatar);QVERIFY(manager.invoke("fixture.good/open"));QVERIFY(!manager.invoke("fixture.good/missing"));QVERIFY(!manager.invoke("fixture.good/throw"));}
  QVERIFY(avatar->render({QSize(80,100)}).error.isEmpty());QAction*global=nullptr;for(auto*action:menu.actions())if(action->text()=="Open software fixture")global=action;QVERIFY(global);global->trigger();QCOMPARE(host.notifications.last(),QString("software command invoked"));
 }
 void concurrentLoadAndGuiDestruction(){
  QTemporaryDir temporary;TestHost host(temporary.path());package(temporary.path(),"software_plugin","fixture.good");PluginManager manager(host);manager.discover({temporary.path()});
  auto future=std::async(std::launch::async,[&]{QString error;return manager.load(QUrl::fromLocalFile("/worker.soft2d"),{},&error);});auto avatar=future.get();QVERIFY(avatar);QCOMPARE(avatar->thread(),qApp->thread());
  bool destroyed=false;QObject::connect(avatar.get(),&QObject::destroyed,qApp,[&]{QCOMPARE(QThread::currentThread(),qApp->thread());destroyed=true;});std::async(std::launch::async,[avatar=std::move(avatar)]()mutable{avatar.reset();}).get();QTRY_VERIFY(destroyed);
 }
 void errorsAndProviderSelection(){
  QTemporaryDir temporary;TestHost host(temporary.path());package(temporary.path(),"software_plugin","fixture.good");PluginManager manager(host);manager.discover({temporary.path()});
  QString error;QVERIFY(!manager.load(QUrl::fromLocalFile("/model.unknown"),{},&error));QVERIFY(!error.isEmpty());QVERIFY(manager.load(QUrl::fromLocalFile("/model.unknown"),{},&error,"fixture.software"));QVERIFY(!manager.load(QUrl::fromLocalFile("/model.soft2d"),[]{return true;},&error));QVERIFY(!error.isEmpty());QVERIFY(!manager.load(QUrl::fromLocalFile("/throw.soft2d"),{},&error));QVERIFY(error.contains("fixture load exception"));
 }
 void missingMetadataAndBrokenPackagesAreRejectedBeforeInitialize(){
  QTemporaryDir temporary;TestHost host(temporary.path());const auto directory=temporary.path()+"/plugins";
  package(directory,"missing_api_plugin","fixture.missing-api");package(directory,"wrong_iid_plugin","fixture.wrong-iid");
  auto missing=package(directory,"software_plugin","missing-manifest");QVERIFY(QFile::remove(missing+"/plugin.json"));
  auto malformed=package(directory,"software_plugin","malformed-manifest");QFile invalid(malformed+"/plugin.json");QVERIFY(invalid.open(QIODevice::WriteOnly));invalid.write("{ broken JSON");invalid.close();
  PluginManager manager(host);manager.registerBuiltin(std::make_shared<BuiltinProvider>());manager.discover({directory});QCOMPARE(manager.records().size(),4);
  for(const auto&entry:manager.records()){QVERIFY(!entry.loaded);QVERIFY(!entry.error.isEmpty());}
  QVERIFY(!QFileInfo::exists(host.dataDirectory()+"/plugins/fixture.missing-api/initialized"));QVERIFY(!QFileInfo::exists(host.dataDirectory()+"/plugins/fixture.wrong-iid/initialized"));QVERIFY(manager.fileFilters().contains("*.pmx"));
 }
 void explicitPackageWithMissingManifestIsRecorded(){
  QTemporaryDir temporary;TestHost host(temporary.path());const auto path=package(temporary.path(),"software_plugin","fixture.good");QVERIFY(QFile::remove(path+"/plugin.json"));
  PluginManager manager(host);manager.discover({path});QCOMPARE(manager.records().size(),1);QVERIFY(!manager.records().first().loaded);QVERIFY(manager.records().first().error.contains("plugin.json"));
 }
 void disabledPluginIsNotInitialized(){
  QTemporaryDir temporary;TestHost host(temporary.path());const auto directory=temporary.path()+"/plugins";package(directory,"init_failure_plugin","fixture.initfail");
  PluginManager manager(host);manager.setEnabled("fixture.initfail",false);manager.discover({directory});auto entry=record(manager,"fixture.initfail");QVERIFY(!entry.enabled);QVERIFY(!entry.loaded);QVERIFY(entry.error.isEmpty());QVERIFY(!QFileInfo::exists(host.dataDirectory()+"/plugins/fixture.initfail/initialized"));
 }
 void providerAndCommandRegistrationAreAtomic(){
  QTemporaryDir temporary;TestHost host(temporary.path());const auto first=temporary.path()+"/first",second=temporary.path()+"/second";
  package(first,"software_plugin","fixture.good");package(second,"plugin_provider_conflict","fixture.provider-conflict");package(second,"invalid_commands_plugin","fixture.commands");
  PluginManager manager(host);manager.discover({first,second});QVERIFY(record(manager,"fixture.good").loaded);QVERIFY(!record(manager,"fixture.provider-conflict").loaded);QVERIFY(record(manager,"fixture.provider-conflict").error.contains("already registered"));QVERIFY(!record(manager,"fixture.commands").loaded);QVERIFY(!record(manager,"fixture.commands").error.isEmpty());
  QString error;QVERIFY(!manager.load(QUrl::fromLocalFile("/model.soft2d"),{},&error,"fixture.commands.provider"));QVERIFY(manager.load(QUrl::fromLocalFile("/model.soft2d"),{},&error,"fixture.software"));
 }
 void perAvatarActionsRetainTheirDependencies(){
  QTemporaryDir temporary;TestHost host(temporary.path());package(temporary.path(),"software_plugin","fixture.good");QObject context;QMenu menu;QAction*perAvatar=nullptr;bool destroyed=false;
  {PluginManager manager(host);manager.discover({temporary.path()});QString error;auto avatar=manager.load(QUrl::fromLocalFile("/model.soft2d"),{},&error);QVERIFY(avatar);QObject::connect(avatar.get(),&QObject::destroyed,&context,[&]{destroyed=true;});
   manager.populateMenu(menu,avatar);for(auto*action:menu.actions())if(action->data().toString()=="fixture.good/avatar-command")perAvatar=action;QVERIFY(perAvatar);QVERIFY(perAvatar->isEnabled());}
  QVERIFY(!destroyed);perAvatar->trigger();QCOMPARE(host.notifications.last(),QString("Software 2D"));menu.clear();QTRY_VERIFY(destroyed);
 }
 void missingDirectoriesAndRediscoveryPreserveTheBuiltin(){
  QTemporaryDir temporary;TestHost host(temporary.path());PluginManager manager(host);manager.registerBuiltin(std::make_shared<BuiltinProvider>());manager.discover({temporary.path()+"/missing"});QVERIFY(manager.records().isEmpty());QVERIFY(manager.fileFilters().contains("*.pmx"));
  package(temporary.path(),"software_plugin","fixture.good");manager.discover({temporary.path()});const auto count=manager.records().size();manager.discover({temporary.path()});QCOMPARE(manager.records().size(),count);QVERIFY(record(manager,"fixture.good").loaded);
 }
 void installPluginFromArchives(){
  QTemporaryDir temporary;TestHost host(temporary.path());const auto source=package(temporary.path()+"/src","software_plugin","fixture.good");
  const auto tar=temporary.path()+"/bundle.tar";writeFile(tar,tarArchive(source));
  const auto tgz=temporary.path()+"/bundle.tar.gz";writeFile(tgz,gzipData(tarArchive(source)));
  const auto empty=temporary.path()+"/empty.tar";writeFile(empty,QByteArray(1024,'\0'));
  PluginManager manager(host);manager.discover({temporary.path()+"/missing"});
  QString error;QVERIFY2(manager.installPlugin(tar,&error),qPrintable(error));
  QVERIFY(record(manager,"fixture.good").loaded);QVERIFY(manager.fileFilters().contains("*.soft2d"));
  QVERIFY(QFileInfo::exists(temporary.path()+"/data/plugins/fixture.good/plugin.json"));
  QVERIFY(!QFileInfo::exists(temporary.path()+"/data/plugins/bundle"));
  QVERIFY(manager.removePlugin("fixture.good",&error));
  QVERIFY2(manager.installPlugin(tgz,&error),qPrintable(error));
  QVERIFY(record(manager,"fixture.good").loaded);
  QVERIFY(QFileInfo::exists(temporary.path()+"/data/plugins/fixture.good/plugin.json"));
  QVERIFY(manager.removePlugin("fixture.good",&error));
  QVERIFY(!manager.installPlugin(empty,&error));QVERIFY(error.contains("plugin.json"));
 }
 void installAndRemovePluginRoundTrip(){
  QTemporaryDir temporary;TestHost host(temporary.path());const auto source=package(temporary.path()+"/import-src","software_plugin","plugin-import");
  const auto archive=temporary.path()+"/plugin-import.tar";writeFile(archive,tarArchive(source));
  PluginManager manager(host);manager.discover({temporary.path()+"/missing"});
  QString error;QVERIFY2(manager.installPlugin(archive,&error),qPrintable(error));
  QVERIFY(record(manager,"fixture.good").loaded);QVERIFY(manager.fileFilters().contains("*.soft2d"));
  QVERIFY(QFileInfo::exists(temporary.path()+"/data/plugins/fixture.good/plugin.json"));
  QVERIFY(!QFileInfo::exists(temporary.path()+"/data/plugins/plugin-import"));
  QVERIFY(manager.removePlugin("fixture.good",&error));
  QVERIFY(record(manager,"fixture.good").id.isEmpty());QVERIFY(!manager.fileFilters().contains("*.soft2d"));
  QVERIFY(!QFileInfo::exists(temporary.path()+"/data/plugins/fixture.good"));QVERIFY(QFileInfo::exists(source+"/plugin.json"));
  QString invokeError;QVERIFY(!manager.load(QUrl::fromLocalFile("/model.soft2d"),{},&invokeError));
  QVERIFY(!manager.installPlugin(temporary.path(),&error));
 }
 void runtimeImportReplacesSameIdAndRequiresRestart(){
  QTemporaryDir temporary;TestHost host(temporary.path());const auto plugins=temporary.path()+"/data/plugins";
  const auto sourceV1=package(temporary.path()+"/src-v1","software_plugin","first-1.0");writeFile(sourceV1+"/old.txt","old");
  const auto archiveV1=temporary.path()+"/mmp-plugin-1.0.tar";writeFile(archiveV1,tarArchive(sourceV1));
  PluginManager manager(host);manager.discover({temporary.path()+"/missing"});
  QString error;bool restart=true;QVERIFY2(manager.installPlugin(archiveV1,&error,&restart),qPrintable(error));
  QVERIFY(!restart);QVERIFY(record(manager,"fixture.good").loaded);
  QVERIFY(QFileInfo::exists(plugins+"/fixture.good/old.txt"));QVERIFY(!QFileInfo::exists(plugins+"/mmp-plugin-1.0"));
  const auto sourceV2=package(temporary.path()+"/src-v2","software_plugin","second-2.0");writeFile(sourceV2+"/new.txt","new");
  const auto archiveV2=temporary.path()+"/other-name-2.0.tar";writeFile(archiveV2,tarArchive(sourceV2));
  QVERIFY2(manager.installPlugin(archiveV2,&error,&restart),qPrintable(error));
  QVERIFY(restart);QCOMPARE(manager.records().size(),1);QVERIFY(record(manager,"fixture.good").loaded);
  QVERIFY(QFileInfo::exists(plugins+"/fixture.good/plugin.json"));
  QVERIFY(QFileInfo::exists(plugins+"/fixture.good/new.txt"));QVERIFY(!QFileInfo::exists(plugins+"/fixture.good/old.txt"));
  QVERIFY(!QFileInfo::exists(plugins+"/other-name-2.0"));
  PluginManager restarted(host);restarted.discover({plugins});
  const auto updated=record(restarted,"fixture.good");QVERIFY2(updated.loaded,qPrintable(updated.error));
  QVERIFY(updated.path.contains("/fixture.good/"));
 }
 void installLeavesOtherDirectoriesUntouched(){
  QTemporaryDir temporary;TestHost host(temporary.path());const auto plugins=temporary.path()+"/data/plugins";
  const auto legacy=package(temporary.path()+"/data/plugins","software_plugin","mmp-sekai-1");
  PluginManager manager(host);manager.discover({plugins});
  QVERIFY(record(manager,"fixture.good").loaded);
  const auto scopedData=plugins+"/fixture.good";writeFile(scopedData+"/state.dat","keep");
  const auto source=package(temporary.path()+"/src","software_plugin","new-version");writeFile(source+"/new.txt","new");
  const auto archive=temporary.path()+"/mmp-sekai-2.0.tar";writeFile(archive,tarArchive(source));
  QString error;bool restart=false;QVERIFY2(manager.installPlugin(archive,&error,&restart),qPrintable(error));
  QVERIFY(restart);QVERIFY(QFileInfo::exists(legacy+"/plugin.json"));
  QVERIFY(QFileInfo::exists(scopedData+"/plugin.json"));QVERIFY(QFileInfo::exists(scopedData+"/new.txt"));
  QVERIFY(QFileInfo::exists(scopedData+"/state.dat"));
 }
 void pluginDirectoriesAreScoped(){
  QTemporaryDir temporary;TestHost host(temporary.path());package(temporary.path()+"/plugins","software_plugin","fixture.good");PluginManager manager(host);manager.discover({temporary.path()+"/plugins"});
  QVERIFY(QFileInfo(host.configurationDirectory()+"/plugins/fixture.good").isDir());QVERIFY(QFileInfo(host.dataDirectory()+"/plugins/fixture.good").isDir());
  PluginSettingsWindow settings(manager);auto*table=settings.findChild<QTableWidget*>();QVERIFY(table);QCOMPARE(table->rowCount(),1);
 }
 void pluginWindowImportsDroppedArchive(){
  QTemporaryDir temporary;TestHost host(temporary.path());const auto source=package(temporary.path()+"/drop-src","software_plugin","fixture.good");
  const auto archive=temporary.path()+"/drop-plugin.tar";writeFile(archive,tarArchive(source));
  PluginManager manager(host);manager.discover({temporary.path()+"/missing"});PluginSettingsWindow settings(manager);
  QMimeData mimeData;mimeData.setUrls({QUrl::fromLocalFile(archive)});
  QDragEnterEvent enter(QPoint(10,10),Qt::CopyAction,&mimeData,Qt::LeftButton,Qt::NoModifier);
  QApplication::sendEvent(&settings,&enter);QVERIFY(enter.isAccepted());
  QDragMoveEvent move(QPoint(10,10),Qt::CopyAction,&mimeData,Qt::LeftButton,Qt::NoModifier);
  QApplication::sendEvent(&settings,&move);QVERIFY(move.isAccepted());
  QDropEvent drop(QPointF(10,10),Qt::CopyAction,&mimeData,Qt::LeftButton,Qt::NoModifier);
  QApplication::sendEvent(&settings,&drop);QVERIFY(drop.isAccepted());
  QVERIFY(record(manager,"fixture.good").loaded);
  QVERIFY(manager.removePlugin("fixture.good"));
 }
};
QTEST_MAIN(RegistryTests)
#include "RegistryTests.moc"
