// SPDX-License-Identifier: MIT
#pragma once
#include "ConversationNetwork.hpp"
#include <QAudioOutput>
#include <QBuffer>
#include <QMediaPlayer>
#include <array>
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
#include <QAudioBufferOutput>
#endif
namespace mmp::qtapp
{
class ConversationVoice final : public QObject
{
  public:
    explicit ConversationVoice(ConversationNetwork &);
    ~ConversationVoice() override;
    void synthesize(QString endpoint, int speaker, double strength, const QString &text);
    void synthesizeFiles(QString folder, int speaker, QString text);
    void play(QByteArray);
    static void decodeAudio(QByteArray bytes, QObject *owner,
                            std::function<void(QByteArray, QString)> done);
    void stop();
    bool active() const
    {
        return waiting || player.playbackState() == QMediaPlayer::PlayingState;
    }
    bool waitingForAudio() const
    {
        return waiting;
    }
    std::array<float, 6> mouth() const;
    double fraction() const;
    QString error;

  private:
    ConversationNetwork &net;
    QAudioOutput output;
    QMediaPlayer player;
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    QAudioBufferOutput samples;
#endif
    QBuffer buffer;
    QList<std::pair<double, int>> morae;
    quint64 generation = 0;
    bool waiting = false;
    float amplitude = 0;
    void alignUntimedMorae(const QByteArray &);
    void readMorae(const QJsonObject &);
    void start(QByteArray);
};
} // namespace mmp::qtapp
