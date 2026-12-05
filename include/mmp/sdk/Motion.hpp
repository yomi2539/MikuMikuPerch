// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QUrl>
#include <QStringList>
#include <functional>
#include <cstdint>
#include <memory>
namespace mmp::sdk {
struct PreparedMotion {
 virtual ~PreparedMotion()=default;
 QUrl source;
 QString format;
 double durationSeconds=0;
};
using MotionRef=std::shared_ptr<const PreparedMotion>;
using MotionClock=std::function<double()>;
class MotionPlayback {
 public:
 virtual ~MotionPlayback()=default;
 virtual QStringList filePatterns()const=0;
 virtual MotionRef prepare(const QUrl&,QString*error)const=0;
 virtual bool play(MotionRef,double startSeconds,MotionClock,MotionRef expression,QString*error)=0;
 virtual void prepareForPlayback(){}
 virtual void stop()=0;
 virtual bool playing()const=0;
 virtual bool playingSynced()const=0;
 virtual bool syncedEnding()const=0;
 virtual double positionSeconds()const=0;
 virtual std::uint64_t commandRevision()const=0;
};
}
