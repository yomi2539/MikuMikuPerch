// SPDX-License-Identifier: GPL-3.0-only
#include "OriginalSettings.hpp"
#include "CharacterData.hpp"
#include "../../Calendar.hpp"
#include <QCryptographicHash>
#include <QFile>
#include <QRegularExpression>
#include <QTextStream>
#include <algorithm>

namespace mmp::qtapp
{
namespace
{
QString canonicalKey(QString section, QString name)
{
    // Win32 INI names are case-insensitive, while QSettings is case-sensitive on Linux.
    static const QRegularExpression mascot("^Mascot([2-6]?)$", QRegularExpression::CaseInsensitiveOption);
    const auto group = mascot.match(section);
    if (group.hasMatch())
    {
        section = "Mascot" + group.captured(1);
        static const auto options = QStringLiteral(
            "Model|X|Y|SizeVersion|Height|Scale|Language|Fps|LightAzimuth|LightElevation|MaxTextureSize|EdgeScale|"
            "StayInFullScreen|VisitEnabled|Topmost|MotionBlur|SelfShadow|Msaa|ToonFolder|ToonDir|PhysicsFilter|PhysicsFps|"
            "PhysicsIterations|Physics|Blink|Breath|LookAtMouse|AutoBehavior|WindowMode|NoDoze|StayPut|"
            "FocusMinutes|FocusBreakMinutes|RestMinutes|MorningSummary|LastMorning|CalendarAddress|"
            "CalendarLeadMinutes|AlbumHotkey|ShutterSound|AlbumFolder|UpdateCheck").split('|');
        for (const auto &option : options)
            if (option.compare(name, Qt::CaseInsensitive) == 0) { name = option; break; }
    }
    return section + '/' + name;
}
QString importPortableIni(QSettings &settings, const QDir &folder)
{
    QFile file(folder.filePath("MikuMikuPerch.ini"));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QTextStream lines(&file); // auto-detects the original UTF-16LE BOM
    QString section, transientAddress;
    while (!lines.atEnd())
    {
        const auto line = lines.readLine().trimmed();
        if (line.startsWith('[') && line.endsWith(']'))
        {
            section = line.mid(1, line.size() - 2);
            continue;
        }
        const auto split = line.indexOf('=');
        if (section.isEmpty() || split <= 0 || line.startsWith(';'))
            continue;
        const auto key = canonicalKey(section, line.left(split).trimmed());
        auto value = line.mid(split + 1).trimmed();
        if (key == "Mascot/CalendarAddress" && value.startsWith("https://"))
        {
            const auto protectedValue =
                QString::fromStdWString(MikuMikuPerch::ProtectText(value.toStdWString()));
            if (protectedValue.isEmpty())
            {
                transientAddress = value;
                continue;
            }
            value = protectedValue;
        }
        settings.setValue(key, value);
    }
    if (settings.contains("Mascot/Height") && settings.value("Mascot/SizeVersion", 1).toInt() < 2)
    {
        settings.setValue("Mascot/Height",
                          std::max(100, settings.value("Mascot/Height").toInt() / 2));
        settings.setValue("Mascot/SizeVersion", 2);
    }
    settings.sync();
    return transientAddress;
}
QString originalKey(const QSettings &settings, const QString &key)
{
    if (settings.contains(key)) return key;
    for (const auto &candidate : settings.allKeys())
        if (candidate.compare(key, Qt::CaseInsensitive) == 0) return candidate;
    return {};
}
QString resolvedPath(const QDir &folder, QString path)
{
    if (path.isEmpty()) return {};
    path.replace('\\', '/');
#ifndef Q_OS_WIN
    // Windows absolute paths cannot be reinterpreted relative to a Linux executable.
    if (QRegularExpression("^[A-Za-z]:/").match(path).hasMatch()) return path;
#endif
    // Keep Qt-style '/' separators; they are valid on every platform and keep
    // the per-model settings keys identical no matter how the model was opened.
    return QDir::cleanPath(folder.absoluteFilePath(path));
}
QStringList list(const QVariant &value)
{
    return value.metaType().id() == QMetaType::QStringList
               ? value.toStringList()
               : value.toString().split('|', Qt::SkipEmptyParts);
}
void convertServices(QSettings &settings, const QDir &folder)
{
    const auto copy = [&](const QString &old, const QString &key, auto transform) {
        const auto source = originalKey(settings, old);
        if (!source.isEmpty())
            settings.setValue(key, transform(settings.value(source)));
    };
    const auto same = [](const QVariant &value) { return value; };
    copy("Mascot/ToonDir", "Mascot/ToonDir", [&](const QVariant &v) { return resolvedPath(folder, v.toString()); });
    copy("Mascot/ToonFolder", "Mascot/ToonFolder", [&](const QVariant &v) { return resolvedPath(folder, v.toString()); });
    for (const auto &[old, key] : {
             std::pair{"ChatEndpoint", "endpoint"}, {"ChatModel", "model"}, {"UserName", "user"},
             {"ChatMemory", "memory"}, {"Bond", "bond"}, {"ChatInitiative", "initiative"},
             {"ChatterMinutes", "chatterMinutes"}, {"BanterMinutes", "banterMinutes"},
             {"Api", "api"}, {"ApiPort", "apiPort"}, {"Voice", "voice"},
             {"VoiceEndpoint", "voiceEndpoint"}, {"VoiceDirect", "voiceDirect"},
             {"LastGreeting", "lastGreeting"}})
        copy("Mascot/" + QString::fromLatin1(old), "talk/" + QString::fromLatin1(key), same);
    copy("Mascot/VoiceFolder", "talk/voiceFolder", [&](const QVariant &v) { return resolvedPath(folder, v.toString()); });
    copy("Mascot/VoiceStyleStrength", "talk/styleStrength", [](const QVariant &v) { return std::clamp(v.toDouble() / 100., 0., 2.); });
    copy("Mascot/DisabledGestures", "motion/disabledGestures", [](const QVariant &v) { return list(v); });
    for (int slot = 1; slot <= 6; ++slot)
    {
        const auto group = slot == 1 ? QString("Mascot") : QString("Mascot%1").arg(slot);
        const auto modelKey = originalKey(settings, group + "/Model");
        const auto model = modelKey.isEmpty() ? QString{} : resolvedPath(folder, settings.value(modelKey).toString());
        if (model.isEmpty()) continue;
        settings.setValue(group + "/Model", model);
        const auto motion = modelMotionGroup(std::filesystem::path(model.toStdU16String()));
        const std::pair<const char *, const char *> slots[] = {
            {"Motion", "occasional"}, {"IdleMotion", "idle"}, {"ClickMotion", "click"},
            {"WindowMotion", "window"}, {"WalkMotion", "walk"}, {"RunMotion", "run"}, {"FaceMotion", "face"}};
        for (const auto &[old, key] : slots)
        {
            const auto source = originalKey(settings, group + '/' + old);
            const auto target = motion + '/' + key;
            if (source.isEmpty()) continue;
            QStringList paths;
            for (const auto &path : list(settings.value(source))) paths << resolvedPath(folder, path);
            paths.removeDuplicates();
            settings.setValue(target, paths);
        }
        copy(group + "/OwnGestures", motion + "/ownGestures", same);
        copy(group + "/OwnDisabledGestures", motion + "/disabledGestures", [](const QVariant &v) { return list(v); });
        copy(group + "/VoiceSpeaker", modelVoiceSpeakerKey(std::filesystem::path(model.toStdU16String())), same);
    }

}
} // namespace

QString modelMotionGroup(const std::filesystem::path &model)
{
    auto normalized = QString::fromStdU16String(model.lexically_normal().u16string());
    normalized.replace('\\', '/');
    const auto bytes = normalized.toUtf8();
    return "motion/models/" + QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}
QString modelVoiceSpeakerKey(const std::filesystem::path &model)
{
    const auto file = MikuMikuPerch::CharacterDataFile(
        QString::fromStdU16String(model.u16string()).toStdWString(), L".ini", false);
    return "talk/characters/" + QFileInfo(QString::fromStdWString(file)).completeBaseName() + "/speaker";
}
QString loadOriginalSettings(QSettings &settings, const QDir &applicationDirectory)
{
    if (!settings.allKeys().isEmpty()) return {};
    const auto transient = importPortableIni(settings, applicationDirectory);
    convertServices(settings, applicationDirectory);
    settings.sync();
    return transient;
}
} // namespace mmp::qtapp
