// SPDX-License-Identifier: GPL-3.0-only
#include <mmp/sdk/Avatar.hpp>
#include <QCoreApplication>
#include <QFileInfo>
#include <QThread>
#include <stdexcept>
namespace mmp::sdk {
Avatar::~Avatar()=default;
AvatarRef adoptAvatar(Avatar*avatar){
 if(!avatar)return {};
 if(avatar->parent()){delete avatar;throw std::invalid_argument("shared avatars cannot have QObject parents");}
 auto*app=QCoreApplication::instance();
 if(app&&avatar->thread()!=app->thread())avatar->moveToThread(app->thread());
 return AvatarRef(avatar,[](Avatar*p){
  if(p->thread()==QThread::currentThread())delete p;
  else if(auto*app=QCoreApplication::instance())QMetaObject::invokeMethod(app,[p]{delete p;},Qt::QueuedConnection);
  else delete p;
 });
}
QString avatarIdentity(const AvatarInfo&info){
 auto source=info.source.toString(QUrl::FullyEncoded);
 if(info.source.isLocalFile()){QFileInfo file(info.source.toLocalFile());source=file.canonicalFilePath();if(source.isEmpty())source=file.absoluteFilePath();
#ifdef Q_OS_WIN
 source=source.toCaseFolded();
#endif
 }
 return info.providerId+":"+source;
}
}
