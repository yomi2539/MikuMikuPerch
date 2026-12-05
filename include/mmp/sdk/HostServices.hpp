// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Avatar.hpp"
class QWidget;
namespace mmp::sdk {
class HostServices {
 public:
 virtual ~HostServices()=default;
 virtual void openSource(const QUrl&,const QString&replaceAvatar={})=0;
 virtual void notify(const QString&)=0;
 virtual AvatarRef avatar(const QString&id)const=0;
 virtual bool validateFrame(const QString&id,const AvatarRef&candidate,QString*error)=0;
 virtual QString applicationDirectory()const=0;
 virtual QString dataDirectory()const=0;
 virtual QString configurationDirectory()const=0;
 // Plugin windows are session-scoped UI: the host never closes them when an
 // avatar is replaced or removed. Plugins own their window lifecycles and may
 // pass an avatarId for bookkeeping; it is not used to close windows.
 virtual void registerWindow(QWidget*,const QString&avatarId={}){}
};
}
