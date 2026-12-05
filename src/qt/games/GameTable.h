// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QByteArray>
#include <QString>
#include <QVector>
#include <memory>
namespace mmp::qtapp
{
struct GameAction
{
    QString label;
    QByteArray bytes;
    int from = -1, to = -1;
};
struct GameCell
{
    QString text;
    int owner = -1;
};
struct GameView
{
    int columns = 0, first = 0, moves = 0, winner = -1;
    QVector<GameCell> cells;
    QVector<int> hand, field, peerCards;
    int peerCount = 0;
    QString status;
    bool over = false, betweenRounds = false;
};
// The table exposes only information a player may see. Actions carry the upstream wire body.
class GameTable final
{
  public:
    GameTable(int game, int first, unsigned seed, bool swapped, int round = 0);
    ~GameTable();
    QVector<GameAction> actions() const;
    GameView view() const;
    bool play(const QByteArray &);
    bool receive(const QByteArray &);
    void advance(bool nextRound = true);

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
unsigned sharedGameSeed(unsigned inviter, unsigned accepter);
unsigned gameRoundSeed(unsigned seed, int round);
QString gameTitle(int game);
QString gameText(const char *chinese, const char *english);
QString playingCardName(int card);
} // namespace mmp::qtapp
