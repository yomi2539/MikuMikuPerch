// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "../../Calendar.hpp"
#include "../../Planner.hpp"
#include "../DesktopPet.hpp"
#include "DesktopTools.hpp"
#include "DesktopToolsHotkey.hpp"
#include "Updates.hpp"
#include "Visits.hpp"
#include <QDateTime>
#include <QDialog>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QSet>
#include <QSettings>
#include <QTimer>

class QLabel;
class QListWidget;

namespace mmp::qtapp
{
struct DesktopTools::Impl
{
    explicit Impl(DesktopTools &owner, Clock clock);
    ~Impl();
    DesktopTools &owner;
    QSettings settings;
    Clock currentTime;
    AlbumHotkey hotkey;
    QList<QPointer<DesktopPet>> pets;
    void updateTrays();
    QHash<DesktopPet *, std::function<void(const QString &)>> announcers;
    QHash<DesktopPet *, std::function<void(MikuMikuPerch::BondAction)>> rewarders;
    QStringList pendingNotices;
    std::vector<MikuMikuPerch::Alarm> ringing, toldAlarms;
    QElapsedTimer ringingClock;
    QPointer<QDialog> alarmChoice;
    QPointer<DesktopPet> alarmTeller;
    MikuMikuPerch::Planner planner;
    QNetworkAccessManager network;
    QPointer<QNetworkReply> fetching;
    std::vector<MikuMikuPerch::CalendarEvent> events;
    QSet<QString> announced;
    QString calendarAddress, calendarStatus;
    QDateTime nextRefresh, nextRest, lastShot;
    QTimer clock;
    qint64 phaseEnd = 0;
    int round = 0;
    bool resting = false;
    QPointer<QDialog> plannerWindow, settingsWindow;
    QListWidget *alarms = nullptr, *todos = nullptr, *schedule = nullptr;
    QLabel *focusStatus = nullptr, *calendarLabel = nullptr;
    QPointer<Updates> updates;
    QPointer<Visits> visits;

    QVariant option(const QString &key, const QVariant &fallback = {}) const;
    void put(const QString &key, const QVariant &value);
    void applyOptions();
    void showSettings();
    void showPlanner();
    void refreshPlanner();
    void tick();
    void setFocus(bool enabled);
    QString plan(const MikuMikuPerch::PlanRequest &);
    QString savePlan();
    QString completeTodo(int id);
    void rewardAll(MikuMikuPerch::BondAction action);
    bool canAnnounce() const;
    void deliverAlarms();
    void showAlarms(DesktopPet &pet);
    void fetchCalendar();
    QString albumDir() const;
    QString setAlbumDir(const QString &newDir);
    void savePhoto(bool automatic, const QString &label);
};
} // namespace mmp::qtapp
