// SPDX-License-Identifier: MIT
#pragma once
#include <QDir>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>
#include <filesystem>

namespace MikuMikuPerch
{
inline std::wstring FromUtf8(const std::string &s)
{
    return QString::fromUtf8(s).toStdWString();
}
inline std::string ToUtf8(const std::wstring &s)
{
    return QString::fromStdWString(s).toUtf8().toStdString();
}
inline std::filesystem::path NativePath(const std::wstring &s)
{
    return std::filesystem::path(QString::fromStdWString(s).toStdU16String());
}
inline std::wstring CharacterDataFile(const std::wstring &model, const wchar_t *ext, bool create)
{
    if (model.empty())
        return {};
    const auto path = QDir::toNativeSeparators(QString::fromStdWString(model));
    auto key = path;
#ifdef Q_OS_WIN
    key = key.toLower();
#endif
    quint64 hash = 1469598103934665603ull;
    for (QChar ch : key)
    {
        hash ^= ch.unicode();
        hash *= 1099511628211ull;
    }
    QDir dir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) +
             "/characters");
    if (create && !dir.mkpath("."))
        return {};
    return dir
        .filePath(QFileInfo(path).completeBaseName() + "-" +
                  QString("%1").arg(hash, 16, 16, QChar('0')) + QString::fromWCharArray(ext))
        .toStdWString();
}
inline bool WriteCharacterData(const std::wstring &path, const std::string &data)
{
    QSaveFile file(QString::fromStdWString(path));
    return file.open(QIODevice::WriteOnly) &&
           file.write(data.data(), qint64(data.size())) == qint64(data.size()) && file.commit();
}
} // namespace MikuMikuPerch
