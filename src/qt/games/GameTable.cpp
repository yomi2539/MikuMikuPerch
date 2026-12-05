// SPDX-License-Identifier: GPL-3.0-only
#include "GameTable.h"
#include "rules/Chess.hpp"
#include "rules/Forts.hpp"
#include "rules/GinRummy.hpp"
#include "rules/Gomoku.hpp"
#include "rules/Hanafuda.hpp"
#include "rules/Mahjong.hpp"
#include "rules/OldMaid.hpp"
#include "rules/Othello.hpp"
#include "rules/PageOne.hpp"
#include "rules/Poker.hpp"
#include "rules/Shogi.hpp"
#include <QCoreApplication>
#include <algorithm>
#include <stdexcept>
namespace mmp::qtapp
{
namespace R = MikuMikuDesktopPerch;
namespace
{
QByteArray pack(std::initializer_list<int> values)
{
    QByteArray out;
    for (int v : values)
        out.append(char(v));
    return out;
}
int byte(const QByteArray &b, int i)
{
    return static_cast<unsigned char>(b[i]);
}
QVector<int> cards(const std::vector<int> &v)
{
    QVector<int> out;
    for (int c : v)
        out.push_back(c);
    return out;
}
QString square(int s, int n)
{
    return QString(QChar('a' + s % n)) + QString::number(n - s / n);
}
QByteArray fortMove(const R::Forts::Action &a)
{
    return pack(
        {3, int(a.kind), a.hand, a.fort, a.dest, a.unit, a.unit >> 8, a.target, a.target >> 8});
}
QString chessSquare(int s)
{
    return QString(QChar('a' + s % 8)) + QString::number(s / 8 + 1);
}
QString shogiName(int k)
{
    static const char *n[] = {"",   "歩", "香", "桂", "銀", "金", "角", "飛",
                              "王", "と", "杏", "圭", "全", "",   "馬", "龍"};
    return k >= 0 && k < 16 ? QString::fromUtf8(n[k]) : QString();
}
QString chessName(int k, int colour)
{
    static const char *n[] = {"", "♙", "♘", "♗", "♖", "♕", "♔", "", "♟", "♞", "♝", "♜", "♛", "♚"};
    return k > 0 && k <= 6 ? QString::fromUtf8(n[k + (colour ? 7 : 0)]) : QString();
}
QString tileName(int k)
{
    if (k < 27)
        return QString::number(k % 9 + 1) + QString::fromUtf8(k < 9 ? "萬" : k < 18 ? "筒" : "索");
    static const char *honors[] = {"東", "南", "西", "北", "白", "發", "中"};
    return k < 34 ? QString::fromUtf8(honors[k - 27]) : QString();
}
} // namespace
unsigned sharedGameSeed(unsigned inviter, unsigned accepter)
{
    unsigned x = inviter ^ (accepter * 0x85ebca6bu + 0x7f4a7c15u);
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
unsigned gameRoundSeed(unsigned seed, int round)
{
    return seed ^ (0x9e3779b9u * unsigned(round + 1));
}
QString gameText(const char *chinese, const char *english)
{
    return QString::fromUtf8(
        QCoreApplication::translate("QObject", "知道了") == QStringLiteral("Got it") ? english
                                                                                     : chinese);
}
QString gameTitle(int game)
{
    static const char *titles[] = {"",
                                   "Reversi",
                                   "Gomoku",
                                   "Shogi",
                                   "Chess",
                                   "Poker",
                                   "Gin rummy",
                                   "Page One",
                                   "Old Maid",
                                   "Hanafuda (koi-koi)",
                                   "Three Forts",
                                   "Mahjong (two players)"};
    static const char *chinese[] = {"",         "黑白棋",  "五子棋",   "将棋",   "国际象棋",
                                    "扑克",     "金拉米",  "Page One", "抽鬼牌", "花札（こいこい）",
                                    "三座堡垒", "双人麻将"};
    return game >= 1 && game <= 11 ? gameText(chinese[game], titles[game]) : QString();
}
QString playingCardName(int c)
{
    if (c == 53)
        return QStringLiteral("Joker");
    if (c == 52)
        return QStringLiteral("▧");
    if (c < 0 || c >= 52)
        return {};
    static const char *ranks[] = {"A", "2", "3", "4", "5", "6", "7", "8", "9", "10", "J", "Q", "K"};
    static const char *suits[] = {"♠", "♥", "♦", "♣"};
    return QString::fromUtf8(ranks[c % 13]) + QString::fromUtf8(suits[c / 13]);
}
struct GameTable::Impl
{
    int game, first, round;
    unsigned seed;
    bool swapped;
    std::unique_ptr<R::Othello::Table> o;
    std::unique_ptr<R::Gomoku::Table> g;
    std::unique_ptr<R::Shogi::Table> s;
    std::unique_ptr<R::Chess::Table> c;
    std::unique_ptr<R::Poker::Table> p;
    std::unique_ptr<R::GinRummy::Table> r;
    std::unique_ptr<R::PageOne::Table> page;
    std::unique_ptr<R::OldMaid::Table> old;
    std::unique_ptr<R::Hanafuda::Table> h;
    std::unique_ptr<R::Forts::Table> f;
    std::unique_ptr<R::Mahjong::Table> m;
    int ownDeck = -1, peerDeck = -1, ownMask = -1, peerMask = -1;
    std::vector<int> peerDeckCards;
    void beginForts()
    {
        if (ownDeck < 0 || peerDeck < 0 || f)
            return;
        f = std::make_unique<R::Forts::Table>();
        f->NewGame(gameRoundSeed(seed, round), ownDeck, peerDeck, R::Forts::Levels - 1, first,
                   nullptr, peerDeckCards.empty() ? nullptr : &peerDeckCards, swapped, true);
    }
    void redrawForts()
    {
        if (f && ownMask >= 0 && peerMask >= 0 && f->Now() == R::Forts::Phase::Redraw)
            f->RedrawBoth(unsigned(ownMask), unsigned(peerMask));
    }
};
GameTable::GameTable(int game, int first, unsigned seed, bool swapped, int round)
    : d(std::make_unique<Impl>())
{
    if (game < 1 || game > 11 || first < 0 || first > 1)
        throw std::invalid_argument("unknown visit game");
    d->game = game;
    d->first = (first + round) % 2;
    d->round = round;
    d->seed = seed;
    d->swapped = swapped;
    auto deal = gameRoundSeed(seed, round);
    switch (game)
    {
    case 1:
        d->o = std::make_unique<R::Othello::Table>();
        d->o->NewGame(deal, 1, d->first);
        break;
    case 2:
        d->g = std::make_unique<R::Gomoku::Table>();
        d->g->NewGame(deal, 1, d->first);
        break;
    case 3:
        d->s = std::make_unique<R::Shogi::Table>();
        d->s->NewGame(deal, 1, d->first, .01);
        break;
    case 4:
        d->c = std::make_unique<R::Chess::Table>();
        d->c->NewGame(deal, 1, d->first == 0 ? R::Chess::White : R::Chess::Black, .01);
        break;
    case 5:
        d->p = std::make_unique<R::Poker::Table>();
        d->p->NewGame(deal, 1, swapped);
        break;
    case 6:
        d->r = std::make_unique<R::GinRummy::Table>();
        d->r->NewGame(deal, 1, swapped);
        break;
    case 7:
        d->page = std::make_unique<R::PageOne::Table>();
        d->page->NewGame(deal, 1, swapped);
        break;
    case 8:
        d->old = std::make_unique<R::OldMaid::Table>();
        d->old->NewGame(deal, R::OldMaid::Side(d->first), swapped);
        break;
    case 9:
        d->h = std::make_unique<R::Hanafuda::Table>();
        d->h->NewGame(deal, 1, swapped, true);
        break;
    case 11:
        d->m = std::make_unique<R::Mahjong::Table>();
        d->m->NewGame(deal, 1, swapped, true);
        break;
    }
    advance();
}
GameTable::~GameTable() = default;
void GameTable::advance(bool nextRound)
{
    if (d->p)
    {
        if (nextRound && d->p->Now() == R::Poker::Phase::HandOver)
            d->p->NextHand();
        for (int deal = 0; deal < 8 && d->p->Now() == R::Poker::Phase::Dealing; ++deal)
            d->p->Step();
    }
    if (d->r)
    {
        if (nextRound && d->r->Now() == R::GinRummy::Phase::HandOver)
            d->r->NextHand();
        if (d->r->Now() == R::GinRummy::Phase::Dealing)
            d->r->Step();
    }
    if (d->page)
    {
        if (nextRound && d->page->Now() == R::PageOne::Phase::HandOver)
            d->page->NextHand();
        if (d->page->Now() == R::PageOne::Phase::Dealing)
            d->page->Step();
    }
    if (nextRound && d->h && d->h->Now() == R::Hanafuda::Phase::RoundOver)
        d->h->NextRound();
    if (d->m)
        for (int automatic = 0; automatic < 3; ++automatic)
        {
            if (nextRound && d->m->Now() == R::Mahjong::Phase::RoundOver)
                d->m->NextRound();
            if (d->m->Now() == R::Mahjong::Phase::HerTurn && !d->m->HerCallAwaited() &&
                !d->m->HerTurnDrawn())
                d->m->Step();
            else
                break;
        }
}
QVector<GameAction> GameTable::actions() const
{
    QVector<GameAction> out;
    auto add = [&](QString label, QByteArray b, int from = -1, int to = -1) {
        out.push_back({std::move(label), std::move(b), from, to});
    };
    if (d->o && d->o->Now() == R::Othello::Phase::YourMove)
        for (int at : d->o->Legal())
            add(gameText("下 ", "Play ") + square(at, 8), pack({63 - at}), -1, at);
    if (d->g && d->g->Now() == R::Gomoku::Phase::YourMove)
        for (int at = 0; at < R::Gomoku::Points; ++at)
            if (d->g->CanPlay(at))
                add(gameText("下 ", "Play ") + square(at, 15), pack({at}), -1, at);
    if (d->s && d->s->Now() != R::Shogi::Phase::GameOver)
    {
        if (d->s->Now() == R::Shogi::Phase::YourMove)
        {
            std::vector<R::Shogi::Move> legal;
            d->s->Board().Legal(legal);
            for (auto a : legal)
                add(QString(gameText("走子 %1 → %2%3", "Play %1 → %2%3"))
                        .arg(a.from >= 0 ? square(a.from, 9)
                                         : gameText("打入 ", "drop ") + shogiName(a.drop),
                             square(a.to, 9), a.promote ? gameText("（升变）", " (promote)") : ""),
                    pack({a.from + 1, a.to, a.drop, a.promote}), a.from, a.to);
        }
        add(gameText("认输", "Resign"), pack({255}));
    }
    if (d->c && d->c->Now() == R::Chess::Phase::YourMove)
    {
        std::vector<R::Chess::Move> legal;
        d->c->Board().Legal(legal);
        for (auto a : legal)
            add(QString(gameText("走子 %1 → %2%3", "Play %1 → %2%3"))
                    .arg(chessSquare(a.from), chessSquare(a.to),
                         a.promote ? " = " + chessName(a.promote, 0) : ""),
                pack({a.from, a.to, a.promote}), a.from, a.to);
    }
    if (d->p && d->p->Now() == R::Poker::Phase::YourTurn)
    {
        auto &t = *d->p;
        add(t.ToCall(0) > 0
                ? gameText("过牌／跟注 ", "Check / call ") + QString::number(t.ToCall(0))
                : gameText("过牌", "Check"),
            pack({2, 0, 0}));
        if (t.ToCall(0) > 0)
            add(gameText("弃牌", "Fold"), pack({1, 0, 0}));
        if (t.CanRaise(0))
        {
            QVector<int> amounts = {
                t.MinRaiseTo(0), std::clamp(t.BetOf(0) + t.Pot(), t.MinRaiseTo(0), t.MaxRaiseTo(0)),
                t.MaxRaiseTo(0)};
            for (int n : amounts)
                add(gameText("加注至 ", "Raise to ") + QString::number(n), pack({3, n, n >> 8}));
        }
    }
    if (d->r)
    {
        auto &t = *d->r;
        if (t.Now() == R::GinRummy::Phase::YourDraw)
        {
            if (t.CanTakeDiscard())
                add(gameText("取弃牌 ", "Take discard ") + playingCardName(t.Top()), pack({2, 0}));
            if (t.CanDrawStock())
                add(gameText("摸牌", "Draw stock"), pack({1, 0}));
            if (t.InOffer())
                add(gameText("跳过首张明牌", "Pass first offer"), pack({3, 0}));
        }
        if (t.Now() == R::GinRummy::Phase::YourDiscard)
            for (int card : t.HandOf(0))
            {
                if (t.CanDiscard(card))
                    add(gameText("弃牌 ", "Discard ") + playingCardName(card), pack({4, card}));
                if (t.CanKnockWith(card))
                    add(gameText("敲牌并弃掉 ", "Knock with ") + playingCardName(card),
                        pack({5, card}));
            }
    }
    if (d->page)
    {
        auto &t = *d->page;
        if (t.Now() == R::PageOne::Phase::YourTurn || t.Now() == R::PageOne::Phase::YourDrawn)
        {
            for (int card : t.HandOf(0))
                if (t.CanPlay(card))
                {
                    if (R::PageOne::IsWild(card))
                        for (int suit = 0; suit < 4; ++suit)
                            add(gameText("下 ", "Play ") + playingCardName(card) +
                                    gameText(" · 花色 ", " · suit ") +
                                    playingCardName(suit * 13).right(1) +
                                    gameText(" · 喊“Page One”", " · Page One"),
                                pack({1, card, suit + 1, 1}));
                    else
                        add(gameText("下 ", "Play ") + playingCardName(card) +
                                gameText(" · 喊“Page One”", " · Page One"),
                            pack({1, card, 0, 1}));
                }
            if (t.CanDraw())
                add(gameText("摸牌", "Draw"), pack({2, 0, 0, 0}));
            if (t.CanKeep())
                add(gameText("保留摸到的牌", "Keep drawn card"), pack({3, 0, 0, 0}));
            if (t.CanCatch(0))
                add(gameText("指出对手忘喊 Page One", "Catch missing Page One"),
                    pack({4, 0, 0, 0}));
        }
    }
    if (d->old && d->old->Now() == R::OldMaid::Phase::YourDraw)
    {
        int index = 0;
        for (int card : d->old->Hand(R::OldMaid::Her))
            add(gameText("抽取对手第几张牌：", "Draw opponent card ") + QString::number(++index),
                pack({card}));
    }
    if (d->h)
    {
        auto &t = *d->h;
        switch (t.Now())
        {
        case R::Hanafuda::Phase::YourPlay:
            for (int card : t.Of(0).hand)
                add(gameText("下 ", "Play ") + QString::fromWCharArray(R::Hanafuda::CardName(card)),
                    pack({1, card}));
            break;
        case R::Hanafuda::Phase::YourPick:
        case R::Hanafuda::Phase::YourDrawPick:
            for (int at : t.Matches(t.Pending()))
                add(gameText("拿取 ", "Take ") +
                        QString::fromWCharArray(R::Hanafuda::CardName(t.Field()[at])),
                    pack({4, at}));
            break;
        case R::Hanafuda::Phase::YourDraw:
            add(gameText("摸牌", "Draw"), pack({2, 0}));
            break;
        case R::Hanafuda::Phase::YourKoi:
            add(gameText("结束本轮并计分", "Stop and score"), pack({3, 0}));
            add(gameText("继续（こいこい）", "Koi-koi (continue)"), pack({3, 1}));
            break;
        default:
            break;
        }
    }
    if (d->game == 10)
    {
        if (d->ownDeck < 0)
        {
            for (int n = 0; n < 3; ++n)
                add(gameText("选择牌组：", "Choose ") +
                        QString::fromWCharArray(R::Forts::DeckName(n, true)),
                    pack({1, n, 0}));
        }
        else if (d->f)
        {
            auto &t = *d->f;
            if (t.Now() == R::Forts::Phase::Redraw && d->ownMask < 0)
                for (int mask = 0; mask < 16; ++mask)
                {
                    QStringList changed;
                    for (int bit = 0; bit < 4; ++bit)
                        if (mask & (1 << bit))
                            changed << QString::number(bit + 1);
                    add(mask ? gameText("换掉第几张手牌：", "Redraw hand cards ") +
                                   changed.join(", ")
                             : gameText("保留全部手牌", "Keep all cards"),
                        pack({2, mask}));
                }
            if (t.Now() == R::Forts::Phase::Yours)
                for (const auto &a : t.Actions())
                {
                    QString label;
                    switch (a.kind)
                    {
                    case R::Forts::ActionKind::End:
                        label = gameText("结束回合", "End turn");
                        break;
                    case R::Forts::ActionKind::Offer:
                        label = gameText("献祭第几张手牌：", "Offer hand card ") +
                                QString::number(a.hand + 1);
                        break;
                    case R::Forts::ActionKind::Spare:
                        label = gameText("使用备用魔力", "Use spare magic");
                        break;
                    case R::Forts::ActionKind::Play:
                        label = gameText("下 ", "Play ") +
                                QString::fromWCharArray(
                                    R::Forts::CardOf(t.Board().side[0].hand[a.hand]).nameEn) +
                                gameText(" · 堡垒 ", " at fort ") + QString::number(a.fort + 1);
                        if (a.target >= 0)
                            label += gameText(" · 目标 ", " · target ") + QString::number(a.target);
                        if (a.dest >= 0)
                            label += " → " + QString::number(a.dest + 1);
                        break;
                    case R::Forts::ActionKind::Move:
                        label =
                            QString(gameText("将单位 %1 移到堡垒 %2", "Move unit %1 to fort %2"))
                                .arg(a.unit)
                                .arg(a.dest + 1);
                        break;
                    case R::Forts::ActionKind::Attack:
                        label = QString(gameText("用单位 %2 攻击单位 %1", "Attack unit %1 with %2"))
                                    .arg(a.target)
                                    .arg(a.unit);
                        break;
                    }
                    add(label, fortMove(a));
                }
        }
    }
    if (d->m)
    {
        auto &t = *d->m;
        if (t.Now() == R::Mahjong::Phase::YourTurn)
        {
            const auto &seat = t.Of(0);
            const auto riichi = t.RiichiDiscards();
            for (int i = 0; i < int(seat.hand.size()) + int(seat.hasDrawn); ++i)
            {
                bool drawn = i == int(seat.hand.size());
                if (seat.riichi && !drawn)
                    continue;
                auto p = drawn ? seat.drawn : seat.hand[i];
                add(gameText("弃牌 ", "Discard ") + tileName(p.kind) +
                        (p.red ? gameText("（赤牌）", " (red)") : "") +
                        (drawn ? gameText("（刚摸到）", " (drawn)") : ""),
                    pack({1, p.kind, p.red, drawn, 0}));
                if (std::find(riichi.begin(), riichi.end(), i) != riichi.end())
                    add(gameText("立直并弃牌 ", "Riichi · discard ") + tileName(p.kind),
                        pack({1, p.kind, p.red, drawn, 1}));
            }
            if (t.CanTsumo())
                add(gameText("自摸", "Tsumo"), pack({2, 0, 0, 0, 0}));
            for (int kind : t.KanKinds())
                add(gameText("杠 ", "Kan ") + tileName(kind), pack({3, kind, 0, 0, 0}));
        }
        if (t.Now() == R::Mahjong::Phase::YourCall)
        {
            if (t.CanRon())
                add(gameText("荣和", "Ron"), pack({4, 0, 0, 0, 0}));
            if (t.CanPon())
                add(gameText("碰", "Pon"), pack({5, 0, 0, 0, 0}));
            if (t.CanOpenKan())
                add(gameText("明杠", "Open kan"), pack({6, 0, 0, 0, 0}));
            add(gameText("跳过", "Pass"), pack({7, 0, 0, 0, 0}));
        }
    }
    return out;
}
bool GameTable::play(const QByteArray &b)
{
    const auto legal = actions();
    if (std::none_of(legal.begin(), legal.end(), [&](const auto &a) { return a.bytes == b; }))
        return false;
    switch (d->game)
    {
    case 1:
        d->o->Play(63 - byte(b, 0));
        break;
    case 2:
        d->g->Play(byte(b, 0));
        break;
    case 3:
        if (b.size() == 1)
            d->s->Resign(0);
        else
            d->s->Play({byte(b, 0) - 1, byte(b, 1), byte(b, 2), byte(b, 3) != 0});
        break;
    case 4:
        d->c->Play({byte(b, 0), byte(b, 1), byte(b, 2)});
        break;
    case 5:
        if (byte(b, 0) == 1)
            d->p->Fold();
        else if (byte(b, 0) == 2)
            d->p->CheckCall();
        else
            d->p->RaiseTo(byte(b, 1) | (byte(b, 2) << 8));
        break;
    case 6:
        switch (byte(b, 0))
        {
        case 1:
            d->r->DrawStock();
            break;
        case 2:
            d->r->TakeDiscard();
            break;
        case 3:
            d->r->Pass();
            break;
        default:
            d->r->Discard(byte(b, 1), byte(b, 0) == 5);
            break;
        }
        break;
    case 7:
        switch (byte(b, 0))
        {
        case 1:
            d->page->Play(byte(b, 1), byte(b, 2) - 1, byte(b, 3) != 0);
            break;
        case 2:
            d->page->Draw();
            break;
        case 3:
            d->page->Keep();
            break;
        case 4:
            d->page->Catch(0);
            break;
        }
        break;
    case 8: {
        const auto &hand = d->old->Hand(R::OldMaid::Her);
        auto at = std::find(hand.begin(), hand.end(), byte(b, 0));
        d->old->Draw(int(at - hand.begin()));
        break;
    }
    case 9:
        switch (byte(b, 0))
        {
        case 1: {
            const auto &hand = d->h->Of(0).hand;
            auto at = std::find(hand.begin(), hand.end(), byte(b, 1));
            d->h->Play(int(at - hand.begin()));
            break;
        }
        case 2:
            d->h->Draw();
            break;
        case 3:
            d->h->Koi(byte(b, 1) != 0);
            break;
        case 4:
            d->h->Pick(byte(b, 1));
            break;
        }
        break;
    case 10:
        if (byte(b, 0) == 1)
        {
            d->ownDeck = byte(b, 1);
            d->beginForts();
        }
        else if (byte(b, 0) == 2)
        {
            d->ownMask = byte(b, 1);
            d->redrawForts();
        }
        else
        {
            for (auto a : d->f->Actions())
                if (fortMove(a) == b)
                {
                    d->f->Do(a);
                    break;
                }
        }
        break;
    case 11:
        switch (byte(b, 0))
        {
        case 1: {
            const auto &seat = d->m->Of(0);
            int index = int(seat.hand.size());
            if (!byte(b, 3))
                for (int i = 0; i < int(seat.hand.size()); ++i)
                    if (seat.hand[i].kind == byte(b, 1) && seat.hand[i].red == bool(byte(b, 2)))
                    {
                        index = i;
                        break;
                    }
            d->m->Discard(index, byte(b, 4) != 0);
            break;
        }
        case 2:
            d->m->Tsumo();
            break;
        case 3:
            d->m->Kan(byte(b, 1));
            break;
        case 4:
            d->m->Ron();
            break;
        case 5:
            d->m->Pon();
            break;
        case 6:
            d->m->OpenKan();
            break;
        case 7:
            d->m->Pass();
            break;
        }
        break;
    }
    return true;
}
bool GameTable::receive(const QByteArray &b)
{
    if (b.isEmpty() || b.size() > 64)
        return false;
    switch (d->game)
    {
    case 1:
        return b.size() == 1 && byte(b, 0) < 64 && d->o->PlayHers(63 - byte(b, 0));
    case 2:
        return b.size() == 1 && byte(b, 0) < R::Gomoku::Points &&
               d->g->PlayHers(R::Gomoku::Points - 1 - byte(b, 0));
    case 3:
        if (b.size() == 1 && byte(b, 0) == 255 && d->s->Now() != R::Shogi::Phase::GameOver)
        {
            d->s->Resign(1);
            return true;
        }
        if (b.size() != 4 || byte(b, 0) > 81 || byte(b, 1) >= 81 || byte(b, 2) >= 8 ||
            byte(b, 3) > 1)
            return false;
        return d->s->PlayHers(
            {byte(b, 0) == 0 ? -1 : 81 - byte(b, 0), 80 - byte(b, 1), byte(b, 2), byte(b, 3) != 0});
    case 4:
        return b.size() == 3 && byte(b, 0) < 64 && byte(b, 1) < 64 && byte(b, 2) <= 6 &&
               d->c->PlayHers({byte(b, 0), byte(b, 1), byte(b, 2)});
    case 5:
        if (b.size() != 3 || byte(b, 0) < 1 || byte(b, 0) > 3)
            return false;
        return d->p->PlayHers(byte(b, 0) == 1   ? R::Poker::Did::Fold
                              : byte(b, 0) == 2 ? R::Poker::Did::Call
                                                : R::Poker::Did::Raise,
                              byte(b, 1) | (byte(b, 2) << 8));
    case 6:
        return b.size() == 2 && byte(b, 0) >= 1 && byte(b, 0) <= 5 && byte(b, 1) < 52 &&
               d->r->PlayHers(byte(b, 0), byte(b, 1));
    case 7:
        return b.size() == 4 && byte(b, 0) >= 1 && byte(b, 0) <= 4 && byte(b, 1) < 54 &&
               byte(b, 2) <= 4 && byte(b, 3) <= 1 &&
               d->page->PlayHers(byte(b, 0), byte(b, 1), byte(b, 2) - 1, byte(b, 3) != 0);
    case 8:
        return b.size() == 1 && byte(b, 0) <= 53 && byte(b, 0) != 52 &&
               d->old->PlayHers(byte(b, 0));
    case 9:
        if (b.size() != 2 || byte(b, 0) < 1 || byte(b, 0) > 4 ||
            (byte(b, 0) == 1 && byte(b, 1) >= 48) || (byte(b, 0) == 3 && byte(b, 1) > 1))
            return false;
        return d->h->PlayHers(byte(b, 0), byte(b, 1));
    case 10:
        if (b.size() >= 3 && byte(b, 0) == 1)
        {
            if (d->peerDeck >= 0 || byte(b, 1) >= 3 || byte(b, 2) > 30 ||
                b.size() != 3 + byte(b, 2) ||
                (byte(b, 2) > 0 && byte(b, 1) != R::Forts::CollectedDeck))
                return false;
            std::vector<int> deck;
            for (int i = 3; i < b.size(); ++i)
            {
                int card = byte(b, i);
                if (card >= R::Forts::CardKinds() || R::Forts::CardOf(card).faction < 0)
                    return false;
                deck.push_back(card);
            }
            d->peerDeck = byte(b, 1);
            d->peerDeckCards = std::move(deck);
            d->beginForts();
            return true;
        }
        if (b.size() == 2 && byte(b, 0) == 2)
        {
            if (!d->f || d->f->Now() != R::Forts::Phase::Redraw || d->peerMask >= 0 ||
                byte(b, 1) >> d->f->Board().side[1].handSize)
                return false;
            d->peerMask = byte(b, 1);
            d->redrawForts();
            return true;
        }
        if (b.size() == 9 && byte(b, 0) == 3 && d->f && d->f->Now() == R::Forts::Phase::Hers)
        {
            for (auto a : d->f->Actions())
                if (fortMove(a) == b)
                {
                    d->f->Do(a);
                    return true;
                }
        }
        return false;
    case 11:
        if (b.size() != 5 || byte(b, 0) < 1 || byte(b, 0) > 7 || byte(b, 1) >= 34 ||
            byte(b, 2) > 1 || byte(b, 3) > 1 || byte(b, 4) > 1)
            return false;
        if (byte(b, 0) == 7 && !d->m->HerCallAwaited())
            return false;
        return d->m->PlayHers(byte(b, 0), byte(b, 1), byte(b, 2) != 0, byte(b, 3) != 0,
                              byte(b, 4) != 0);
    }
    return false;
}
GameView GameTable::view() const
{
    GameView v;
    v.first = d->first;
    auto add = [&](QString text, int owner = -1) { v.cells.push_back({std::move(text), owner}); };
    if (d->o)
    {
        auto &t = *d->o;
        v.columns = 8;
        v.moves = t.Moves();
        v.over = t.Now() == R::Othello::Phase::GameOver;
        v.winner = t.Winner();
        for (int i = 0; i < 64; ++i)
            add(t.At(i) < 0 ? QString() : QStringLiteral("●"), t.At(i));
        v.status = QString(gameText("你 %1 枚 · 对手 %2 枚", "You %1 · opponent %2"))
                       .arg(t.Count(0))
                       .arg(t.Count(1));
    }
    if (d->g)
    {
        auto &t = *d->g;
        v.columns = 15;
        v.moves = t.Moves();
        v.over = t.Now() == R::Gomoku::Phase::GameOver;
        v.winner = t.Winner();
        for (int i = 0; i < 225; ++i)
            add(t.At(i) < 0 ? QString() : QStringLiteral("●"), t.At(i));
        v.status =
            gameText("采用连珠规则：黑方禁止三三、四四和长连。",
                     "Renju rules: black cannot make double-three, double-four or overline.");
    }
    if (d->s)
    {
        auto &t = *d->s;
        v.columns = 9;
        v.moves = t.Moves();
        v.over = t.Now() == R::Shogi::Phase::GameOver;
        v.winner = t.Winner();
        for (int i = 0; i < 81; ++i)
            add(shogiName(t.Board().KindAt(i)), t.Board().OwnerAt(i));
        QStringList hands;
        for (int k = 1; k < 8; ++k)
            if (t.Board().Hand(0, k))
                hands << shogiName(k) + " ×" + QString::number(t.Board().Hand(0, k));
        v.status = gameText("持驹：", "Hand: ") + hands.join(" · ") +
                   (t.InCheck() ? gameText(" · 将军", " · Check") : "");
    }
    if (d->c)
    {
        auto &t = *d->c;
        v.columns = 8;
        v.moves = t.Moves();
        v.over = t.Now() == R::Chess::Phase::GameOver;
        v.winner = t.Winner();
        for (int i = 0; i < 64; ++i)
        {
            int col = t.Board().ColourAt(i);
            add(chessName(t.Board().KindAt(i), col), col < 0 ? -1 : t.WhoHas(col));
        }
        v.status =
            t.InCheck()
                ? gameText("将军", "Check")
                : gameText(
                      "白方先走；支持升变、王车易位和吃过路兵。",
                      "White moves first; promotion, castling and en passant follow chess rules.");
    }
    if (d->p)
    {
        auto &t = *d->p;
        v.moves = t.Moves();
        v.over = t.Now() == R::Poker::Phase::GameOver;
        v.hand = cards(t.Holes()[0]);
        v.peerCount = int(t.Holes()[1].size());
        if (t.HerCardsShown())
            v.peerCards = cards(t.Holes()[1]);
        v.field = cards(t.Board());
        v.winner = t.Chips(0) > t.Chips(1) ? 0 : t.Chips(0) < t.Chips(1) ? 1 : -1;
        v.status = QString(gameText("第 %1 局 · 筹码 %2 / %3 · 底池 %4 · 下注 %5 / %6",
                                    "Hand %1 · chips %2 / %3 · pot %4 · bets %5 / %6"))
                       .arg(t.Hand())
                       .arg(t.Chips(0))
                       .arg(t.Chips(1))
                       .arg(t.Pot())
                       .arg(t.BetOf(0))
                       .arg(t.BetOf(1));
    }
    if (d->r)
    {
        auto &t = *d->r;
        v.moves = t.Moves();
        v.over = t.Now() == R::GinRummy::Phase::GameOver;
        v.hand = cards(t.HandOf(0));
        v.peerCount = int(t.HandOf(1).size());
        v.field = cards(t.Discards());
        if (t.Now() == R::GinRummy::Phase::HandOver || v.over)
            v.peerCards = cards(t.HandOf(1));
        v.winner = t.Score(0) > t.Score(1) ? 0 : t.Score(0) < t.Score(1) ? 1 : -1;
        v.status = QString(gameText("第 %1 局 · 得分 %2 / %3 · 牌堆 %4 · 目标 100 分",
                                    "Hand %1 · score %2 / %3 · stock %4 · target 100"))
                       .arg(t.HandNumber())
                       .arg(t.Score(0))
                       .arg(t.Score(1))
                       .arg(t.Stock().size());
    }
    if (d->page)
    {
        auto &t = *d->page;
        v.moves = t.Moves();
        v.over = t.Now() == R::PageOne::Phase::GameOver;
        v.hand = cards(t.HandOf(0));
        v.peerCount = int(t.HandOf(1).size());
        if (t.Top() >= 0)
            v.field = {t.Top()};
        v.winner = t.Score(0) > t.Score(1) ? 0 : t.Score(0) < t.Score(1) ? 1 : -1;
        v.status = QString(gameText("第 %1 局 · 得分 %2 / %3 · 花色 %4 · 罚摸 %5 · 牌堆 %6",
                                    "Hand %1 · score %2 / %3 · suit %4 · penalty %5 · stock %6"))
                       .arg(t.HandNumber())
                       .arg(t.Score(0))
                       .arg(t.Score(1))
                       .arg(playingCardName(t.Suit() * 13).right(1))
                       .arg(t.Penalty())
                       .arg(t.Stock().size());
    }
    if (d->old)
    {
        auto &t = *d->old;
        v.moves = t.Moves();
        v.over = t.Now() == R::OldMaid::Phase::GameOver;
        v.hand = cards(t.Hand(R::OldMaid::You));
        v.peerCount = int(t.Hand(R::OldMaid::Her).size());
        if (v.over)
            v.peerCards = cards(t.Hand(R::OldMaid::Her));
        v.field = cards(t.Discards());
        v.winner = 1 - int(t.Loser());
        v.status = QString(gameText("已抽牌 %1 次 · 弃掉 %2 对 · 最后持鬼牌者输",
                                    "Draws %1 · pairs discarded %2 · the Joker loses"))
                       .arg(t.Draws())
                       .arg(t.Discards().size() / 2);
    }
    if (d->h)
    {
        auto &t = *d->h;
        v.moves = t.Moves();
        v.over = t.Now() == R::Hanafuda::Phase::GameOver;
        v.hand = cards(t.Of(0).hand);
        v.peerCount = int(t.Of(1).hand.size());
        v.field = cards(t.Field());
        v.winner = t.Of(0).score > t.Of(1).score ? 0 : t.Of(0).score < t.Of(1).score ? 1 : -1;
        for (int who = 0; who < 2; ++who)
        {
            QStringList captured;
            for (int card : t.Of(who).taken)
                captured << QString::fromWCharArray(R::Hanafuda::CardName(card));
            add((who == 0 ? gameText("你收集的牌：", "Your captures: ")
                          : gameText("对手收集的牌：", "Opponent captures: ")) +
                    captured.join(" · "),
                who);
        }
        v.status = QString(gameText("第 %1 / 12 月 · 得分 %2 / %3 · 牌堆 %4",
                                    "Month %1 / 12 · score %2 / %3 · pile %4"))
                       .arg(t.Round())
                       .arg(t.Of(0).score)
                       .arg(t.Of(1).score)
                       .arg(t.PileLeft());
    }
    if (d->game == 10)
    {
        if (!d->f)
        {
            v.status =
                gameText("选择牌组，等待双方准备。", "Choose a deck; waiting for both players.");
        }
        else
        {
            auto &t = *d->f;
            const auto &st = t.Board();
            v.over = t.Now() == R::Forts::Phase::Over;
            v.moves = st.turns;
            v.winner = st.winner == 2 ? -1 : st.winner;
            for (int i = 0; i < st.side[0].handSize; ++i)
                v.hand.push_back(st.side[0].hand[i]);
            v.peerCount = st.side[1].handSize;
            v.columns = 3;
            for (int who : {1, 0})
                for (int fort = 0; fort < 3; ++fort)
                {
                    QStringList units;
                    for (int i = 0; i < st.side[who].count[fort]; ++i)
                    {
                        const auto &u = st.side[who].units[fort][i];
                        units << QString("#%1 %2 %3/%4%5")
                                     .arg(u.uid)
                                     .arg(QString::fromWCharArray(R::Forts::CardOf(u.card).nameEn))
                                     .arg(u.attack)
                                     .arg(u.health)
                                     .arg(u.ready ? gameText(" 可行动", " ready") : "");
                    }
                    add(QString(gameText("堡垒 %1（%2 分）\n", "Fort %1 (%2 pt)\n"))
                                .arg(fort + 1)
                                .arg(R::Forts::FortValue[fort]) +
                            units.join("\n"),
                        who);
                }
            v.status = QString(gameText("第 %1 回合 · 得分 %2 / %3 · 魔力 %4 / %5 · 目标 8 分",
                                        "Turn %1 · score %2 / %3 · magic %4 / %5 · target 8"))
                           .arg(st.turns)
                           .arg(st.side[0].score)
                           .arg(st.side[1].score)
                           .arg(st.side[0].magic)
                           .arg(st.side[1].magic);
        }
    }
    if (d->m)
    {
        auto &t = *d->m;
        v.over = t.Now() == R::Mahjong::Phase::GameOver;
        const auto &own = t.Of(0);
        for (auto p : own.hand)
            v.hand.push_back(p.kind + (p.red ? 34 : 0));
        if (own.hasDrawn)
            v.hand.push_back(own.drawn.kind + (own.drawn.red ? 34 : 0));
        const auto &peer = t.Of(1);
        v.peerCount = int(peer.hand.size()) + int(peer.hasDrawn);
        v.winner = own.points > peer.points ? 0 : own.points < peer.points ? 1 : -1;
        for (int who : {1, 0})
        {
            QStringList river, melds;
            for (const auto &p : t.Of(who).river)
                river << tileName(p.piece.kind) + (p.sideways ? "*" : "");
            for (const auto &meld : t.Of(who).melds)
                melds << tileName(meld.tile) + " ×" +
                             (meld.kind == R::Mahjong::MeldKind::Kan ||
                                      meld.kind == R::Mahjong::MeldKind::ClosedKan
                                  ? "4"
                                  : "3");
            add((who == 0 ? gameText("你的牌河：", "Your river: ")
                          : gameText("对手的牌河：", "Opponent river: ")) +
                    river.join(" ") + gameText("\n副露：", "\nMelds: ") + melds.join(" · "),
                who);
            v.moves += int(t.Of(who).river.size());
        }
        v.field = cards(t.Dora());
        v.status = QString(gameText("第 %1 局 · 点数 %2 / %3 · 牌山 %4 · %5 本场%6",
                                    "Round %1 · points %2 / %3 · wall %4 · honba %5%6"))
                       .arg(t.RoundNumber())
                       .arg(own.points)
                       .arg(peer.points)
                       .arg(t.WallLeft())
                       .arg(t.Honba())
                       .arg(own.riichi ? gameText(" · 立直", " · Riichi") : "");
    }
    v.betweenRounds = (d->p && d->p->Now() == R::Poker::Phase::HandOver) ||
                      (d->r && d->r->Now() == R::GinRummy::Phase::HandOver) ||
                      (d->page && d->page->Now() == R::PageOne::Phase::HandOver) ||
                      (d->h && d->h->Now() == R::Hanafuda::Phase::RoundOver) ||
                      (d->m && d->m->Now() == R::Mahjong::Phase::RoundOver);
    if (v.betweenRounds)
        v.status += gameText(" · 本局结束", " · Hand finished");
    if (v.over)
        v.status += " · " + QString(v.winner == 0   ? gameText("你赢了", "You won")
                                    : v.winner == 1 ? gameText("对手赢了", "Opponent won")
                                                    : gameText("平局", "Draw"));
    return v;
}
} // namespace mmp::qtapp
