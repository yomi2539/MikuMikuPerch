// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "WindowSurfaces.hpp"
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QStandardPaths>
#include <QThread>
#include <QUuid>
#include <functional>
#include <stdexcept>
namespace perchtest {
inline void require(bool b,const char *message){if(!b)throw std::runtime_error(message);}
inline void waitUntil(const std::function<bool()> &ready,int limit=8000){QElapsedTimer timer;timer.start();while(!ready()&&timer.elapsed()<limit){QApplication::processEvents();QThread::msleep(2);}require(ready(),"test condition timed out");}
inline void wait(int milliseconds){QElapsedTimer timer;timer.start();waitUntil([&]{return timer.elapsed()>=milliseconds;},milliseconds+1000);}
class ApplicationPaths {
    QDir config,data;
  public:
    ApplicationPaths(QApplication &app,const QString &name){app.setOrganizationName("");app.setApplicationName(name+QUuid::createUuid().toString(QUuid::Id128));app.setQuitOnLastWindowClosed(false);QStandardPaths::setTestModeEnabled(true);config=QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation));data=QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation));require(config.mkpath(".")&&data.mkpath("."),"cannot create test application directories");}
    ~ApplicationPaths(){config.removeRecursively();data.removeRecursively();}
};
class Surfaces final : public mmp::qtapp::WindowSurfaces {
  public:
    int idle=0;
    QList<mmp::qtapp::WindowSurface> windows;
    int idleSeconds() override{return idle;}
    QList<mmp::qtapp::WindowSurface> snapshot() override{return windows;}
};
}
