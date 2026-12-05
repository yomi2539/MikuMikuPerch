// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "HostServices.hpp"
#include <functional>
#include <vector>
class QWidget;
namespace mmp::sdk {
inline constexpr int SdkApi=1;
using Cancel=std::function<bool()>;
struct ProviderInfo {QString id,name;QStringList filePatterns;};
class AvatarProvider {
 public:
 virtual ~AvatarProvider()=default;
 virtual ProviderInfo info()const=0;
 // CPU-only and thread-safe. Resource initialization and render happen on GUI.
 virtual AvatarRef load(const QUrl&,const Cancel&,QString*error)=0;
};
struct PluginContext {
 HostServices*host=nullptr;
 QString pluginId,resourceDirectory,configurationDirectory,dataDirectory,applicationDirectory;
};
struct PluginCommand {
 QString id,label;
 bool perAvatar=false;
 std::function<bool(const AvatarRef&)> enabled;
 std::function<void(const AvatarRef&)> invoke;
};
class Plugin {
 public:
 virtual ~Plugin()=default;
 virtual bool initialize(const PluginContext&,QString*error)=0;
 virtual std::vector<std::shared_ptr<AvatarProvider>> providers()const=0;
 virtual std::vector<PluginCommand> commands()const{return {};}
 virtual QWidget* settingsWidget(QWidget*){return nullptr;}
};
}
#define MMP_PLUGIN_IID "org.mikumiku.perch.Plugin/1.0"
Q_DECLARE_INTERFACE(mmp::sdk::Plugin,MMP_PLUGIN_IID)
