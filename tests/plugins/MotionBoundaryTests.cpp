// SPDX-License-Identifier: GPL-3.0-only
#include "MotionPreparation.hpp"
#include <QCoreApplication>
#include <cstdio>
using namespace mmp::sdk;
struct ForeignClip final:PreparedMotion{int owner=0;};
class ForeignPlayback final:public MotionPlayback {
 public:
 explicit ForeignPlayback(int id):id(id){}int id;int preparations=0;
 QStringList filePatterns()const override{return {"*.vmd"};}
 MotionRef prepare(const QUrl&source,QString*error)const override{if(source.fileName()=="broken.vmd"){if(error)*error="broken private clip";return {};}auto clip=std::make_shared<ForeignClip>();clip->owner=id;clip->format="private.fixture";clip->durationSeconds=id;return clip;}
 bool play(MotionRef clip,double,MotionClock,MotionRef,QString*)override{auto value=std::dynamic_pointer_cast<const ForeignClip>(clip);return value&&value->owner==id;}
 void stop()override{}bool playing()const override{return false;}bool playingSynced()const override{return false;}bool syncedEnding()const override{return false;}double positionSeconds()const override{return 0;}std::uint64_t commandRevision()const override{return 0;}
};
int main(int argc,char**argv){QCoreApplication app(argc,argv);auto first=std::make_shared<ForeignPlayback>(2),second=std::make_shared<ForeignPlayback>(3);std::weak_ptr<ForeignPlayback> weak=first;
 auto loaded=mmp::qtapp::prepareMotionTargets({{first,QUrl::fromLocalFile("/not-host-vmd.vmd"),{}},{second,QUrl::fromLocalFile("/not-host-vmd.vmd"),{}}});
 if(loaded.size()!=2||!loaded[0].clip||!loaded[1].clip||loaded[0].clip->durationSeconds!=2||loaded[1].clip->durationSeconds!=3||!first->play(loaded[0].clip,0,{}, {},nullptr)||!second->play(loaded[1].clip,0,{}, {},nullptr))return 1;
 first.reset();if(weak.expired())return 1;loaded.clear();if(!weak.expired())return 1;
 auto bad=mmp::qtapp::prepareMotionTargets({{second,QUrl::fromLocalFile("/body.vmd"),QUrl::fromLocalFile("/broken.vmd")}});if(bad[0].clip||bad[0].error.isEmpty())return 1;
 std::puts("Motion preparation uses each provider's private clip type and retains its owner");}
