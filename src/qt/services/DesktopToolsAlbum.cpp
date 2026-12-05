// SPDX-License-Identifier: GPL-3.0-only
#include "DesktopTools_p.hpp"
#include <QApplication>
#include <QDirIterator>
#include <QFile>
#include <QLabel>
#include <QLinearGradient>
#include <QLockFile>
#include <QPainter>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>

namespace mmp::qtapp
{
namespace
{
QString defaultFolder()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
        .filePath("album");
}
QByteArray contents(const QString &path)
{
    QFile file(path);
    if (!file.exists())
        return {};
    if (!file.open(QFile::ReadOnly))
        throw std::runtime_error("无法读取相册索引。");
    return file.readAll();
}
void appendIndex(const QString &path, const QByteArray &extra)
{
    QByteArray existing = contents(path);
    QSet<QByteArray> rows;
    for (auto row : existing.split('\n'))
        rows.insert(row.trimmed());
    if (!existing.isEmpty() && !existing.endsWith('\n'))
        existing += '\n';
    for (auto row : extra.split('\n'))
    {
        row = row.trimmed();
        if (row.isEmpty() || rows.contains(row))
            continue;
        rows.insert(row);
        existing += row + '\n';
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(existing) != existing.size() ||
        !file.commit())
        throw std::runtime_error("无法写入相册索引。");
}
QString clean(QString text)
{
    return text.replace(QRegularExpression("[\\t\\r\\n]"), " ");
}
} // namespace
QString DesktopTools::Impl::albumDir() const
{
    const auto folder = option("AlbumFolder").toString();
    return folder.isEmpty() ? defaultFolder() : folder;
}
QString DesktopTools::Impl::setAlbumDir(const QString &choice)
{
    const QString toText = choice.isEmpty() ? defaultFolder() : choice;
    const QDir from(albumDir()), to(toText);
    if (!QDir::isAbsolutePath(toText))
        return QObject::tr("请选择绝对路径。");
    if (!to.mkpath("."))
        return QObject::tr("无法创建相册目录。");
    if (from.exists())
    {
        const auto relative = QDir(from.canonicalPath()).relativeFilePath(to.canonicalPath());
        if (relative == ".")
        {
            put("AlbumFolder", choice);
            return {};
        }
        if (!QDir::isAbsolutePath(relative) && relative != ".." && !relative.startsWith("../"))
            return QObject::tr("新目录不能位于当前相册目录内。");
    }
    QLockFile lock(to.filePath(".album.lock"));
    if (!lock.tryLock(200))
        return QObject::tr("相册正在使用。");
    for (const auto &kind : {QString("auto"), QString("manual")})
    {
        QDirIterator files(from.filePath(kind), QDir::Files | QDir::NoSymLinks,
                           QDirIterator::Subdirectories);
        while (files.hasNext())
        {
            const auto source = files.next();
            const auto dest = to.filePath(from.relativeFilePath(source));
            if (!QFileInfo::exists(dest) &&
                (!QDir().mkpath(QFileInfo(dest).absolutePath()) || !QFile::copy(source, dest)))
                return QObject::tr("无法复制照片 %1").arg(source);
        }
    }
    try
    {
        appendIndex(to.filePath("album.txt"), contents(from.filePath("album.txt")));
    }
    catch (const std::exception &e)
    {
        return QString::fromUtf8(e.what());
    }
    put("AlbumFolder", choice);
    return {};
}
void DesktopTools::Impl::savePhoto(bool automatic, const QString &label)
{
    const auto now = QDateTime::currentDateTime();
    if (lastShot.isValid() && lastShot.msecsTo(now) < 1000)
        return;
    struct Layer
    {
        QImage pixels;
        QRect area;
    };
    QList<Layer> characters, bubbles;
    QStringList speakers, words;
    QRect bounds;
    auto add = [&](QList<Layer> &layers, QImage image, const QRect &frame) {
        if (image.isNull() || frame.isEmpty())
            return;
        image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        int top = image.height(), bottom = -1, left = image.width(), right = -1;
        for (int y = 0; y < image.height(); ++y)
        {
            const auto *row = reinterpret_cast<const QRgb *>(image.constScanLine(y));
            for (int x = 0; x < image.width(); ++x)
                if (qAlpha(row[x]))
                {
                    top = std::min(top, y);
                    bottom = y;
                    left = std::min(left, x);
                    right = std::max(right, x);
                }
        }
        if (right < left)
            return;
        const QRect crop(QPoint(left, top), QPoint(right, bottom));
        const QRect area(frame.x() + left * frame.width() / image.width(),
                         frame.y() + top * frame.height() / image.height(),
                         std::max(1, crop.width() * frame.width() / image.width()),
                         std::max(1, crop.height() * frame.height() / image.height()));
        bounds |= area;
        layers.push_back({image.copy(crop), area});
    };
    for (auto pet : pets)
        if (pet && pet->visibleOnDesktop())
            add(characters, pet->albumFrame(), pet->albumGeometry());
    if (characters.empty())
        return;
    for (auto *widget : QApplication::topLevelWidgets())
    {
        if (widget->objectName() != "petSpeechBubble" || !widget->isVisible())
            continue;
        add(bubbles, widget->grab().toImage(), widget->geometry());
        speakers << clean(widget->property("speaker").toString());
        words << clean(widget->property("speechText").toString());
    }
    bounds.adjust(-24, -24, 24, 24);
    QSize size = bounds.size();
    size.scale(QSize(2048, 1536), Qt::KeepAspectRatio);
    if (size.width() > bounds.width())
        size = bounds.size();
    QImage cleanImage(size, QImage::Format_RGB32);
    if (cleanImage.isNull())
    {
        owner.notify(QObject::tr("照片过大。"));
        return;
    }
    auto paint = [&](QImage &image, const QList<Layer> &layers, bool background) {
        QPainter p(&image);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        if (background)
        {
            QLinearGradient g(0, 0, size.width(), size.height());
            g.setColorAt(0, QColor("#f7eafa"));
            g.setColorAt(1, QColor("#dbf7f1"));
            p.fillRect(image.rect(), g);
        }
        p.scale(double(size.width()) / bounds.width(), double(size.height()) / bounds.height());
        p.translate(-bounds.topLeft());
        for (const auto &layer : layers)
            p.drawImage(layer.area, layer.pixels);
    };
    paint(cleanImage, characters, true);
    auto withWords = cleanImage;
    paint(withWords, bubbles, false);
    const QDir dir(albumDir());
    const auto kind = automatic ? QString("auto") : QString("manual");
    if (!dir.mkpath(kind))
    {
        owner.notify(QObject::tr("无法创建相册目录。"));
        return;
    }
    QLockFile lock(dir.filePath(".album.lock"));
    if (!lock.tryLock(200))
    {
        owner.notify(QObject::tr("相册正在使用。"));
        return;
    }
    auto stem = now.toString("yyyy-MM-dd HH-mm-ss");
    if (!label.isEmpty())
        stem += " " + clean(label).replace(QRegularExpression("[/\\\\:*?\"<>|]"), "_").left(60);
    const auto base = kind + "/" + stem;
    QString path = base;
    for (int i = 2; QFileInfo::exists(dir.filePath(path + ".png")) ||
                    QFileInfo::exists(dir.filePath(path + "（吹き出しなし）.png"));
         ++i)
        path = base + QString(" (%1)").arg(i);
    const auto photo = dir.filePath(path + ".png"),
               silent = dir.filePath(path + "（吹き出しなし）.png");
    if (!withWords.save(photo, "PNG") || !cleanImage.save(silent, "PNG"))
    {
        QFile::remove(photo);
        QFile::remove(silent);
        owner.notify(QObject::tr("无法写入照片。"));
        return;
    }
    try
    {
        appendIndex(dir.filePath("album.txt"),
                    QStringList{now.toString("yyyy-MM-dd HH:mm:ss"), kind, path + ".png",
                                speakers.join(" / "), words.join(" / ")}
                        .join('\t')
                        .toUtf8());
    }
    catch (const std::exception &e)
    {
        QFile::remove(photo);
        QFile::remove(silent);
        owner.notify(QString::fromUtf8(e.what()));
        return;
    }
    lastShot = now;
    if (option("ShutterSound", true).toBool())
        QApplication::beep();
    for (auto pet : pets)
        if (pet && pet->visibleOnDesktop())
            pet->motionController().preview("peace");
    owner.notify(QObject::tr("照片已保存到 %1").arg(photo));
}
} // namespace mmp::qtapp
