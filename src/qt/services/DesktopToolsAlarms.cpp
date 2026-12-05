// SPDX-License-Identifier: GPL-3.0-only
#include "DesktopTools_p.hpp"
#include <QApplication>
#include <QHBoxLayout>
#include <QPushButton>
#include <QScreen>
#include <QSystemTrayIcon>
#include <QToolTip>
#include <algorithm>
#include <utility>
namespace mmp::qtapp {
bool DesktopTools::Impl::canAnnounce() const
{
    bool visible = false;
    for (auto pet : pets)
        if (pet)
        {
            visible |= pet->visibleOnDesktop();
            if (pet->conversationBusy()) return false;
        }
    return visible;
}
void DesktopTools::Impl::deliverAlarms()
{
    if (!alarmTeller && !toldAlarms.empty())
    {
        if (ringing.empty()) ringingClock.start();
        ringing.insert(ringing.end(), toldAlarms.begin(), toldAlarms.end());
        toldAlarms.clear();
    }
    if (!ringing.empty())
    {
        const auto waited = ringingClock.isValid() ? ringingClock.elapsed() : 0;
        if (waited < 8000 && !canAnnounce()) return;
        for (auto pet : pets)
            if (pet && pet->visibleOnDesktop())
            {
                if (pet == alarmTeller && alarmChoice && waited < 30000) continue;
                const auto activity = pet->activity();
                const bool resting = activity == PetActivity::Idle || activity == PetActivity::Sit ||
                                     activity == PetActivity::Hang || activity == PetActivity::Lie;
                if ((canAnnounce() && !pet->conversationBusy()) || (waited >= 8000 && resting) || waited >= 30000)
                {
                    showAlarms(*pet);
                    break;
                }
            }
    }
    if (alarmChoice && alarmTeller)
    {
        const auto area = alarmTeller->screen()->availableGeometry();
        const auto frame = alarmTeller->confirmedGeometry();
        alarmChoice->move(std::clamp(frame.center().x() - alarmChoice->width() / 2, area.left(),
                                    std::max(area.left(), area.right() + 1 - alarmChoice->width())),
                          std::clamp(frame.bottom() - alarmChoice->height(), area.top(),
                                    std::max(area.top(), area.bottom() + 1 - alarmChoice->height())));
    }
}
void DesktopTools::Impl::showAlarms(DesktopPet &pet)
{
    if (alarmChoice) alarmChoice->close();
    toldAlarms = std::exchange(ringing, {});
    ringingClock.invalidate();
    alarmTeller = &pet;
    QStringList lines;
    for (const auto &alarm : toldAlarms)
        lines << (alarm.text.empty() ? QObject::tr("计时结束。") : QString::fromStdWString(alarm.text));
    const auto text = lines.join('\n');
    if (auto tray = pet.findChild<QSystemTrayIcon *>(); tray && QSystemTrayIcon::supportsMessages())
        tray->showMessage(QObject::tr("桌宠提醒"), text, QSystemTrayIcon::Information, 8000);
    if (auto speaker = announcers.constFind(&pet); speaker != announcers.cend()) speaker.value()(text);
    else QToolTip::showText(pet.geometry().topRight(), text, &pet, {}, 8000);
    QApplication::beep();
    auto *choice = new QDialog(&pet, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    alarmChoice = choice;
    choice->setObjectName("desktopAlarmChoice");
    choice->setAttribute(Qt::WA_DeleteOnClose);
    auto *layout = new QHBoxLayout(choice);
    auto *ack = new QPushButton(QObject::tr("知道了"), choice);
    auto *snooze = new QPushButton(QObject::tr("5 分钟后再提醒"), choice);
    ack->setObjectName("acknowledgeAlarm");snooze->setObjectName("snoozeAlarm");
    layout->addWidget(ack);layout->addWidget(snooze);
    QObject::connect(ack, &QPushButton::clicked, choice, &QDialog::accept);
    QObject::connect(snooze, &QPushButton::clicked, &owner, [this, choice] {
        auto previous = planner;
        for (auto alarm : toldAlarms)
        {
            alarm.id = 0;alarm.due = currentTime().toSecsSinceEpoch() + 300;
            alarm.days = 0;alarm.timerSeconds = 0;
            planner.AddAlarm(alarm);
        }
        const auto error = savePlan();
        if (!error.isEmpty())
        {
            planner = std::move(previous);
            refreshPlanner();
            owner.notify(error);
            return;
        }
        choice->accept();
        owner.notify(QObject::tr("5 分钟后会再提醒你。"));
    });
    QObject::connect(choice, &QDialog::finished, &owner, [this] {
        toldAlarms.clear();alarmTeller.clear();alarmChoice.clear();
    });
    choice->adjustSize();choice->show();
}
} // namespace mmp::qtapp
