// SPDX-License-Identifier: MIT
#pragma once
#include <QByteArray>
#include <QString>
#include <vector>

class QSettings;
namespace mmp::qtapp
{
// One desktop character's action binding. Music is shared by the whole window.
struct VmdMusicCharacterBinding
{
    QString characterPath;
    QString vmdPath;
    QString expressionVmdPath;
    double motionStartFrame = 0;
};
class VmdMusicLibrary
{
  public:
    std::vector<VmdMusicCharacterBinding> characters;
    QString musicPath;
    double musicStartSeconds = 0, musicOffsetSeconds = 0;
    int volume = 100;
    bool syncToAudio = true;

    VmdMusicCharacterBinding *find(const QString &characterPath);
    const VmdMusicCharacterBinding *find(const QString &characterPath) const;
    VmdMusicCharacterBinding &ensure(const QString &characterPath);
    QByteArray toJson() const;
    bool fromJson(const QByteArray &, QString &error);
    bool load(QSettings &, QString &error);
    void save(QSettings &) const;
};
double secondsForFrame(double frame);
double frameForSeconds(double seconds);
} // namespace mmp::qtapp
