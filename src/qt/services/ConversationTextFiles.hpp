// SPDX-License-Identifier: MIT
#pragma once
#include <QFile>
#include <QSaveFile>
#include <QStringConverter>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <iconv.h>
#endif

namespace mmp::qtapp
{
inline bool readConversationText(const QString &path, QString &out)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024)
        return false;
    auto data = file.readAll();
    QStringDecoder decoder(QStringConverter::encodingForData(data).value_or(QStringConverter::Utf8),
                           QStringConverter::Flag::Stateless);
    out = decoder(data);
    if (!decoder.hasError())
        return true;
#ifdef Q_OS_WIN
    int size = MultiByteToWideChar(932, MB_ERR_INVALID_CHARS, data.constData(), int(data.size()),
                                   nullptr, 0);
    if (size <= 0)
        return false;
    std::wstring wide(size, L'\0');
    if (!MultiByteToWideChar(932, MB_ERR_INVALID_CHARS, data.constData(), int(data.size()),
                             wide.data(), size))
        return false;
    out = QString::fromStdWString(wide);
#else
    auto codec = iconv_open("UTF-8", "CP932");
    if (codec == iconv_t(-1))
        return false;
    QByteArray utf8(data.size() * 4, Qt::Uninitialized);
    char *src = data.data(), *dest = utf8.data();
    size_t left = data.size(), space = utf8.size();
    const bool ok = iconv(codec, &src, &left, &dest, &space) != size_t(-1);
    iconv_close(codec);
    if (!ok)
        return false;
    out = QString::fromUtf8(utf8.constData(), utf8.size() - qsizetype(space));
#endif
    return true;
}
inline bool saveConversationText(const QString &path, const QString &text)
{
    QSaveFile file(path);
    auto bytes = text.toUtf8();
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}
} // namespace mmp::qtapp
