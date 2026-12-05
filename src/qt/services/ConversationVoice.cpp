// SPDX-License-Identifier: MIT
#include "ConversationVoice.hpp"
#include "../../VoicevoxCore.hpp"
#include <QAudioBuffer>
#include <QAudioDecoder>
#include <QDataStream>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>
#include <QUrlQuery>
#include <QtConcurrent/QtConcurrentRun>
#include <QtEndian>
#include <cmath>
#include <cstring>
namespace mmp::qtapp
{
ConversationVoice::ConversationVoice(ConversationNetwork &network) : net(network)
{
    player.setAudioOutput(&output);
    connect(&player, &QMediaPlayer::durationChanged, this, [this](qint64 length) {
        if (length > 600000)
        {
            player.stop();
            waiting = false;
            error = QStringLiteral("The audio is over ten minutes.");
        }
    });
    connect(&player, &QMediaPlayer::mediaStatusChanged, this,
            [this](QMediaPlayer::MediaStatus status) {
                if (status == QMediaPlayer::LoadedMedia || status == QMediaPlayer::BufferedMedia ||
                    status == QMediaPlayer::EndOfMedia)
                    waiting = false;
            });
    connect(&player, &QMediaPlayer::errorOccurred, this,
            [this](QMediaPlayer::Error, QString message) {
                error = message;
                waiting = false;
            });
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    player.setAudioBufferOutput(&samples);
    connect(&samples, &QAudioBufferOutput::audioBufferReceived, this,
            [this](const QAudioBuffer &b) {
                const auto format = b.format();
                const int size = format.bytesPerSample();
                if (!size || !b.sampleCount())
                    return;
                double power = 0;
                const auto *data = b.constData<char>();
                for (int i = 0; i < b.sampleCount(); ++i)
                {
                    float v = format.normalizedSampleValue(data + i * size);
                    power += double(v) * v;
                }
                amplitude = float(std::clamp(std::sqrt(power / b.sampleCount()) * 3., 0., 1.));
            });
#endif
}
ConversationVoice::~ConversationVoice()
{
    stop();
}
void ConversationVoice::stop()
{
    ++generation;
    waiting = false;
    amplitude = 0;
    morae.clear();
    error.clear();
    player.stop();
    player.setSource({});
    buffer.close();
}
// VOICEVOX-compatible engines may return a query with the syllables but no durations
// (AivisSpeech). Use the original 10 ms RMS gate to place them in voiced spans.
void ConversationVoice::alignUntimedMorae(const QByteArray &wav)
{
    if (morae.empty() || morae.back().first - morae.front().first > .011 || !wav.startsWith("RIFF"))
        return;
    int channels = 0, rate = 0;
    QByteArrayView pcm;
    for (qsizetype pos = 12; pos <= wav.size() - 8;)
    {
        const char *chunk = wav.constData() + pos;
        const auto len = qFromLittleEndian<quint32>(chunk + 4);
        if (len > quint64(wav.size() - pos - 8))
            return;
        if (std::memcmp(chunk, "fmt ", 4) == 0 && len >= 16)
        {
            if (qFromLittleEndian<quint16>(chunk + 8) != 1 ||
                qFromLittleEndian<quint16>(chunk + 22) != 16)
                return;
            channels = qFromLittleEndian<quint16>(chunk + 10);
            rate = int(qFromLittleEndian<quint32>(chunk + 12));
        }
        if (std::memcmp(chunk, "data", 4) == 0)
            pcm = QByteArrayView(chunk + 8, len);
        pos += 8 + qsizetype(len) + (len % 2);
    }
    if (pcm.empty() || channels < 1 || channels > 2 || rate < 100 || rate > 384000)
        return;
    const qsizetype frames = pcm.size() / (channels * 2);
    if (!frames)
        return;
    const int step = std::max(1, rate / 100);
    std::vector<float> loud;
    for (qsizetype start = 0; start < frames; start += step)
    {
        const auto last = std::min(frames, start + step);
        double sum = 0;
        for (qsizetype i = start; i < last; ++i)
        {
            float v = 0;
            for (int c = 0; c < channels; ++c)
                v += qFromLittleEndian<qint16>(pcm.data() + (i * channels + c) * 2);
            v /= 32768.f * channels;
            sum += v * v;
        }
        loud.push_back(float(std::sqrt(sum / (last - start))));
    }
    auto sorted = loud;
    std::sort(sorted.begin(), sorted.end());
    const float threshold = .1f * std::max(.0001f, sorted[sorted.size() * 95 / 100]);
    std::vector<std::pair<double, double>> spans;
    const double window = double(step) / rate;
    for (size_t i = 0; i < loud.size(); ++i)
        if (loud[i] >= threshold)
        {
            const double at = i * window;
            if (!spans.empty() && at - spans.back().second < .06)
                spans.back().second = at + window;
            else
                spans.push_back({at, at + window});
        }
    std::erase_if(spans, [](auto span) { return span.second - span.first < .03; });
    if (spans.empty())
        spans.push_back({0., double(frames) / rate});
    std::vector<std::vector<int>> phrases(1);
    for (auto [time, v] : morae)
    {
        if (v >= 0)
            phrases.back().push_back(v);
        else if (!phrases.back().empty())
            phrases.emplace_back();
    }
    if (phrases.back().empty())
        phrases.pop_back();
    if (phrases.empty())
        return;
    if (phrases.size() > spans.size())
    {
        std::vector<int> all;
        for (const auto &phrase : phrases)
            all.insert(all.end(), phrase.begin(), phrase.end());
        phrases = {std::move(all)};
    }
    std::vector<size_t> ends(spans.size() - 1);
    for (size_t i = 0; i < ends.size(); ++i)
        ends[i] = i;
    auto gap = [&](size_t i) { return spans[i + 1].first - spans[i].second; };
    std::sort(ends.begin(), ends.end(), [&](auto a, auto b) { return gap(a) > gap(b); });
    ends.resize(phrases.size() - 1);
    std::sort(ends.begin(), ends.end());
    ends.push_back(spans.size() - 1);
    morae.clear();
    size_t first = 0;
    for (size_t part = 0; part < phrases.size(); ++part)
    {
        const auto last = ends[part];
        double voiced = 0;
        for (size_t i = first; i <= last; ++i)
            voiced += spans[i].second - spans[i].first;
        size_t i = first;
        double before = 0;
        for (size_t k = 0; k < phrases[part].size(); ++k)
        {
            double at = voiced * k / phrases[part].size();
            while (i < last && at >= before + spans[i].second - spans[i].first)
            {
                before += spans[i].second - spans[i].first;
                ++i;
            }
            morae.push_back({spans[i].first + at - before, phrases[part][k]});
        }
        for (size_t k = first; k <= last; ++k)
            if (k == last || gap(k) >= .1)
                morae.push_back({spans[k].second, -1});
        first = last + 1;
    }
    std::stable_sort(morae.begin(), morae.end(), [](auto a, auto b) { return a.first < b.first; });
}
void ConversationVoice::start(QByteArray bytes)
{
    buffer.close();
    alignUntimedMorae(bytes);
    buffer.setData(std::move(bytes));
    buffer.open(QIODevice::ReadOnly);
    waiting = true;
    // Qt 6.4's GStreamer player returns at content.isEmpty() before connecting its
    // appsrc to the QIODevice. Keep the data in memory and identify its WAV format.
    player.setSourceDevice(&buffer,QUrl(QStringLiteral("memory:/speech.wav")));
    player.play();
}
void ConversationVoice::decodeAudio(QByteArray bytes, QObject *owner,
                                    std::function<void(QByteArray, QString)> done)
{
    auto *decoder = new QAudioDecoder(owner);
    struct Decoded
    {
        QByteArray pcm;
        int rate = 0;
        bool done = false;
    };
    auto state = std::make_shared<Decoded>();
    auto finish = [state, decoder, done = std::move(done)](QString error) {
        if (std::exchange(state->done, true))
            return;
        QByteArray wav;
        if (error.isEmpty())
        {
            if (!state->rate || state->pcm.isEmpty())
                error = QStringLiteral("The audio has no playable samples.");
            else
            {
                QDataStream w(&wav, QIODevice::WriteOnly);
                w.setByteOrder(QDataStream::LittleEndian);
                w.writeRawData("RIFF", 4);
                w << quint32(state->pcm.size() + 36);
                w.writeRawData("WAVEfmt ", 8);
                w << quint32(16) << quint16(1) << quint16(1) << quint32(state->rate)
                  << quint32(state->rate * 2) << quint16(2) << quint16(16);
                w.writeRawData("data", 4);
                w << quint32(state->pcm.size());
                wav.append(state->pcm);
            }
        }
        decoder->stop();
        decoder->deleteLater();
        done(std::move(wav), std::move(error));
    };
    auto *input = new QBuffer(decoder);
    input->setData(std::move(bytes));
    input->open(QIODevice::ReadOnly);
    QObject::connect(decoder, QOverload<QAudioDecoder::Error>::of(&QAudioDecoder::error), decoder,
                     [decoder, finish](QAudioDecoder::Error) { finish(decoder->errorString()); });
    QObject::connect(decoder, &QAudioDecoder::finished, decoder, [finish] { finish({}); });
    QObject::connect(decoder, &QAudioDecoder::bufferReady, decoder, [state, decoder, finish] {
        auto b = decoder->read();
        const auto fmt = b.format();
        const int rate = fmt.sampleRate(), ch = fmt.channelCount(), size = fmt.bytesPerSample();
        if (!b.isValid() || rate < 1 || ch < 1 || ch > 2 || !size ||
            (state->rate && state->rate != rate))
        {
            finish(QStringLiteral("Unsupported audio format."));
            return;
        }
        state->rate = rate;
        if (state->pcm.size() / 2 + b.frameCount() > qint64(rate) * 600)
        {
            finish(QStringLiteral("The audio is over ten minutes."));
            return;
        }
        const qsizetype prev = state->pcm.size();
        state->pcm.resize(prev + qsizetype(b.frameCount()) * 2);
        auto *out = state->pcm.data() + prev;
        const auto *data = b.constData<char>();
        for (int i = 0; i < b.frameCount(); ++i)
        {
            float sample = 0;
            for (int c = 0; c < ch; ++c)
                sample += fmt.normalizedSampleValue(data + (qsizetype(i) * ch + c) * size);
            qToLittleEndian(qint16(std::clamp(sample / ch, -1.f, 1.f) * 32767), out + 2 * i);
        }
    });
    QTimer::singleShot(30000, decoder, [finish] { finish(QStringLiteral("Audio decoding timed out.")); });
    decoder->setSourceDevice(input);
    decoder->start();
}
void ConversationVoice::play(QByteArray bytes)
{
    stop();
    start(std::move(bytes));
}
void ConversationVoice::synthesize(QString endpoint, int speaker, double strength,
                                   const QString &text)
{
    stop();
    waiting = true;
    const auto run = generation;
    const auto query = "/audio_query?speaker=" + QString::number(speaker) +
                       "&text=" + QString::fromLatin1(QUrl::toPercentEncoding(text));
    net.request(endpoint, query, {}, [=, this](QByteArray bytes, QString problem) {
        if (run != generation)
            return;
        if (!problem.isEmpty())
        {
            error = problem;
            waiting = false;
            return;
        }
        auto obj = QJsonDocument::fromJson(bytes).object();
        if (obj.isEmpty())
        {
            error = QStringLiteral("Invalid voice query result.");
            waiting = false;
            return;
        }
        if (QUrl(endpoint).port() == 10101)
            obj["intonationScale"] = strength;
        readMorae(obj);
        net.request(endpoint, "/synthesis?speaker=" + QString::number(speaker),
                    QJsonDocument(obj).toJson(QJsonDocument::Compact),
                    [=, this](QByteArray wav, QString issue) {
                        if (run != generation)
                            return;
                        if (!issue.isEmpty() || !wav.startsWith("RIFF"))
                        {
                            error =
                                issue.isEmpty() ? QStringLiteral("The voice engine did not return WAV.") : issue;
                            waiting = false;
                            return;
                        }
                        start(std::move(wav));
                    });
    });
}
void ConversationVoice::readMorae(const QJsonObject &obj)
{
    const double speed =
        std::max(.1, obj.value("speedScale").toDouble(obj.value("speed_scale").toDouble(1)));
    double at =
        obj.value("prePhonemeLength").toDouble(obj.value("pre_phoneme_length").toDouble(.1)) /
        speed;
    for (const auto &ph : obj.value("accent_phrases").toArray())
    {
        auto phrase = ph.toObject();
        auto add = [&](QJsonObject mora) {
            at += mora.value("consonant_length").toDouble() / speed;
            const auto vowel = mora.value("vowel").toString().toLower();
            const int index = vowel.size() == 1 ? int(QString("aiueon").indexOf(vowel)) : -1;
            morae.push_back({at, index});
            at += mora.value("vowel_length").toDouble() / speed;
        };
        for (const auto &m : phrase.value("moras").toArray())
            add(m.toObject());
        if (phrase.value("pause_mora").isObject())
            add(phrase.value("pause_mora").toObject());
    }
    morae.push_back({at, -1});
}
void ConversationVoice::synthesizeFiles(QString folder, int speaker, QString text)
{
    stop();
    waiting = true;
    const auto run = generation;
    struct Result
    {
        QString error;
        QByteArray query, wav;
    };
    auto *watcher = new QFutureWatcher<Result>(this);
    connect(watcher, &QFutureWatcher<Result>::finished, this, [this, run, watcher] {
        const auto result = watcher->result();
        watcher->deleteLater();
        if (run != generation)
            return;
        if (!result.error.isEmpty())
        {
            error = result.error;
            waiting = false;
            return;
        }
        readMorae(QJsonDocument::fromJson(result.query).object());
        start(result.wav);
    });
    watcher->setFuture(QtConcurrent::run([folder, speaker, text] {
        using namespace MikuMikuPerch::VoicevoxCore;
        std::string query, wav;
        auto issue = AudioQuery(folder.toStdWString(), text.toStdWString(), speaker, query);
        if (issue.empty())
            issue = Synthesis(folder.toStdWString(), query, speaker, wav);
        return Result{QString::fromStdWString(issue), QByteArray::fromStdString(query),
                      QByteArray::fromStdString(wav)};
    }));
}
std::array<float, 6> ConversationVoice::mouth() const
{
    std::array<float, 6> result{};
    if (player.playbackState() != QMediaPlayer::PlayingState)
        return result;
    int vowel = morae.empty() ? 0 : -1;
    for (auto [at, index] : morae)
    {
        if (at > player.position() * .001)
            break;
        vowel = index;
    }
    if (vowel >= 0 && vowel < 6)
        result[size_t(vowel)] = morae.empty() ? amplitude : .72f;
    return result;
}
double ConversationVoice::fraction() const
{
    return player.duration() > 0 ? std::clamp(double(player.position()) / player.duration(), 0., 1.)
                                 : 0.;
}
} // namespace mmp::qtapp
