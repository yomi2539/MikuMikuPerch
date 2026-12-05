// SPDX-License-Identifier: GPL-3.0-only
#include "DesktopTools_p.hpp"
#include <QCalendarWidget>
#include <QComboBox>
#include <QDateTimeEdit>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QNetworkRequest>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>

namespace mmp::qtapp
{
using namespace MikuMikuPerch;
namespace
{
QString q(const std::wstring &s)
{
    return QString::fromStdWString(s);
}
QString when(qint64 t)
{
    return QLocale().toString(QDateTime::fromSecsSinceEpoch(t), QLocale::ShortFormat);
}
void addLine(QListWidget &list, const QString &line, int id)
{
    auto *item = new QListWidgetItem(line, &list);
    item->setData(Qt::UserRole, id);
}
QStringList todoLines(const Planner &planner)
{
    QStringList lines;
    for (const auto &t : planner.Todos())
        lines << q(t.text) + (t.due.empty() ? QString{} : QStringLiteral(" · ") + q(t.due));
    return lines;
}
} // namespace
QString DesktopTools::Impl::savePlan()
{
    refreshPlanner();
    return planner.Save() ? QString{} : QObject::tr("计划没有保存到磁盘。");
}
void DesktopTools::Impl::rewardAll(BondAction action)
{
    for (auto pet : pets)
        if (pet)
            if (auto reward = rewarders.constFind(pet.data()); reward != rewarders.cend())
                reward.value()(action);
}
QString DesktopTools::Impl::completeTodo(int id)
{
    const auto &todos = planner.Todos();
    const auto item = std::find_if(todos.begin(), todos.end(), [id](const auto &todo) { return todo.id == id; });
    if (item == todos.end()) return QObject::tr("没有找到这项待办。");
    const auto text = q(item->text);
    auto previous = planner;
    planner.RemoveTodo(id);
    const auto error = savePlan();
    if (!error.isEmpty())
    {
        planner = std::move(previous);
        refreshPlanner();
        return error;
    }
    rewardAll(BondAction::Todo);
    return QObject::tr("已完成 %1").arg(text);
}
QString DesktopTools::Impl::plan(const PlanRequest &r)
{
    using Kind = PlanRequest::Kind;
    const auto now = currentTime().toSecsSinceEpoch();
    QString result;
    switch (r.kind)
    {
    case Kind::None:
        return {};
    case Kind::Timer:
    case Kind::Remind:
        if (!planner.AddAlarm({0, r.due, r.text, r.kind == Kind::Timer ? r.seconds : 0, r.days}))
            return QObject::tr("提醒列表已满。");
        result = QObject::tr("已设定提醒 %1").arg(when(r.due));
        break;
    case Kind::TodoAdd:
        if (!planner.AddTodo(r.text, DateOf(now), r.deadline))
            return QObject::tr("无法添加待办事项。");
        result = QObject::tr("已添加 %1").arg(q(r.text));
        break;
    case Kind::TodoDone: {
        const int id = planner.FindTodo(r.text);
        if (!id)
            return r.sure ? QObject::tr("没有找到这项待办。") : QString{};
        return completeTodo(id);
    }
    case Kind::CancelTimers:
        result = QObject::tr("已取消 %1 个计时器。").arg(planner.RemoveTimers());
        break;
    case Kind::AlarmList: {
        QStringList alarms;
        for (const auto &a : planner.Alarms())
            alarms << when(a.due) + " " + q(a.text);
        return alarms.isEmpty() ? QObject::tr("没有提醒。") : alarms.join('\n');
    }
    case Kind::Today:
    case Kind::TodoList: {
        auto lines = todoLines(planner);
        if (r.kind == Kind::Today)
        {
            const auto today = QDate::currentDate();
            for (const auto &a : planner.Alarms())
                if (QDateTime::fromSecsSinceEpoch(a.due).date() == today)
                    lines << when(a.due) + " " + q(a.text);
            for (const auto &e : events)
                if (QDateTime::fromSecsSinceEpoch(e.start).date() == today)
                    lines << when(e.start) + " " + q(e.title);
        }
        return lines.isEmpty() ? QObject::tr("没有待办计划。") : lines.join('\n');
    }
    case Kind::FocusStart:
        setFocus(true);
        return QObject::tr("专注模式已开启。");
    case Kind::FocusStop:
        setFocus(false);
        return QObject::tr("专注模式已结束。");
    }
    const auto error = savePlan();
    return error.isEmpty() ? result : error;
}

void DesktopTools::Impl::setFocus(bool enabled)
{
    if (enabled == bool(phaseEnd))
        return;
    resting = false;
    round = 0;
    phaseEnd = enabled ? currentTime().toSecsSinceEpoch() + 60 * option("FocusMinutes", 25).toInt() : 0;
    settings.setValue("focus/end", phaseEnd);
    settings.setValue("focus/round", round);
    settings.setValue("focus/resting", resting);
    tick();
}

void DesktopTools::Impl::fetchCalendar()
{
    if (fetching || calendarAddress.isEmpty())
        return;
    const auto problem = CheckCalendarAddress(calendarAddress.toStdWString());
    if (!problem.empty())
    {
        calendarStatus = q(problem);
        refreshPlanner();
        return;
    }
    nextRefresh = QDateTime::currentDateTime().addSecs(1800);
    calendarStatus = QObject::tr("同步中…");
    QNetworkRequest req{QUrl(calendarAddress)};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::ManualRedirectPolicy);
    req.setTransferTimeout(30000);
    auto *reply = network.get(req);
    fetching = reply;
    auto body = std::make_shared<QByteArray>();
    constexpr qsizetype limit = 8 * 1024 * 1024;
    reply->setReadBufferSize(limit + 1);
    QObject::connect(reply, &QNetworkReply::readyRead, reply, [reply, body] {
        body->append(reply->read(limit + 1 - body->size()));
        if (body->size() > limit)
            reply->abort();
    });
    QObject::connect(reply, &QNetworkReply::finished, &owner, [this, reply, body] {
        reply->deleteLater();
        if (fetching != reply)
            return;
        fetching.clear();
        if (reply->error() != QNetworkReply::NoError ||
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200 ||
            !body->contains("BEGIN:VCALENDAR"))
            calendarStatus = QObject::tr("同步失败。请检查网络和 iCal 地址。");
        else
        {
            const auto today = QDate::currentDate();
            events = ReadCalendar(body->toStdString(), today.startOfDay().toSecsSinceEpoch(),
                                  today.addDays(3).startOfDay().toSecsSinceEpoch());
            calendarStatus = QObject::tr("上次同步 %1").arg(when(Now()));
            QSet<QString> current;
            for (const auto &e : events)
                current.insert(q(e.key));
            announced.intersect(current);
        }
        refreshPlanner();
    });
}

void DesktopTools::Impl::tick()
{
    const auto local = currentTime();
    const auto now = local.toSecsSinceEpoch();
    int inputIdle = -1;
    for (auto pet : pets)
        if (pet)
        {
            const int idle = pet->desktopIdleSeconds();
            if (idle >= 0) inputIdle = inputIdle < 0 ? idle : std::min(inputIdle, idle);
        }
    if (phaseEnd && !resting && inputIdle >= 900)
    {
        setFocus(false);
        return;
    }
    QStringList messages;
    bool changed = !planner.Alarms().empty() && planner.Alarms().front().due <= now;
    const auto due = planner.TakeDue(now);
    if (!due.empty())
    {
        if (ringing.empty()) ringingClock.start();
        ringing.insert(ringing.end(), due.begin(), due.end());
    }
    const auto today = DateOf(now);
    if (!owner.focusing() && local.time().hour() >= 7 && canAnnounce() && inputIdle <= 90 &&
        !(option("MorningSummary", true).toBool() && local.time().hour() < 10))
    {
        for (const auto &t : planner.Todos())
            if (!t.due.empty() && t.due <= local.date().addDays(1).toString(Qt::ISODate).toStdWString() && t.told != today)
            {
                messages << (t.due > today ? QObject::tr("明天到期：%1") : QObject::tr("到期待办 %1")).arg(q(t.text));
                planner.SetTodoTold(t.id, today);
                changed = true;
            }
    }
    if (changed && !savePlan().isEmpty())
        messages << QObject::tr("计划没有保存到磁盘。");
    if (phaseEnd && phaseEnd <= now)
    {
        resting = !resting;
        if (resting)
        {
            ++round;
            rewardAll(BondAction::Focus);
        }
        const int minutes = resting
                                ? option("FocusBreakMinutes", 5).toInt() * (round % 4 == 0 ? 3 : 1)
                                : option("FocusMinutes", 25).toInt();
        phaseEnd = now + 60 * std::max(1, minutes);
        settings.setValue("focus/end", phaseEnd);
        settings.setValue("focus/round", round);
        settings.setValue("focus/resting", resting);
        messages << (resting ? QObject::tr("专注完成，休息 %1 分钟。")
                             : QObject::tr("休息结束，开始专注 %1 分钟。"))
                        .arg(minutes);
    }
    const int rest = option("RestMinutes", 60).toInt();
    if (rest > 0 && !phaseEnd && local >= nextRest)
    {
        if (inputIdle <= 90) messages << QObject::tr("可以起身活动一下了。");
        nextRest = local.addSecs(rest * 60);
    }
    if (local.time().hour() >= 7 && local.time().hour() < 10 &&
        option("MorningSummary", true).toBool() && option("LastMorning").toString() != q(today) &&
        canAnnounce() && inputIdle <= 90)
    {
        put("LastMorning", q(today));
        if (!planner.Todos().empty() || !events.empty())
        {
            PlanRequest r;
            r.kind = PlanRequest::Kind::Today;
            messages << plan(r);
        }
    }
    if (!calendarAddress.isEmpty() && (!nextRefresh.isValid() || nextRefresh <= local))
        fetchCalendar();
    const int lead = option("CalendarLeadMinutes", 10).toInt() * 60;
    for (const auto &e : events)
        if (lead > 0 && !e.allDay && e.start >= now && e.start - now <= lead &&
            !announced.contains(q(e.key)))
        {
            announced.insert(q(e.key));
            messages << when(e.start) + " " + q(e.title);
        }
    deliverAlarms();
    pendingNotices.append(messages);
    if (canAnnounce() && inputIdle <= 90 && !pendingNotices.isEmpty())
    {
        const auto notice = pendingNotices.join('\n');
        pendingNotices.clear();
        owner.notify(notice);
    }
    if (plannerWindow && focusStatus)
    {
        const auto seconds = std::max<qint64>(0, phaseEnd - now);
        focusStatus->setText(phaseEnd
                                 ? (resting ? QObject::tr("休息 %1:%2") : QObject::tr("专注 %1:%2"))
                                       .arg(seconds / 60)
                                       .arg(seconds % 60, 2, 10, QChar('0'))
                                 : QObject::tr("专注模式未开启"));
    }
}

void DesktopTools::Impl::refreshPlanner()
{
    if (!plannerWindow)
        return;
    alarms->clear();
    todos->clear();
    schedule->clear();
    for (const auto &a : planner.Alarms())
        addLine(*alarms, q(TimeText(a.due, Now(), a.days)) + "  " + q(a.text), a.id);
    const auto text = todoLines(planner);
    for (size_t i = 0; i < planner.Todos().size(); ++i)
        addLine(*todos, text[int(i)], planner.Todos()[i].id);
    for (const auto &e : events)
        schedule->addItem(when(e.start) + "  " + q(e.title));
    calendarLabel->setText(calendarAddress.isEmpty() ? QObject::tr("在桌宠设置中连接 Google 日历。")
                                                     : calendarStatus);
}

void DesktopTools::Impl::showPlanner()
{
    if (plannerWindow)
    {
        plannerWindow->showNormal();
        plannerWindow->raise();
        plannerWindow->activateWindow();
        return;
    }
    auto *dialog = new QDialog;
    dialog->setObjectName("desktopPlannerDialog");
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QObject::tr("计划与专注"));
    dialog->resize(530, 480);
    plannerWindow = dialog;
    auto *layout = new QVBoxLayout(dialog);
    auto *tabs = new QTabWidget;
    layout->addWidget(tabs);
    auto tab = [tabs](const QString &name) {
        auto *page = new QWidget;
        tabs->addTab(page, name);
        return new QVBoxLayout(page);
    };
    auto button = [](QLayout *l, const QString &name, auto callback) {
        auto *btn = new QPushButton(name);
        l->addWidget(btn);
        QObject::connect(btn, &QPushButton::clicked, btn, std::move(callback));
        return btn;
    };
    auto *reminders = tab(QObject::tr("计时与提醒"));
    alarms = new QListWidget;
    reminders->addWidget(alarms);
    auto *text = new QLineEdit;
    text->setMaxLength(120);
    text->setPlaceholderText(QObject::tr("提醒内容"));
    reminders->addWidget(text);
    auto *duration = new QSpinBox;
    duration->setRange(1, 86400);
    duration->setValue(300);
    duration->setSuffix(QObject::tr(" 秒"));
    auto *timerRow = new QHBoxLayout;
    reminders->addLayout(timerRow);
    timerRow->addWidget(duration);
    button(timerRow, QObject::tr("开始倒计时"), [this, text, duration] {
        PlanRequest r;
        r.kind = PlanRequest::Kind::Timer;
        r.seconds = duration->value();
        r.due = Now() + r.seconds;
        r.text = text->text().toStdWString();
        owner.notify(plan(r));
    })->setObjectName("startCountdown");
    auto *whenEdit = new QDateTimeEdit(QDateTime::currentDateTime().addSecs(3600));
    whenEdit->setCalendarPopup(true);
    auto *repeat = new QComboBox;
    repeat->addItem(QObject::tr("仅一次"), 0);
    repeat->addItem(QObject::tr("每天"), RepeatDays::Every);
    repeat->addItem(QObject::tr("工作日"), RepeatDays::Weekdays);
    repeat->addItem(QObject::tr("周末"), RepeatDays::Weekends);
    auto *whenRow = new QHBoxLayout;
    reminders->addLayout(whenRow);
    whenRow->addWidget(whenEdit);
    whenRow->addWidget(repeat);
    button(whenRow, QObject::tr("添加提醒"), [this, whenEdit, repeat, text] {
        PlanRequest r;
        r.kind = PlanRequest::Kind::Remind;
        r.due = whenEdit->dateTime().toSecsSinceEpoch();
        r.days = repeat->currentData().toInt();
        if (r.days)
            r.due = NextOnDays(r.due, Now(), r.days);
        if (r.due <= Now())
        {
            owner.notify(QObject::tr("请选择未来的时间。"));
            return;
        }
        r.text = text->text().toStdWString();
        owner.notify(plan(r));
    });
    button(reminders, QObject::tr("删除选中的提醒"), [this] {
        if (auto *item = alarms->currentItem())
        {
            planner.RemoveAlarm(item->data(Qt::UserRole).toInt());
            owner.notify(savePlan());
        }
    });
    auto *tasks = tab(QObject::tr("待办"));
    todos = new QListWidget;
    tasks->addWidget(todos);
    auto *task = new QLineEdit;
    task->setObjectName("newTodo");
    task->setMaxLength(120);
    task->setPlaceholderText(QObject::tr("新待办事项，例如 report by Friday"));
    tasks->addWidget(task);
    auto *addTodo = button(tasks, QObject::tr("添加待办"), [this, task] {
        if (task->text().trimmed().isEmpty())
            return;
        PlanRequest r;
        r.kind = PlanRequest::Kind::TodoAdd;
        r.text = task->text().trimmed().toStdWString();
        ReadDeadline(r.text, Now(), r.deadline);
        owner.notify(plan(r));
        task->clear();
    });
    QObject::connect(task, &QLineEdit::returnPressed, addTodo, &QPushButton::click);
    button(tasks, QObject::tr("完成选中的待办"), [this] {
        if (auto *item = todos->currentItem())
            owner.notify(completeTodo(item->data(Qt::UserRole).toInt()));
    });
    auto *calendar = tab(QObject::tr("日历"));
    schedule = new QListWidget;
    calendar->addWidget(schedule);
    calendarLabel = new QLabel;
    calendar->addWidget(calendarLabel);
    button(calendar, QObject::tr("立即同步"), [this] { fetchCalendar(); });
    auto *focus = tab(QObject::tr("专注"));
    focusStatus = new QLabel;
    focus->addWidget(focusStatus);
    button(focus, QObject::tr("开始专注"), [this] { setFocus(true); });
    button(focus, QObject::tr("结束专注"), [this] { setFocus(false); });
    focus->addStretch();
    refreshPlanner();
    tick();
    dialog->show();
}
} // namespace mmp::qtapp
