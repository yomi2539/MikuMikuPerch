// SPDX-License-Identifier: MIT
#include "VmdMusicLibrary.hpp"
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <limits>

namespace mmp::qtapp
{
namespace
{
double number(const QJsonValue &value, double fallback, double low, double high)
{
    const double n = value.toDouble(fallback);
    return std::isfinite(n) ? std::clamp(n, low, high) : fallback;
}
QString absolutePath(const QString &path)
{
    return path.isEmpty() ? QString{} : QFileInfo(path).absoluteFilePath();
}
} // namespace
VmdMusicCharacterBinding *VmdMusicLibrary::find(const QString &characterPath)
{
    const auto wanted = absolutePath(characterPath);
    for (auto &binding : characters)
        if (binding.characterPath == characterPath ||
            (!wanted.isEmpty() && absolutePath(binding.characterPath) == wanted))
            return &binding;
    return nullptr;
}
const VmdMusicCharacterBinding *VmdMusicLibrary::find(const QString &characterPath) const
{
    const auto wanted = absolutePath(characterPath);
    for (const auto &binding : characters)
        if (binding.characterPath == characterPath ||
            (!wanted.isEmpty() && absolutePath(binding.characterPath) == wanted))
            return &binding;
    return nullptr;
}
VmdMusicCharacterBinding &VmdMusicLibrary::ensure(const QString &characterPath)
{
    if (auto *binding = find(characterPath))
        return *binding;
    characters.push_back({characterPath});
    return characters.back();
}
QByteArray VmdMusicLibrary::toJson() const
{
    QJsonArray array;
    for (const auto &binding : characters)
    {
        if (binding.vmdPath.isEmpty() && binding.expressionVmdPath.isEmpty())
            continue;
        array.append(QJsonObject{{"character", absolutePath(binding.characterPath)},
                                 {"vmd", absolutePath(binding.vmdPath)},
                                 {"expression", absolutePath(binding.expressionVmdPath)},
                                 {"motionStartFrame", binding.motionStartFrame}});
    }
    const QJsonObject object{{"characters", array},
                             {"music", absolutePath(musicPath)},
                             {"musicStartSeconds", musicStartSeconds},
                             {"musicOffsetSeconds", musicOffsetSeconds},
                             {"volume", volume}};
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}
bool VmdMusicLibrary::fromJson(const QByteArray &json, QString &error)
{
    characters.clear();
    musicPath.clear();
    musicStartSeconds = musicOffsetSeconds = 0;
    volume = 100;
    error.clear();
    QJsonParseError parse;
    const auto source = json.trimmed().isEmpty() ? QByteArray("{}") : json;
    const auto document = QJsonDocument::fromJson(source, &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject())
    {
        error = QStringLiteral("The VMD music library is corrupt: %1")
                    .arg(parse.error != QJsonParseError::NoError
                             ? parse.errorString()
                             : QStringLiteral("A JSON object is required."));
        return false;
    }
    const auto object = document.object();
    QSet<QString> identities;
    for (const auto value : object["characters"].toArray())
    {
        if (!value.isObject())
        {
            error = QStringLiteral("The VMD music library contains corrupt character bindings; they were skipped.");
            continue;
        }
        const auto item = value.toObject();
        VmdMusicCharacterBinding binding;
        binding.characterPath = absolutePath(item["character"].toString());
        binding.vmdPath = absolutePath(item["vmd"].toString());
        binding.expressionVmdPath = absolutePath(item["expression"].toString());
        binding.motionStartFrame = number(item["motionStartFrame"], 0, 0,
                                         std::numeric_limits<quint32>::max());
        if (!binding.characterPath.isEmpty())
        {
            if (identities.contains(binding.characterPath))
                continue;
            identities.insert(binding.characterPath);
        }
        characters.push_back(std::move(binding));
    }
    musicPath = absolutePath(object["music"].toString());
    // Keep milliseconds representable by QMediaPlayer::setPosition(qint64).
    musicStartSeconds =
        number(object["musicStartSeconds"], 0, 0, double(std::numeric_limits<qint64>::max() / 1000));
    musicOffsetSeconds = number(object["musicOffsetSeconds"], 0, -60, 60);
    volume = int(number(object["volume"], 100, 0, 100));
    return error.isEmpty();
}
bool VmdMusicLibrary::load(QSettings &settings, QString &error)
{
    syncToAudio = settings.value("vmdMusic/syncToAudio", true).toBool();
    return fromJson(settings.value("vmdMusic/library", QStringLiteral("{}")).toString().toUtf8(),
                    error);
}
void VmdMusicLibrary::save(QSettings &settings) const
{
    settings.setValue("vmdMusic/library", QString::fromUtf8(toJson()));
    settings.setValue("vmdMusic/syncToAudio", syncToAudio);
    settings.sync();
}
double secondsForFrame(double frame)
{
    return frame / 30.;
}
double frameForSeconds(double seconds)
{
    return seconds * 30.;
}
} // namespace mmp::qtapp
