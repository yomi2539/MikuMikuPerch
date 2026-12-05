// SPDX-License-Identifier: GPL-3.0-only
#include "VisitGames.h"
#include "GameTable.h"
#include "rules/Forts.hpp"
#include "rules/Hanafuda.hpp"
#include <QAction>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QRandomGenerator>
#include <QScrollArea>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
namespace mmp::qtapp
{
namespace
{
QByteArray pack(std::initializer_list<int> values)
{
    QByteArray out;
    for (int v : values)
        out.append(char(v));
    return out;
}
void append32(QByteArray &b, unsigned n)
{
    for (int i = 0; i < 4; ++i)
        b.append(char(n >> (i * 8)));
}
unsigned read32(const QByteArray &b, int at)
{
    if (b.size() < at + 4)
        return 0;
    unsigned n = 0;
    for (int i = 0; i < 4; ++i)
        n |= unsigned(static_cast<unsigned char>(b[at + i])) << (i * 8);
    return n;
}
int byte(const QByteArray &b, int at)
{
    return static_cast<unsigned char>(b[at]);
}
QString tileName(int value)
{
    int k = value % 34;
    if (k < 27)
        return QString::number(k % 9 + 1) +
               QString::fromUtf8(k < 9    ? "萬"
                                 : k < 18 ? "筒"
                                          : "索") +
               (value >= 34 ? "*" : "");
    static const char *h[] = {"東", "南", "西", "北", "白", "發", "中"};
    return QString::fromUtf8(h[k - 27]);
}
QLabel *plainLabel(QWidget *parent)
{
    auto *label = new QLabel(parent);
    label->setTextFormat(Qt::PlainText);
    return label;
}
QLabel *plainLabel(const QString &text, QWidget *parent)
{
    auto *label = plainLabel(parent);
    label->setText(text);
    return label;
}

} // namespace
struct VisitGames::Impl
{
    VisitGames *q;
    bool connected = false, invited = false, answering = false, ownAgain = false, peerAgain = false;
    int game = 0, first = 0, round = 0, selected = -1;
    unsigned half = 0, seed = 0;
    bool swapped = false;
    QString ownName = gameText("你", "You"), peerName = gameText("对手", "Opponent");
    QImage ownFace, peerFace;
    QVector<QPointer<QAction>> menuActions;
    QPointer<QDialog> invitation, window;
    QPointer<QLabel> ownPlate, peerPlate, ownIcon, peerIcon, status, turn, ownHand, peerHand, field;
    QPointer<QComboBox> choices;
    QPointer<QPushButton> play, again, next;
    QVector<QPointer<QToolButton>> cells;
    std::unique_ptr<GameTable> table;
    QTimer timer;
    explicit Impl(VisitGames *owner) : q(owner)
    {
        timer.setInterval(350);
        QObject::connect(&timer, &QTimer::timeout, q, [this] {
            if (table)
            {
                table->advance(false);
                refresh();
            }
        });
    }
    bool busy() const
    {
        return invited || answering || bool(table);
    }
    void transmit(const QByteArray &bytes)
    {
        auto callback = q->send;
        if (callback)
            callback(bytes);
    }
    void notice(const QString &text)
    {
        auto callback = q->notify;
        if (callback)
            callback(text);
    }
    void menus()
    {
        menuActions.erase(std::remove_if(menuActions.begin(), menuActions.end(),
                                         [](auto p) { return p.isNull(); }),
                          menuActions.end());
        for (auto a : menuActions)
            a->setEnabled(connected && !busy());
    }
    void clear()
    {
        timer.stop();
        invited = answering = ownAgain = peerAgain = false;
        table.reset();
        game = 0;
        cells.clear();
        auto dialog = window;
        window = nullptr;
        if (dialog)
            dialog->close();
        auto invite = invitation;
        invitation = nullptr;
        if (invite)
            invite->close();
        menus();
    }
    void leave(bool tell)
    {
        bool was = busy();
        clear();
        if (tell && was && connected)
            transmit(pack({6}));
    }
    QString card(int c) const
    {
        if (game == 9)
            return QString::fromWCharArray(MikuMikuDesktopPerch::Hanafuda::CardName(c));
        if (game == 10)
        {
            const auto &k = MikuMikuDesktopPerch::Forts::CardOf(c);
            return QString::fromWCharArray(k.nameEn) +
                   QString(gameText("［消耗 %1，%2/%3］", " [cost %1, %2/%3]"))
                       .arg(k.cost)
                       .arg(k.attack)
                       .arg(k.health);
        }
        if (game == 11)
            return tileName(c);
        return playingCardName(c);
    }
    QString cardList(const QVector<int> &list) const
    {
        QStringList text;
        for (int c : list)
            text << card(c);
        return text.join("   ");
    }
    void plates()
    {
        auto face = [](QPointer<QLabel> icon, const QImage &image) {
            if (!icon)
                return;
            if (image.isNull())
                icon->clear();
            else
                icon->setPixmap(QPixmap::fromImage(image).scaled(64, 64, Qt::KeepAspectRatio,
                                                                 Qt::SmoothTransformation));
        };
        face(ownIcon, ownFace);
        face(peerIcon, peerFace);
        if (window)
            window->setWindowTitle(gameTitle(game) + " — " + ownName + " & " + peerName);
        if (ownPlate)
        {
            ownPlate->setText(ownName);
            ownPlate->setToolTip(ownName);
        }
        if (peerPlate)
        {
            peerPlate->setText(peerName);
            peerPlate->setToolTip(peerName);
        }
    }
    void fillChoices(const QVector<GameAction> &available)
    {
        bool unchanged = choices->count() == available.size();
        for (int i = 0; unchanged && i < available.size(); ++i)
            unchanged = choices->itemText(i) == available[i].label &&
                        choices->itemData(i).toByteArray() == available[i].bytes;
        play->setEnabled(!available.empty());
        if (unchanged)
            return;
        const auto picked = choices->currentData();
        choices->clear();
        for (const auto &a : available)
            choices->addItem(a.label, a.bytes);
        const int previous = choices->findData(picked);
        if (previous >= 0)
            choices->setCurrentIndex(previous);
    }
    void refresh()
    {
        if (!table || !window)
            return;
        auto view = table->view();
        plates();
        status->setText(view.status);
        ownHand->setText(cardList(view.hand));
        peerHand->setText(view.peerCards.empty()
                              ? QStringList(view.peerCount, QStringLiteral("▧")).join(" ")
                              : cardList(view.peerCards));
        field->setText((game == 11 ? gameText("宝牌指示牌：", "Dora indicators: ")
                                   : gameText("桌面：", "Table: ")) +
                       cardList(view.field));
        for (int i = 0; i < cells.size() && i < view.cells.size(); ++i)
            if (cells[i])
            {
                const auto &c = view.cells[i];
                cells[i]->setText(c.text);
                bool own = c.owner == 0;
                QString color = c.owner < 0 ? "#e4c78e" : own ? "#d8efff" : "#ffdcd5";
                if (game == 1 || game == 2)
                {
                    color = game == 1 ? "#4b8d63" : "#e4c78e";
                    cells[i]->setStyleSheet(
                        QString("QToolButton { background:%1; color:%2; border:1px solid "
                                "#8a8069; font-size:24px; }")
                            .arg(color, c.owner == view.first ? "#121212" : "#ffffff"));
                }
                else
                    cells[i]->setStyleSheet(QString("QToolButton { background:%1; border:1px solid "
                                                    "#8a8069; font-size:%2px; }")
                                                .arg(color)
                                                .arg(game == 10                ? 12
                                                     : game == 9 || game == 11 ? 16
                                                                               : 24));
            }
        const auto available = table->actions();
        QVector<GameAction> shown;
        if (selected >= 0)
            for (const auto &a : available)
                if (a.from == selected)
                    shown.push_back(a);
        if (shown.empty())
        {
            selected = -1;
            shown = available;
        }
        fillChoices(shown);
        for (int i = 0; i < cells.size(); ++i)
            if (cells[i])
                cells[i]->setEnabled(!view.over && std::any_of(available.begin(), available.end(),
                                                               [&](const auto &a) {
                                                                   return a.from == i || a.to == i;
                                                               }));
        again->setVisible(view.over);
        again->setEnabled(view.over && !ownAgain);
        again->setText(ownAgain ? gameText("等待对手准备…", "Waiting for opponent…")
                                : gameText("再玩一局", "Play again"));
        next->setVisible(view.betweenRounds);
        const bool ownMove =
            std::any_of(available.begin(), available.end(), [this](const auto &action) {
                return !(game == 3 && action.bytes == pack({255}));
            });
        turn->setText(
            view.over
                ? (peerAgain ? gameText("对手已准备好下一局", "Opponent is ready for the next game")
                             : gameText("游戏结束", "Game finished"))
                : (view.betweenRounds
                       ? gameText("查看本局结果后继续", "Review the hand, then continue")
                   : !ownMove ? gameText("等待 ", "Waiting for ") + peerName
                              : gameText("轮到你了", "Your turn")));
        if (view.over && ownAgain && peerAgain)
            restart();
    }
    void local(const QByteArray &move)
    {
        if (!table || !table->play(move))
            return;
        selected = -1;
        table->advance(false);
        refresh();
        transmit(pack({4}) + move);
    }
    void cellClick(int at)
    {
        if (!table)
            return;
        auto available = table->actions();
        QVector<GameAction> matching;
        for (const auto &a : available)
            if (a.to == at && (a.from < 0 || a.from == selected))
                matching.push_back(a);
        if (matching.size() == 1)
        {
            local(matching.front().bytes);
            return;
        }
        if (!matching.empty())
        {
            fillChoices(matching);
            return;
        }
        selected = at;
        refresh();
    }
    void open()
    {
        invited = answering = ownAgain = peerAgain = false;
        selected = -1;
        table = std::make_unique<GameTable>(game, first, seed, swapped, round);
        auto *dialog = new QDialog;
        window = dialog;
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setObjectName("visitGameWindow");
        dialog->setWindowTitle(gameTitle(game) + " — " + ownName + " & " + peerName);
        dialog->resize(820, game <= 4 ? 760 : 600);
        auto *layout = new QVBoxLayout(dialog);
        auto *names = new QHBoxLayout;
        layout->addLayout(names);
        auto face = [&](const QImage &image) {
            auto *icon = plainLabel(dialog);
            if (!image.isNull())
                icon->setPixmap(QPixmap::fromImage(image).scaled(64, 64, Qt::KeepAspectRatio,
                                                                 Qt::SmoothTransformation));
            icon->setFixedSize(64, 64);
            names->addWidget(icon);
            return icon;
        };
        ownIcon = face(ownFace);
        ownIcon->setObjectName("visitGameOwnFace");
        ownPlate = plainLabel(ownName, dialog);
        ownPlate->setObjectName("visitGameOwnName");
        names->addWidget(ownPlate);
        names->addStretch();
        peerPlate = plainLabel(peerName, dialog);
        peerPlate->setObjectName("visitGamePeerName");
        names->addWidget(peerPlate);
        peerIcon = face(peerFace);
        peerIcon->setObjectName("visitGamePeerFace");
        turn = plainLabel(dialog);
        turn->setObjectName("visitGameTurn");
        layout->addWidget(turn);
        status = plainLabel(dialog);
        status->setObjectName("visitGameStatus");
        status->setWordWrap(true);
        layout->addWidget(status);
        auto *scroll = new QScrollArea(dialog);
        scroll->setWidgetResizable(true);
        auto *content = new QWidget(scroll);
        auto *body = new QVBoxLayout(content);
        scroll->setWidget(content);
        layout->addWidget(scroll, 1);
        peerHand = plainLabel(content);
        peerHand->setObjectName("visitGamePeerHand");
        peerHand->setWordWrap(true);
        body->addWidget(peerHand);
        auto view = table->view();
        int count = view.cells.size();
        if (game == 10)
        {
            count = 6;
            view.columns = 3;
        }
        if (count)
        {
            auto *board = new QGridLayout;
            body->addLayout(board);
            for (int i = 0; i < count; ++i)
            {
                auto *cell = new QToolButton(content);
                cell->setObjectName("visitGameCell_" + QString::number(i));
                cell->setMinimumSize(game == 2    ? 30
                                     : game == 10 ? 200
                                                  : 48,
                                     game == 10  ? 110
                                     : game == 2 ? 30
                                                 : 48);
                int columns = view.columns ? view.columns : 1;
                int row = i / columns;
                if (game == 4)
                    row = 7 - row;
                board->addWidget(cell, row, i % columns);
                cells.push_back(cell);
                QObject::connect(cell, &QToolButton::clicked, q, [this, i] { cellClick(i); });
            }
        }
        field = plainLabel(content);
        field->setObjectName("visitGameField");
        field->setWordWrap(true);
        body->addWidget(field);
        ownHand = plainLabel(content);
        ownHand->setObjectName("visitGameOwnHand");
        ownHand->setWordWrap(true);
        ownHand->setTextInteractionFlags(Qt::TextSelectableByMouse);
        body->addWidget(ownHand);
        body->addStretch();
        choices = new QComboBox(dialog);
        choices->setObjectName("visitGameActions");
        choices->setMinimumContentsLength(35);
        layout->addWidget(choices);
        auto *controls = new QHBoxLayout;
        layout->addLayout(controls);
        play = new QPushButton(gameText("执行所选操作", "Play selected move"), dialog);
        play->setObjectName("visitGamePlay");
        controls->addWidget(play);
        QObject::connect(play, &QPushButton::clicked, q, [this] {
            if (choices && choices->currentIndex() >= 0)
                local(choices->currentData().toByteArray());
        });
        next = new QPushButton(gameText("下一局", "Next hand"), dialog);
        next->setObjectName("visitGameNext");
        controls->addWidget(next);
        QObject::connect(next, &QPushButton::clicked, q, [this] {
            if (table)
            {
                table->advance();
                refresh();
            }
        });
        again = new QPushButton(gameText("再玩一局", "Play again"), dialog);
        again->setObjectName("visitGameAgain");
        controls->addWidget(again);
        QObject::connect(again, &QPushButton::clicked, q, [this] {
            if (!table || !table->view().over || ownAgain)
                return;
            ownAgain = true;
            refresh();
            transmit(pack({5}));
        });
        controls->addStretch();
        auto *leaveButton = new QPushButton(gameText("离开游戏", "Leave game"), dialog);
        leaveButton->setObjectName("visitGameLeave");
        controls->addWidget(leaveButton);
        QObject::connect(leaveButton, &QPushButton::clicked, q, [this] { leave(true); });
        QObject::connect(dialog, &QDialog::finished, q, [this, dialog] {
            if (window == dialog)
                leave(true);
        });
        menus();
        refresh();
        dialog->show();
        timer.start();
    }
    void restart()
    {
        auto old = window;
        window = nullptr;
        if (old)
            old->close();
        cells.clear();
        table.reset();
        ++round;
        open();
    }
    void invite(int id)
    {
        if (!connected || busy())
            return;
        game = id;
        invited = true;
        first = QRandomGenerator::global()->bounded(2);
        half = QRandomGenerator::global()->generate();
        round = 0;
        QByteArray message = pack({1, id, first == 0 ? 1 : 0});
        append32(message, half);
        menus();
        notice(gameText("已邀请 ", "Invited ") + peerName + gameText(" 来玩 ", " to ") +
               gameTitle(id) + ".");
        transmit(message);
    }
    void answerInvite(const QByteArray &message)
    {
        if (busy() || gameTitle(byte(message, 1)).isEmpty())
        {
            transmit(pack({3}));
            return;
        }
        game = byte(message, 1);
        first = byte(message, 2) ? 1 : 0;
        swapped = true;
        round = 0;
        half = QRandomGenerator::global()->generate();
        seed = sharedGameSeed(read32(message, 3), half);
        answering = true;
        menus();
        auto *dialog = new QDialog;
        invitation = dialog;
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setObjectName("visitGameInvitation");
        dialog->setWindowTitle(gameText("游戏邀请", "Game invitation"));
        auto *layout = new QVBoxLayout(dialog);
        layout->addWidget(plainLabel(
            peerName + gameText(" 邀请你玩 ", " invites you to ") + gameTitle(game) + ".", dialog));
        auto *row = new QHBoxLayout;
        layout->addLayout(row);
        auto *accept = new QPushButton(gameText("接受", "Accept"), dialog);
        accept->setObjectName("visitGameAccept");
        row->addWidget(accept);
        auto *decline = new QPushButton(gameText("拒绝", "Decline"), dialog);
        decline->setObjectName("visitGameDecline");
        row->addWidget(decline);
        QObject::connect(accept, &QPushButton::clicked, q, [this, dialog] {
            if (invitation != dialog || !connected)
                return;
            QByteArray response = pack({2, game});
            append32(response, half);
            invitation = nullptr;
            dialog->close();
            open();
            transmit(response);
        });
        QObject::connect(decline, &QPushButton::clicked, q, [this, dialog] {
            if (invitation != dialog)
                return;
            clear();
            transmit(pack({3}));
        });
        QObject::connect(dialog, &QDialog::finished, q, [this, dialog] {
            if (invitation == dialog)
            {
                clear();
                transmit(pack({3}));
            }
        });
        notice(peerName + gameText(" 邀请你玩 ", " invites you to ") + gameTitle(game) + ".");
        dialog->show();
    }
};
VisitGames::VisitGames(QObject *parent) : QObject(parent), d(std::make_unique<Impl>(this))
{
}
VisitGames::~VisitGames()
{
    d->clear();
}
void VisitGames::populateMenu(QMenu &menu)
{
    for (int game = 1; game <= 11; ++game)
    {
        auto *action = menu.addAction(gameTitle(game));
        action->setObjectName("visitGame_" + QString::number(game));
        d->menuActions.push_back(action);
        QObject::connect(action, &QAction::triggered, this, [this, game] { d->invite(game); });
    }
    d->menus();
}
void VisitGames::setPeer(const QString &ownName, const QString &peerName, const QImage &ownFace,
                         const QImage &peerFace)
{
    d->ownName = ownName.isEmpty() ? gameText("你", "You") : ownName;
    d->peerName = peerName.isEmpty() ? gameText("对手", "Opponent") : peerName;
    d->ownFace = ownFace;
    d->peerFace = peerFace;
    d->plates();
}
void VisitGames::setConnected(bool connected)
{
    d->connected = connected;
    if (!connected)
        d->leave(false);
    d->menus();
}
void VisitGames::close()
{
    d->leave(true);
}
bool VisitGames::active() const
{
    return d->busy();
}
void VisitGames::receive(const QByteArray &message)
{
    if (!d->connected || message.isEmpty() || message.size() > 128)
        return;
    switch (byte(message, 0))
    {
    case 1:
        if ((message.size() != 3 && message.size() != 7) || byte(message, 2) > 1 ||
            gameTitle(byte(message, 1)).isEmpty())
        {
            d->transmit(pack({3}));
            return;
        }
        d->answerInvite(message);
        break;
    case 2:
        if (!d->invited || (message.size() != 2 && message.size() != 6) ||
            byte(message, 1) != d->game)
            return;
        d->seed = sharedGameSeed(d->half, read32(message, 2));
        d->swapped = false;
        d->open();
        break;
    case 3:
        if (message.size() == 1 && d->invited)
        {
            d->clear();
            d->notice(d->peerName +
                      gameText(" 拒绝了游戏邀请。", " declined the game invitation."));
        }
        break;
    case 4:
        if (!d->table)
            return;
        d->table->advance();
        if (!d->table->receive(message.mid(1)))
        {
            d->notice(gameText("收到非法操作，游戏已结束。",
                               "The game received an invalid move and ended."));
            d->leave(true);
            return;
        }
        d->table->advance(false);
        d->refresh();
        break;
    case 5:
        if (message.size() == 1 && d->table)
        {
            d->peerAgain = true;
            d->refresh();
        }
        break;
    case 6:
        if (message.size() == 1 && d->busy())
        {
            d->leave(false);
            d->notice(d->peerName + gameText(" 离开了游戏。", " left the game."));
        }
        break;
    }
}
} // namespace mmp::qtapp
