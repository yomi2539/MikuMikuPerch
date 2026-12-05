// SPDX-License-Identifier: GPL-3.0-only
#include "PluginArchive.hpp"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QtEndian>
#include <cstring>
#include <zlib.h>
#include <QByteArray>
namespace mmp::plugins {
namespace {
constexpr qint64 kMaxEntrySize = 512ll * 1024 * 1024;
constexpr qint64 kMaxTotalSize = 2048ll * 1024 * 1024;
QString cleanEntryName(const QString &name)
{
 const QString trimmed = name.trimmed();
 if (trimmed.isEmpty() || trimmed.contains(QChar::Null) || QDir::isAbsolutePath(trimmed)) return {};
 QStringList parts;
 for (const auto &part : trimmed.split(QRegularExpression("[/\\\\]+"), Qt::SkipEmptyParts))
 {
  if (part == ".") continue;
  if (part == "..") return {};
  parts << part;
 }
 return parts.join('/');
}
bool writeEntry(const QString &root, const QString &relative, const QByteArray &data)
{
 const QString target = QDir(root).filePath(relative);
 if (!QDir().mkpath(QFileInfo(target).absolutePath())) return false;
 QFile file(target);
 return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}
bool inflateRaw(const char *source, qsizetype sourceSize, QByteArray &output, qint64 expected, QString *error)
{
 if (expected < 0 || expected > kMaxEntrySize)
 {
  if (error) *error = QStringLiteral("archive entry is too large");
  return false;
 }
 z_stream stream{};
 if (inflateInit2(&stream, -15) != Z_OK) return false;
 output.resize(int(expected));
 stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(source));
 stream.avail_in = quint32(sourceSize);
 stream.next_out = reinterpret_cast<Bytef *>(output.data());
 stream.avail_out = quint32(expected);
 const int status = inflate(&stream, Z_FINISH);
 const bool ok = status == Z_STREAM_END && stream.total_out == quint64(expected);
 inflateEnd(&stream);
 if (!ok && error) *error = QStringLiteral("corrupt deflate data in archive");
 return ok;
}
bool inflateGzip(const QByteArray &input, QByteArray &output, QString *error)
{
 z_stream stream{};
 if (inflateInit2(&stream, 15 + 16) != Z_OK) return false;
 QByteArray result;
 char buffer[1 << 16];
 stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(input.constData()));
 stream.avail_in = quint32(input.size());
 int status = Z_OK;
 while (status == Z_OK)
 {
  stream.next_out = reinterpret_cast<Bytef *>(buffer);
  stream.avail_out = sizeof(buffer);
  status = inflate(&stream, Z_NO_FLUSH);
  if (status == Z_STREAM_END || status == Z_OK)
   result.append(buffer, int(sizeof(buffer)) - stream.avail_out);
  if (result.size() > kMaxTotalSize)
  {
   inflateEnd(&stream);
   if (error) *error = QStringLiteral("archive expands beyond the size limit");
   return false;
  }
 }
 inflateEnd(&stream);
 if (status != Z_STREAM_END)
 {
  if (error) *error = QStringLiteral("corrupt gzip data in archive");
  return false;
 }
 output = result;
 return true;
}
bool extractZip(const QByteArray &data, const QString &destination, QString *error)
{
 if (data.size() < 22) { if (error) *error = QStringLiteral("not a zip archive"); return false; }
 const auto tail = qMin<qsizetype>(data.size(), 22 + 65535);
 qsizetype eocd = -1;
 for (qsizetype i = data.size() - 22; i >= data.size() - tail; --i)
  if (data.at(i) == 'P' && data.at(i + 1) == 'K' && data.at(i + 2) == 5 && data.at(i + 3) == 6) { eocd = i; break; }
 if (eocd < 0) { if (error) *error = QStringLiteral("zip end record not found"); return false; }
 const auto entriesDisk = qFromLittleEndian<quint16>(data.constData() + eocd + 8);
 const auto entries = qFromLittleEndian<quint16>(data.constData() + eocd + 10);
 const auto directoryOffset = qFromLittleEndian<quint32>(data.constData() + eocd + 16);
 if (entriesDisk != entries || entries == 0xFFFF || directoryOffset == 0xFFFFFFFF)
 {
  if (error) *error = QStringLiteral("multi-disk or zip64 archives are not supported");
  return false;
 }
 qint64 total = 0;
 qsizetype cursor = directoryOffset;
 for (quint32 index = 0; index < entries; ++index)
 {
  if (cursor + 46 > data.size() || qFromLittleEndian<quint32>(data.constData() + cursor) != 0x02014b50)
  {
   if (error) *error = QStringLiteral("corrupt zip directory");
   return false;
  }
  const auto method = qFromLittleEndian<quint16>(data.constData() + cursor + 10);
  const auto packed = qint64(qFromLittleEndian<quint32>(data.constData() + cursor + 20));
  const auto size = qint64(qFromLittleEndian<quint32>(data.constData() + cursor + 24));
  const auto nameLength = qFromLittleEndian<quint16>(data.constData() + cursor + 28);
  const auto extraLength = qFromLittleEndian<quint16>(data.constData() + cursor + 30);
  const auto commentLength = qFromLittleEndian<quint16>(data.constData() + cursor + 32);
  const auto localOffset = qint64(qFromLittleEndian<quint32>(data.constData() + cursor + 42));
  const QString name = QString::fromUtf8(data.constData() + cursor + 46, nameLength);
  cursor += 46 + nameLength + extraLength + commentLength;
  if (name.endsWith('/')) continue;
  const QString relative = cleanEntryName(name);
  if (relative.isEmpty()) { if (error) *error = QStringLiteral("unsafe path in archive: %1").arg(name); return false; }
  if (size > kMaxEntrySize || packed < 0 || localOffset < 0 || localOffset + 30 > data.size() ||
      qFromLittleEndian<quint32>(data.constData() + localOffset) != 0x04034b50)
  {
   if (error) *error = QStringLiteral("corrupt zip entry: %1").arg(name);
   return false;
  }
  const auto localName = qFromLittleEndian<quint16>(data.constData() + localOffset + 26);
  const auto localExtra = qFromLittleEndian<quint16>(data.constData() + localOffset + 28);
  const auto dataOffset = localOffset + 30 + localName + localExtra;
  if (dataOffset + packed > data.size()) { if (error) *error = QStringLiteral("truncated zip entry: %1").arg(name); return false; }
  const char *payload = data.constData() + dataOffset;
  QByteArray content;
  if (method == 0)
  {
   if (packed != size) { if (error) *error = QStringLiteral("corrupt zip entry: %1").arg(name); return false; }
   content = QByteArray(payload, int(packed));
  }
  else if (method == 8)
  {
   if (!inflateRaw(payload, packed, content, size, error)) return false;
  }
  else { if (error) *error = QStringLiteral("unsupported zip compression for %1").arg(name); return false; }
  total += content.size();
  if (total > kMaxTotalSize) { if (error) *error = QStringLiteral("archive expands beyond the size limit"); return false; }
  if (!writeEntry(destination, relative, content)) { if (error) *error = QStringLiteral("cannot write %1").arg(relative); return false; }
 }
 return true;
}
quint64 octalField(const char *field, int length)
{
 const QString text = QString::fromLatin1(field, length).replace(QChar::Null, ' ').trimmed();
 bool ok = false;
 const auto value = text.toULongLong(&ok, 8);
 return ok ? value : 0;
}
bool extractTar(const QByteArray &input, const QString &destination, QString *error)
{
 qsizetype offset = 0;
 while (offset + 512 <= input.size())
 {
  const char *header = input.constData() + offset;
  if (quint8(header[0]) == 0) break;
  const auto checksum = octalField(header + 148, 8);
  int sum = 0;
  for (int i = 0; i < 512; ++i) sum += i >= 148 && i < 156 ? ' ' : quint8(header[i]);
  if (quint64(sum) != checksum) { if (error) *error = QStringLiteral("corrupt tar header"); return false; }
  const auto size = qint64(octalField(header + 124, 12));
  const auto type = header[156];
  QString name = QString::fromUtf8(header, qstrnlen(header, 100));
  if (QByteArray(header + 257, 6) == "ustar\0" || QByteArray(header + 257, 6) == "ustar ")
  {
   const QString prefix = QString::fromUtf8(header + 345, qstrnlen(header + 345, 155));
   if (!prefix.isEmpty()) name = prefix + '/' + name;
  }
  const qsizetype dataOffset = offset + 512;
  if (size < 0 || dataOffset + size > input.size()) { if (error) *error = QStringLiteral("truncated tar archive"); return false; }
  offset = dataOffset + (size + 511) / 512 * 512;
  if (type == '0' || type == '\0')
  {
   const QString relative = cleanEntryName(name);
   if (relative.isEmpty()) { if (error) *error = QStringLiteral("unsafe path in archive: %1").arg(name); return false; }
   if (!writeEntry(destination, relative, QByteArray(input.constData() + dataOffset, int(size))))
   { if (error) *error = QStringLiteral("cannot write %1").arg(relative); return false; }
  }
 }
 return true;
}
}
bool isPluginArchivePath(const QString &path)
{
 const QString suffix = QFileInfo(path).suffix().toLower();
 if (suffix == "zip" || suffix == "tar" || suffix == "tgz") return true;
 return suffix == "gz" && QFileInfo(path).completeBaseName().toLower().endsWith(".tar");
}
bool extractPluginArchive(const QString &archivePath, const QString &destination, QString *error)
{
 QFile file(archivePath);
 if (!file.open(QIODevice::ReadOnly)) { if (error) *error = QStringLiteral("cannot read archive"); return false; }
 const QByteArray raw = file.readAll();
 const QString suffix = QFileInfo(archivePath).suffix().toLower();
 const bool gzipped = suffix == "gz" || suffix == "tgz" || (raw.size() > 2 && quint8(raw.at(0)) == 0x1f && quint8(raw.at(1)) == 0x8b);
 if (suffix == "zip") return extractZip(raw, destination, error);
 if (gzipped)
 {
  QByteArray unpacked;
  if (!inflateGzip(raw, unpacked, error)) return false;
  return extractTar(unpacked, destination, error);
 }
 if (suffix == "tar" || suffix == "tgz") return extractTar(raw, destination, error);
 if (error) *error = QStringLiteral("unsupported archive format (use .zip, .tar, .tar.gz or .tgz)");
 return false;
}
}
