// SPDX-License-Identifier: GPL-3.0-only
#include "services/Updates.hpp"
#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QDialog>
#include <QElapsedTimer>
#include <QFile>
#include <QFileSystemWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QProcess>
#include <QStandardPaths>
#include <QScopeGuard>
#include <QSet>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <cstdio>
#include <stdexcept>
#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#endif

using mmp::qtapp::Updates;
namespace
{
void require(bool value, const char *message)
{
    if (!value) throw std::runtime_error(message);
}
void requireNoError(const QString &error, const char *message)
{
    if (!error.isEmpty()) throw std::runtime_error(std::string(message) + ": " + error.toStdString());
}
void write(const QString &path, const QByteArray &body)
{
    require(QDir().mkpath(QFileInfo(path).absolutePath()), "make fixture directory");
    QFile file(path);
    require(file.open(QIODevice::WriteOnly) && file.write(body) == body.size(), "write fixture");
}
QByteArray read(const QString &path)
{
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "read installed file");
    return file.readAll();
}
void wait(const std::function<bool()> &done, const char *message = "operation timed out")
{
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < 10000)
    {
        QApplication::processEvents();
        QThread::msleep(2);
    }
    require(done(), message);
}
class Server
{
  public:
    QTcpServer listener;
    QHash<QByteArray, QByteArray> responses;
    QHash<QByteArray, int> statuses;
    QSet<QByteArray> slowPaths;
    int requests = 0;
    Server()
    {
        require(listener.listen(QHostAddress::LocalHost, 0), "local HTTP listen");
        QObject::connect(&listener, &QTcpServer::newConnection, &listener, [this] {
            while (auto *socket = listener.nextPendingConnection())
            {
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                    auto buffer = socket->property("request").toByteArray() + socket->readAll();
                    socket->setProperty("request", buffer);
                    if (!buffer.contains("\r\n\r\n") || socket->property("answered").toBool()) return;
                    socket->setProperty("answered", true);
                    ++requests;
                    const auto path = buffer.split(' ').value(1);
                    const int status = statuses.value(path, responses.contains(path) ? 200 : 404);
                    const auto body = responses.value(path, "{\"message\":\"Not Found\"}");
                    socket->write("HTTP/1.1 " + QByteArray::number(status) + " Result\r\nContent-Length: " +
                                  QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n");
                    if (slowPaths.contains(path))
                    {
                        auto *timer = new QTimer(socket); auto offset = std::make_shared<int>(0);
                        QObject::connect(timer, &QTimer::timeout, socket, [socket, timer, body, offset] {
                            socket->write(body.mid(*offset, 1024)); *offset += 1024;
                            if (*offset >= body.size()) { timer->stop(); socket->disconnectFromHost(); }
                        });
                        timer->start(5);
                    }
                    else { socket->write(body); socket->disconnectFromHost(); }
                });
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
    }
    QUrl base() const { return QUrl(QStringLiteral("http://127.0.0.1:%1").arg(listener.serverPort())); }
    QByteArray release(const QString &version, const QByteArray &archive, const QString &digest = {})
    {
        responses["/package.tar.gz"] = archive;
        QJsonArray assets;
        assets.append(QJsonObject{{"name", "Perch-qt-windows-x64.zip"}, {"browser_download_url", base().toString() + "/windows.zip"}, {"size", 8}});
        assets.append(QJsonObject{{"name", "Perch-old-linux-x64.tar.gz"}, {"browser_download_url", base().toString() + "/wrong.tar.gz"}, {"size", 8}});
        assets.append(QJsonObject{{"name", "Perch-qt-linux-arm64.tar.gz"}, {"browser_download_url", base().toString() + "/arm.tar.gz"}, {"size", 8}});
        assets.append(QJsonObject{{"name", "Perch-qt-linux-x64.tar.gz"}, {"browser_download_url", base().toString() + "/package.tar.gz"}, {"size", archive.size()}, {"digest", digest}});
        return QJsonDocument(QJsonObject{{"tag_name", version}, {"draft", false}, {"prerelease", false},
                                        {"html_url", "https://github.com/example/perch/releases/tag/" + version}, {"assets", assets}}).toJson();
    }
};
QByteArray archive(const QString &fixture)
{
    QProcess tar;
    tar.start("tar", {"-czf", fixture + "/package.tar.gz", "-C", fixture + "/input", "MikuMikuPerch"});
    require(tar.waitForFinished() && tar.exitCode() == 0, "create real tar package");
    return read(fixture + "/package.tar.gz");
}
void unsafeArchive(const QString &path, const QByteArray &name, char type, const QByteArray &link = {})
{
    QByteArray header(512, '\0');
    header.replace(0, name.size(), name);
    header.replace(100, 8, "0000644\0", 8);
    header.replace(108, 8, "0000000\0", 8);
    header.replace(116, 8, "0000000\0", 8);
    header.replace(124, 12, "00000000000\0", 12);
    header.replace(136, 12, "00000000000\0", 12);
    header.replace(148, 8, "        ");
    header[156] = type;
    header.replace(157, link.size(), link);
    header.replace(257, 6, "ustar\0", 6);
    header.replace(263, 2, "00");
    unsigned sum = 0; for (const unsigned char byte : header) sum += byte;
    char checksum[8]{}; std::snprintf(checksum, sizeof(checksum), "%06o", sum); checksum[7] = ' ';
    header.replace(148, 8, checksum, 8);
    write(path, header + QByteArray(1024, '\0'));
}
using ArchiveFiles = QList<std::pair<QByteArray, QByteArray>>;
QByteArray tarBytes(const ArchiveFiles &files)
{
    QByteArray archive;
    for (const auto &[name, body] : files)
    {
        require(name.size() < 100, "fixture tar name length");
        QByteArray header(512, '\0'); header.replace(0, name.size(), name);
        header.replace(100, 8, "0000755\0", 8); header.replace(108, 8, "0000000\0", 8); header.replace(116, 8, "0000000\0", 8);
        char size[12]{}; std::snprintf(size, sizeof(size), "%011llo", static_cast<unsigned long long>(body.size()));
        header.replace(124, 12, size, 12); header.replace(136, 12, "00000000000\0", 12); header.replace(148, 8, "        ");
        header[156] = '0'; header.replace(257, 6, "ustar\0", 6); header.replace(263, 2, "00");
        unsigned sum = 0; for (const unsigned char byte : header) sum += byte;
        char checksum[8]{}; std::snprintf(checksum, sizeof(checksum), "%06o", sum); checksum[7] = ' '; header.replace(148, 8, checksum, 8);
        archive += header; archive += body; archive += QByteArray((512 - body.size() % 512) % 512, '\0');
    }
    return archive + QByteArray(1024, '\0');
}
void little(QByteArray &bytes, quint32 value, int count)
{
    for (int i = 0; i < count; ++i) { bytes += char(value & 255); value >>= 8; }
}
quint32 crc32(const QByteArray &body)
{
    quint32 crc = 0xffffffff;
    for (const unsigned char byte : body)
    {
        crc ^= byte;
        for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return crc ^ 0xffffffff;
}
QByteArray gzipBytes(const QByteArray &body)
{
    const auto packed = qCompress(body, 9);
    QByteArray gzip = QByteArray::fromHex("1f8b08000000000000ff") + packed.mid(6, packed.size() - 10);
    little(gzip, crc32(body), 4); little(gzip, body.size(), 4);
    return gzip;
}
QByteArray zipBytes(const ArchiveFiles &files)
{
    QByteArray zip, directory;
    for (const auto &[name, body] : files)
    {
        const auto crc = crc32(body);
        const auto packed = qCompress(body, 9); const auto raw = packed.mid(6, packed.size() - 10);
        const auto offset = zip.size();
        little(zip, 0x04034b50, 4); little(zip, 20, 2); little(zip, 0x800, 2); little(zip, 8, 2); little(zip, 0, 2); little(zip, 0, 2);
        little(zip, crc, 4); little(zip, raw.size(), 4); little(zip, body.size(), 4); little(zip, name.size(), 2); little(zip, 0, 2); zip += name; zip += raw;
        little(directory, 0x02014b50, 4); little(directory, (3 << 8) | 20, 2); little(directory, 20, 2); little(directory, 0x800, 2); little(directory, 8, 2);
        little(directory, 0, 2); little(directory, 0, 2); little(directory, crc, 4); little(directory, raw.size(), 4); little(directory, body.size(), 4);
        little(directory, name.size(), 2); little(directory, 0, 2); little(directory, 0, 2); little(directory, 0, 2); little(directory, 0, 2);
        little(directory, 0100755u << 16, 4); little(directory, offset, 4); directory += name;
    }
    const auto offset = zip.size(); zip += directory;
    little(zip, 0x06054b50, 4); little(zip, 0, 2); little(zip, 0, 2); little(zip, files.size(), 2); little(zip, files.size(), 2);
    little(zip, directory.size(), 4); little(zip, offset, 4); little(zip, 0, 2);
    return zip;
}
void events(int milliseconds = 100)
{
    QElapsedTimer time; time.start();
    while (time.elapsed() < milliseconds) { QApplication::processEvents(); QThread::msleep(2); }
}
void writeLiteral(const QString &path, const QByteArray &body)
{
#ifdef Q_OS_WIN
    // Construct actual NTFS fixture names with the extended namespace, without asking
    // DOS normalization to turn "saves." into "saves" before the updater sees it.
    const auto extended = [](QString value) {
        value = QDir::toNativeSeparators(value);
        return value.startsWith("\\\\") ? "\\\\?\\UNC\\" + value.mid(2) : "\\\\?\\" + value;
    };
    const auto first = path.startsWith("//") ? path.indexOf('/', path.indexOf('/', 2) + 1) : path.indexOf('/');
    for (int slash = path.indexOf('/', first + 1); slash >= 0; slash = path.indexOf('/', slash + 1))
    {
        const auto directory = extended(path.left(slash));
        require(CreateDirectoryW(reinterpret_cast<LPCWSTR>(directory.utf16()), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS, "create literal Windows fixture directory");
    }
    const auto name = extended(path);
    const HANDLE file = CreateFileW(reinterpret_cast<LPCWSTR>(name.utf16()), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    require(file != INVALID_HANDLE_VALUE, "create literal Windows fixture file");
    DWORD count = 0; const bool saved = WriteFile(file, body.constData(), DWORD(body.size()), &count, nullptr) && count == DWORD(body.size());
    CloseHandle(file); require(saved, "write literal Windows fixture bytes");
    WIN32_FIND_DATAW found{};
    const HANDLE search = FindFirstFileW(reinterpret_cast<LPCWSTR>(name.utf16()), &found);
    require(search != INVALID_HANDLE_VALUE, "find literal Windows fixture by its extended path");
    FindClose(search);
    require(QString::fromWCharArray(found.cFileName) == path.section('/', -1), "Windows fixture retains its literal final component");
#else
    write(path, body);
#endif
}
QStringList literalEntryNames(const QString &path, const QString &prefix = {})
{
    QStringList entries;
#ifdef Q_OS_WIN
    auto native = QDir::toNativeSeparators(path);
    native = native.startsWith("\\\\") ? "\\\\?\\UNC\\" + native.mid(2) : "\\\\?\\" + native;
    const auto pattern = native + "\\*";
    WIN32_FIND_DATAW found{};
    const HANDLE search = FindFirstFileW(reinterpret_cast<LPCWSTR>(pattern.utf16()), &found);
    if (search == INVALID_HANDLE_VALUE) return {"Windows enumeration error " + QString::number(GetLastError())};
    do {
        const auto name = QString::fromWCharArray(found.cFileName);
        if (name == "." || name == "..") continue;
        const auto relative = prefix + name;
        entries.append(relative + " [attributes=" + QString::number(found.dwFileAttributes) + ']');
        if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            entries += literalEntryNames(path + '/' + name, relative + '/');
    } while (FindNextFileW(search, &found));
    FindClose(search);
#else
    QDirIterator it(path, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) { it.next(); entries.append(prefix + QDir(path).relativeFilePath(it.filePath())); }
#endif
    return entries;
}
void requireStagedRejection(const QString &error, const QString &plan, const QString &name, const QString &stage, const char *message)
{
    if (!error.isEmpty() && plan.isEmpty()) return;
    QJsonArray qtEntries, nativeEntries;
    QDirIterator it(stage, QDir::Files | QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) { it.next(); qtEntries.append(QJsonObject{{"path", it.filePath()}, {"name", it.fileName()}, {"dir", it.fileInfo().isDir()}, {"file", it.fileInfo().isFile()}, {"link", it.fileInfo().isSymLink()}}); }
    for (const auto &entry : literalEntryNames(stage)) nativeEntries.append(entry);
    const auto details = QJsonDocument(QJsonObject{{"invalidEntry", name}, {"returnedError", error}, {"plan", plan}, {"qtIteratorEntries", qtEntries}, {"nativeEntries", nativeEntries}}).toJson(QJsonDocument::Compact);
    std::fprintf(stderr, "Staged validation diagnostics: %s\n", details.constData());
    throw std::runtime_error(std::string(message) + ": " + name.toStdString());
}
void removeLiteralTree(const QString &path)
{
#ifdef Q_OS_WIN
    auto native = QDir::toNativeSeparators(path);
    native = native.startsWith("\\\\") ? "\\\\?\\UNC\\" + native.mid(2) : "\\\\?\\" + native;
    WIN32_FIND_DATAW found{};
    const auto pattern = native + "\\*";
    const HANDLE search = FindFirstFileW(reinterpret_cast<LPCWSTR>(pattern.utf16()), &found);
    if (search != INVALID_HANDLE_VALUE)
    {
        do {
            const auto name = QString::fromWCharArray(found.cFileName);
            if (name == "." || name == "..") continue;
            const auto child = path + '/' + name;
            if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) removeLiteralTree(child);
            else
            {
                const auto file = native + '\\' + name;
                if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) RemoveDirectoryW(reinterpret_cast<LPCWSTR>(file.utf16()));
                else
                {
                    SetFileAttributesW(reinterpret_cast<LPCWSTR>(file.utf16()), FILE_ATTRIBUTE_NORMAL);
                    DeleteFileW(reinterpret_cast<LPCWSTR>(file.utf16()));
                }
            }
        } while (FindNextFileW(search, &found));
        FindClose(search);
    }
    RemoveDirectoryW(reinterpret_cast<LPCWSTR>(native.utf16()));
#else
    QDir(path).removeRecursively();
#endif
}
void pathProtection(const QString &fixture)
{
    const auto output = fixture + "/extract";
    require(QDir().mkpath(output), "path validation extraction parent");
    QFileSystemWatcher watcher; require(watcher.addPath(output), "watch extraction parent");
    int changes = 0;
    QObject::connect(&watcher, &QFileSystemWatcher::directoryChanged, &watcher, [&](const QString &) { ++changes; });
    const QStringList bad{"saves./slot.json", "saves /slot.json", "models./personal.pmx", "characters./model.json", "settings.ini.", "settings.ini ",
                          "NUL.txt", "con.bin", "PRN", "AUX.txt", "COM1.txt", "COM9", "LPT1.bin", "LPT9.txt", "COM¹.txt", "COM².bin", "LPT³.txt", "NUL/child.bin"};
    int index = 0;
    for (const auto &name : bad)
    {
        const auto archive = fixture + "/alias-" + QString::number(index++) + ".tar";
        write(archive, tarBytes({{"P/app.exe", "valid executable"}, {"P/" + name.toUtf8(), "must not install"}}));
        QString package;
        require(!Updates::unpackPackage(archive, output + "/stage", "app.exe", &package).isEmpty(), "Windows alias/device archive must be rejected");
        require(package.isEmpty() && !QFile::exists(output + "/stage"), "rejected archive cannot become staged");
    }
    events(); require(changes == 0, "invalid paths must be rejected before creating any extraction directory");
    const auto validArchive = fixture + "/valid.tar";
    write(validArchive, tarBytes({{"./P/app.exe", "valid executable"}, {"./P/lib/Qt6 Core.dll", "library"}, {"./P/.resource", "hidden resource"}, {"./P/plugins/foo~1.dll", "tilde filename"}, {"./P/lib/COM10.txt", "ordinary name"}}));
    QString package;
    requireNoError(Updates::unpackPackage(validArchive, output + "/valid", "app.exe", &package), "ordinary dot prefixes, spaces inside names and valid tilde names remain supported");
    require(read(package + "/lib/Qt6 Core.dll") == "library", "valid package extracted");
    for (const auto &name : bad)
    {
        const auto stage = fixture + "/staged-" + QString::number(index++), app = fixture + "/app-" + QString::number(index++);
        const auto cleanup = qScopeGuard([&] { removeLiteralTree(stage); });
        write(stage + "/app.exe", "new exe"); writeLiteral(stage + '/' + name, "bad replacement");
        write(app + "/app.exe", "old exe"); write(app + "/saves/slot.json", "personal save"); write(app + "/models/personal.pmx", "personal model");
        Updates::Config c; c.applicationDir = app; c.executableName = "app.exe"; c.currentVersion = "1.0.0"; c.platform = "windows";
        QString plan;
        const auto prepared = Updates::prepareWindowsInstall(stage, c, "2.0.0", QCoreApplication::applicationPid(), &plan);
        requireStagedRejection(prepared, plan, name, stage, "unsafe staged paths rejected before preparing helper");
        requireStagedRejection(Updates::installPackage(stage, c, "2.0.0"), {}, name, stage, "unsafe staged paths rejected before file installation");
        require(read(app + "/app.exe") == "old exe" && read(app + "/saves/slot.json") == "personal save" && read(app + "/models/personal.pmx") == "personal model", "rejected staged aliases preserve app and personal data");
    }
}
#ifndef Q_OS_WIN
void unclassifiedStagedEntries(const QString &fixture)
{
    const auto stage = fixture + "/stage", app = fixture + "/app";
    write(stage + "/app.exe", "new exe"); write(app + "/app.exe", "old exe");
    require(QFile::link(fixture + "/nonexistent-target", stage + "/unclassified-link"), "create actual dangling staged symlink");
    Updates::Config config; config.applicationDir = app; config.executableName = "app.exe";
    QString plan;
    requireStagedRejection(Updates::prepareWindowsInstall(stage, config, "2.0.0", QCoreApplication::applicationPid(), &plan), plan,
                           "unclassified-link", stage, "every staged directory entry must be validated before preparing helper");
    requireStagedRejection(Updates::installPackage(stage, config, "2.0.0"), {}, "unclassified-link", stage,
                           "every staged directory entry must be validated before file installation");
    require(read(app + "/app.exe") == "old exe", "unclassified staged entry rejection preserves the executable");
}
#endif
QString shortDirectoryAlias(const QString &path)
{
#ifdef Q_OS_WIN
    const auto native = QDir::toNativeSeparators(path);
    const DWORD required = GetShortPathNameW(reinterpret_cast<LPCWSTR>(native.utf16()), nullptr, 0);
    require(required != 0, "native short-path fixture query failed");
    std::wstring buffer(required, L'\0');
    const DWORD count = GetShortPathNameW(reinterpret_cast<LPCWSTR>(native.utf16()), buffer.data(), required);
    require(count != 0 && count < required, "native short-path fixture buffer query failed");
    const auto shortPath = QDir::fromNativeSeparators(QString::fromWCharArray(buffer.data(), int(count)));
    const auto alias = shortPath.section('/', -1);
    return alias.compare(QFileInfo(path).fileName(), Qt::CaseInsensitive) == 0 ? QString{} : alias;
#else
    Q_UNUSED(path); return {};
#endif
}
void shortAliasProtection(const QString &fixture)
{
    const auto app = fixture + "/app", stage = fixture + "/stage";
    write(app + "/app.exe", "old exe"); write(app + "/characters/slot.json", "personal character");
    const auto alias = shortDirectoryAlias(app + "/characters");
    if (alias.isEmpty())
    {
#ifdef Q_OS_WIN
        std::puts("8.3 fixture skipped: this filesystem did not assign a short name to characters");
#else
        std::puts("Native Windows 8.3 fixture not run on this platform");
#endif
        return;
    }
    write(stage + "/app.exe", "new exe"); write(stage + '/' + alias + "/slot.json", "must not replace character");
    Updates::Config c; c.applicationDir = app; c.executableName = "app.exe"; c.currentVersion = "1.0.0";
    QString plan;
    require(Updates::prepareWindowsInstall(stage, c, "2.0.0", QCoreApplication::applicationPid(), &plan).isEmpty(), "prepare safe update containing actual short alias");
    const auto files = QJsonDocument::fromJson(read(plan)).object().value("files").toArray();
    require(!files.contains(alias + "/slot.json"), "helper preparation excludes the real alias of a protected directory");
    QDir(QFileInfo(plan).absolutePath()).removeRecursively();
    require(Updates::installPackage(stage, c, "2.0.0").isEmpty(), "install preserves short-alias character data");
    require(read(app + "/characters/slot.json") == "personal character", "actual short alias cannot overwrite protected characters");
}
void extractionBudget(const QString &fixture, bool zip)
{
    const auto archive = fixture + (zip ? "/small.zip" : "/small.tar.gz"), output = fixture + "/budget-output";
    const ArchiveFiles files{{"P/app.exe", "executable"}, {"P/a.bin", QByteArray(600, '\0')}, {"P/b.bin", QByteArray(600, '\0')}};
    if (zip) write(archive, zipBytes(files));
    else write(archive, gzipBytes(tarBytes(files)));
    require(QDir().mkpath(output), "budget extraction parent");
    QFileSystemWatcher watcher; require(watcher.addPath(output), "watch bounded extraction parent");
    int changes = 0; QObject::connect(&watcher, &QFileSystemWatcher::directoryChanged, &watcher, [&](const QString &) { ++changes; });
    QString package;
    require(!Updates::unpackPackage(archive, output + "/stage", "app.exe", &package, 1024).isEmpty(), "advertised aggregate extraction size must be bounded");
    events(); require(changes == 0 && !QFile::exists(output + "/stage"), "oversized compressed archive must not start extraction");
    require(Updates::unpackPackage(archive, output + "/accepted", "app.exe", &package, 4096).isEmpty(), "real compressed archive within budget extracts");
    require(read(package + "/a.bin").size() == 600 && read(package + "/b.bin").size() == 600, "bounded archive contains actual advertised file bytes");
}
void archiveBudgets(const QString &fixture)
{
    extractionBudget(fixture + "/tar", false);
#ifdef Q_OS_WIN
    extractionBudget(fixture + "/zip", true); // Windows system tar is bsdtar.
#else
    const auto bsdtar = qEnvironmentVariable("PERCH_TEST_BSDTAR");
    if (!bsdtar.isEmpty())
    {
        const auto bin = fixture + "/bsd-bin"; require(QDir().mkpath(bin), "BSD tar test path");
        require(QFile::link(bsdtar, bin + "/tar"), "select actual BSD tar executable");
        const auto original = qgetenv("PATH");
        const auto restore = qScopeGuard([&] { qputenv("PATH", original); });
        qputenv("PATH", bin.toUtf8() + ':' + original);
        extractionBudget(fixture + "/bsd-tar", false);
        extractionBudget(fixture + "/bsd-zip", true);
    }
    else std::puts("BSD ZIP size-budget cases skipped on GNU-tar host; set PERCH_TEST_BSDTAR for the real BSD extractor");
#endif
}
#ifndef Q_OS_WIN
void crlfArchiveListings(const QString &fixture)
{
    // Exercise the real extractor with Windows stdout record endings. Filename control
    // characters are still escaped by tar itself, and must remain rejected by our parser.
    const auto extractor = qEnvironmentVariable("PERCH_TEST_BSDTAR", QStandardPaths::findExecutable("tar"));
    const auto quote = [](QString path) { return "'" + path.replace("'", "'\"'\"'") + "'"; };
    const auto wrapper = fixture + "/bin/tar";
    write(wrapper, ("#!/bin/sh\nexec " + quote(QCoreApplication::applicationFilePath()) + " --crlf-tar " + quote(extractor) + " \"$@\"\n").toUtf8());
    require(QFile::setPermissions(wrapper, QFile::permissions(wrapper) | QFile::ExeOwner), "enable CRLF extractor wrapper");
    const auto previous = qgetenv("PATH");
    const auto restore = qScopeGuard([&] { qputenv("PATH", previous); });
    qputenv("PATH", QFileInfo(wrapper).absolutePath().toUtf8() + ':' + previous);
    pathProtection(fixture + "/paths");
    extractionBudget(fixture + "/budget", false);
    const QList<QByteArray> controls{"trailing.bin\r", "carriage\r.txt", "line\n.txt", "tab\t.txt"};
    int index = 0;
    for (const auto &name : controls)
    {
        const auto archive = fixture + "/control-" + QString::number(index++) + ".tar", destination = fixture + "/control-output";
        write(archive, tarBytes({{"P/app.exe", "valid executable"}, {"P/" + name, "must not extract"}}));
        QString package;
        const auto error = Updates::unpackPackage(archive, destination, "app.exe", &package);
        require(error.contains("unsafe path") && package.isEmpty() && !QFile::exists(destination), "CRLF transport must not hide filename control characters");
    }
    std::puts("Windows CRLF archive listings: valid extraction, unsafe path guards, and size budgets passed with real tar");
}
#endif
Updates::Config configuration(const QString &installed, const Server &server);
void helperExecution(const QString &fixture, const Server &server)
{
    QString powershell = qEnvironmentVariable("PERCH_TEST_POWERSHELL");
#ifdef Q_OS_WIN
    if (powershell.isEmpty()) powershell = qEnvironmentVariable("SystemRoot") + "/System32/WindowsPowerShell/v1.0/powershell.exe";
#else
    if (powershell.isEmpty()) powershell = QStandardPaths::findExecutable("pwsh");
#endif
    if (powershell.isEmpty()) { std::puts("PowerShell helper execution skipped: no PowerShell runtime on this Linux host"); return; }
    const auto app = fixture + "/helper actual app", package = fixture + "/helper actual package";
    auto c = configuration(app, server);
#ifdef Q_OS_WIN
    c.executableName = "MikuMikuPerch.exe";
#endif
    require(QDir().mkpath(app) && QDir().mkpath(package), "create actual helper fixture");
    require(QFile::copy(QCoreApplication::applicationFilePath(), app + '/' + c.executableName), "copy old executable for helper");
    require(QFile::copy(QCoreApplication::applicationFilePath(), package + '/' + c.executableName), "copy new executable for helper");
    write(app + "/runtime.dll", "old DLL"); write(package + "/runtime.dll", "new DLL");
    const auto started = fixture + "/helper restarted proof.txt";
    c.restartArguments = {"--helper-started", started};
    QProcess parent;
    parent.start(app + '/' + c.executableName, {"--helper-parent", app + "/runtime.dll"});
    require(parent.waitForStarted(), "controlled running parent executable");
    QString plan;
    require(Updates::prepareWindowsInstall(package, c, "1.10.0", parent.processId(), &plan).isEmpty(), "prepare helper with actual parent PID");
    QProcess helper;
    helper.start(powershell, {"-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", QFileInfo(plan).absolutePath() + "/update.ps1", "-PlanPath", plan});
    require(helper.waitForStarted(), "start actual PowerShell helper");
    wait([&] { return QFile::exists(QFileInfo(plan).absolutePath() + "/ready") || helper.state() == QProcess::NotRunning; });
    if (!QFile::exists(QFileInfo(plan).absolutePath() + "/ready")) std::fprintf(stderr, "%s\n", helper.readAllStandardError().constData());
    require(QFile::exists(QFileInfo(plan).absolutePath() + "/ready"), "helper validates plan before parent exits");
    require(read(app + "/runtime.dll") == "old DLL", "helper waits while parent owns loaded files");
    parent.kill(); require(parent.waitForFinished(), "release controlled parent files");
    require(helper.waitForFinished(10000), "actual helper completes");
    if (helper.exitCode()) std::fprintf(stderr, "%s\n", read(QFileInfo(plan).absolutePath() + "/result.json").constData());
    require(helper.exitCode() == 0, "actual helper installs successfully");
    require(read(app + "/runtime.dll") == "new DLL", "helper replaces runtime after parent exit");
    wait([&] { return QFile::exists(started); });
    require(read(started) == "restarted", "helper restarts installed executable with arguments containing spaces");
    QDir(QFileInfo(plan).absolutePath()).removeRecursively();
    // A real destination collision happens after the executable and DLL have been moved.
    // The helper must restore both files and restart the restored application.
    QFile::remove(started);
    QFile::remove(app + "/.perch-updated.json");
    write(app + "/runtime.dll", "runtime before failed update");
    write(package + "/z-collision.dll", "new collision file");
    require(QDir().mkpath(app + "/z-collision.dll"), "make helper destination collision");
    parent.start(app + '/' + c.executableName, {"--helper-parent", app + "/runtime.dll"});
    require(parent.waitForStarted(), "controlled rollback parent");
    require(Updates::prepareWindowsInstall(package, c, "1.10.0", parent.processId(), &plan).isEmpty(), "prepare failing helper transaction");
    helper.start(powershell, {"-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", QFileInfo(plan).absolutePath() + "/update.ps1", "-PlanPath", plan});
    require(helper.waitForStarted(), "start rollback helper");
    wait([&] { return QFile::exists(QFileInfo(plan).absolutePath() + "/ready") || helper.state() == QProcess::NotRunning; });
    require(QFile::exists(QFileInfo(plan).absolutePath() + "/ready"), "rollback helper ready");
    parent.kill(); require(parent.waitForFinished(), "release rollback parent");
    require(helper.waitForFinished(10000), "rollback helper completes");
    require(helper.exitCode() == 1, "helper reports destination failure");
    require(read(app + "/runtime.dll") == "runtime before failed update", "helper rollback restores old DLL");
    require(!QFile::exists(app + "/.perch-updated.json"), "failed helper update cannot announce success");
    require(QFile::exists(app + "/.perch-update-error.json"), "helper persists rollback error for restored app");
    wait([&] { return QFile::exists(started); });
    require(read(started) == "restarted", "helper restarts restored application after rollback");
    QDir(QFileInfo(plan).absolutePath()).removeRecursively();
    std::puts("PowerShell helper: actual parent wait, install, rollback, and restart passed");
}
void helperPathProtection(const QString &fixture)
{
    QString powershell = qEnvironmentVariable("PERCH_TEST_POWERSHELL");
#ifdef Q_OS_WIN
    if (powershell.isEmpty()) powershell = qEnvironmentVariable("SystemRoot") + "/System32/WindowsPowerShell/v1.0/powershell.exe";
#else
    if (powershell.isEmpty()) powershell = QStandardPaths::findExecutable("pwsh");
#endif
    if (powershell.isEmpty()) return;
    const auto app = fixture + "/app", stage = fixture + "/stage";
    write(app + "/app.exe", "old exe"); write(app + "/saves/slot.json", "personal save"); write(app + "/characters/slot.json", "personal character");
    write(stage + "/app.exe", "new exe");
    Updates::Config c; c.applicationDir = app; c.executableName = "app.exe"; c.currentVersion = "1.0.0";
    QStringList aliases{"saves./slot.json", "saves /slot.json", "NUL.txt", "COM¹.txt", "LPT³.txt"};
    const auto shortAlias = shortDirectoryAlias(app + "/characters");
    if (!shortAlias.isEmpty()) aliases.append(shortAlias + "/slot.json");
    for (const auto &relative : aliases)
    {
        QString planPath;
        require(Updates::prepareWindowsInstall(stage, c, "2.0.0", QCoreApplication::applicationPid(), &planPath).isEmpty(), "prepare genuine helper plan for validation test");
        const auto directory = QFileInfo(planPath).absolutePath();
        QProcess helper;
        const auto cleanup = qScopeGuard([&] { helper.kill(); helper.waitForFinished(2000); removeLiteralTree(directory); });
        auto plan = QJsonDocument::fromJson(read(planPath)).object();
        auto files = plan.value("files").toArray(); files.append(relative); plan["files"] = files;
        write(planPath, QJsonDocument(plan).toJson());
        writeLiteral(directory + "/new/" + relative, "untrusted replacement");
        // On Windows the old helper would normalize the source spelling as well; give it
        // that ordinary source so the test reaches path validation rather than a missing file.
        if (relative.startsWith("saves")) write(directory + "/new/saves/slot.json", "untrusted replacement");
        helper.start(powershell, {"-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", directory + "/update.ps1", "-PlanPath", planPath});
        require(helper.waitForStarted(), "start actual path-validation PowerShell helper");
        wait([&] { return helper.state() == QProcess::NotRunning || QFile::exists(directory + "/ready"); });
        require(helper.state() == QProcess::NotRunning && helper.exitCode() == 1 && !QFile::exists(directory + "/ready"),
                "helper rejects aliases and devices before becoming ready or waiting for parent exit");
        require(QJsonDocument::fromJson(read(directory + "/result.json")).object().value("error").toString().contains("path", Qt::CaseInsensitive),
                "helper reports invalid path rather than an unrelated startup or missing-file failure");
        require(read(app + "/app.exe") == "old exe" && read(app + "/saves/slot.json") == "personal save" && read(app + "/characters/slot.json") == "personal character",
                "helper rejects aliased paths without modifying app or personal files");
    }
    std::puts("PowerShell path validation: trailing aliases, reserved devices and available native short aliases rejected before installation");
}
Updates::Config configuration(const QString &installed, const Server &server)
{
    Updates::Config c;
    c.apiBaseUrl = server.base(); c.repository = "example/perch";
    c.currentVersion = "1.9.0"; c.applicationDir = installed;
    c.executableName = "MikuMikuPerch"; c.platform = "linux"; c.architecture = "x64";
    c.automaticChecks = false;
    return c;
}
int serviceRestartChild(const QString &fixture)
{
    Server server;
    const auto input = fixture + "/input/MikuMikuPerch", installed = fixture + "/installed";
    require(QDir().mkpath(input), "restart package directory");
    require(QFile::copy(QCoreApplication::applicationFilePath(), input + "/MikuMikuPerch"), "restart package actual executable");
    const auto bytes = archive(fixture);
    server.responses["/repos/example/perch/releases/latest"] = server.release("v1.10.0", bytes);
    write(installed + "/MikuMikuPerch", "old installed image");
    const auto lockPath = fixture + "/desktop.lock";
    QLockFile lock(lockPath);
    require(lock.tryLock(0), "old app owns single-instance lock");
    auto c = configuration(installed, server);
    c.restartArguments = {"--helper-started", fixture + "/started", lockPath};
    Updates updates(c);
    updates.checkNow(false); wait([&] { return updates.state() != Updates::State::Checking; });
    updates.downloadAndStage(); wait([&] { return updates.state() != Updates::State::Downloading && updates.state() != Updates::State::Staging; });
    require(updates.state() == Updates::State::Ready, "restart child staged package");
    updates.installStaged(false); wait([&] { return updates.state() != Updates::State::Installing; });
    require(updates.state() == Updates::State::Installed && updates.restartInstalled(), "restart child installed and requested restart");
    QThread::msleep(300); // Keep the lock held long enough to expose a premature new process.
    return 0;
}
void run()
{
    require(Updates::isNewer("v1.10.0", "1.9.0"), "numeric release comparison");
    require(!Updates::isNewer("1.10.0-rc.1", "1.10.0"), "prerelease cannot replace stable");
    require(!Updates::isNewer("malformed", "1.0.0"), "malformed version rejected");
    QTemporaryDir temp;
    require(temp.isValid(), "temporary fixture");
#ifndef Q_OS_WIN
    unclassifiedStagedEntries(temp.filePath("unclassified-stage"));
#endif
    pathProtection(temp.filePath("path-protection"));
#ifndef Q_OS_WIN
    crlfArchiveListings(temp.filePath("crlf-listings"));
#endif
    shortAliasProtection(temp.filePath("short-alias"));
    archiveBudgets(temp.filePath("archive-budget"));
    helperPathProtection(temp.filePath("helper-path-protection"));
    Server server;
    const auto appDir = temp.filePath("installed");
    const auto input = temp.filePath("input/MikuMikuPerch");
    require(QDir().mkpath(input) && QFile::copy(QCoreApplication::applicationFilePath(), input + "/MikuMikuPerch"), "package real application executable");
    const auto executableBytes = read(QCoreApplication::applicationFilePath());
    write(input + "/lib/runtime.so", "new runtime");
    write(input + "/models/personal.pmx", "packaged model must not replace personal model");
    write(input + "/desktop.ini", "packaged ini must not replace personal ini");
    const auto bytes = archive(temp.path());
    const auto endpoint = QByteArray("/repos/example/perch/releases/latest");
    server.responses[endpoint] = server.release("v1.10.0", bytes, "sha256:" + QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()));
    auto updateConfig = configuration(appDir, server);
    updateConfig.startupDelayMs = 0;
    const auto restartedProof = temp.filePath("service restarted proof.txt");
    updateConfig.restartArguments = {"--helper-started", restartedProof};
    Updates updater(updateConfig);
    updater.checkNow(false);
    wait([&] { return updater.state() != Updates::State::Checking; });
    require(updater.state() == Updates::State::UpdateAvailable, "new release available");
    require(updater.release().assetName == "Perch-qt-linux-x64.tar.gz", "select Qt package for exact platform and architecture");
    {
        auto limitedConfig = configuration(appDir, server); limitedConfig.maximumUnpackedBytes = 1024;
        Updates limited(limitedConfig); limited.checkNow(false);
        wait([&] { return limited.state() != Updates::State::Checking; });
        limited.downloadAndStage();
        wait([&] { return limited.state() != Updates::State::Downloading && limited.state() != Updates::State::Staging; });
        require(limited.state() == Updates::State::Error && limited.stagedPackage().isEmpty(),
                "live HTTP updater applies the configured uncompressed archive budget");
    }
    {
        auto windowsConfig = configuration(appDir, server); windowsConfig.platform = "windows";
        Updates windows(windowsConfig);
        windows.checkNow(false); wait([&] { return windows.state() != Updates::State::Checking; });
        require(windows.state() == Updates::State::UpdateAvailable && windows.release().assetName == "Perch-qt-windows-x64.zip", "Windows selects only the Qt ZIP asset");
        windowsConfig.architecture = "arm64";
        Updates unsupported(windowsConfig);
        unsupported.checkNow(false); wait([&] { return unsupported.state() != Updates::State::Checking; });
        require(unsupported.state() == Updates::State::Unsupported, "missing platform package is reported without inventing an update");
    }
    updater.downloadAndStage();
    wait([&] { return updater.state() != Updates::State::Downloading && updater.state() != Updates::State::Staging; });
    require(updater.state() == Updates::State::Ready, "real HTTP archive staged");
    const auto readyRequests = server.requests;
    updater.setAutomaticChecks(true); updater.start();
    QElapsedTimer readyTimer; readyTimer.start();
    while (readyTimer.elapsed() < 100) { QApplication::processEvents(); QThread::msleep(2); }
    require(updater.state() == Updates::State::Ready && server.requests == readyRequests, "automatic checks preserve an already staged update");
    updater.setAutomaticChecks(false);
    write(appDir + "/MikuMikuPerch", "old ELF fixture");
    write(appDir + "/lib/runtime.so", "old runtime");
    write(appDir + "/models/personal.pmx", "my model");
    write(appDir + "/desktop.ini", "my settings");
    write(appDir + "/saves/progress.json", "my save");
    updater.installStaged(false);
    wait([&] { return updater.state() != Updates::State::Installing; });
    require(updater.state() == Updates::State::Installed, "install complete");
    updater.checkNow(false);
    require(updater.state() == Updates::State::Installed, "check cannot discard an installed update awaiting restart");
    require(read(appDir + "/MikuMikuPerch") == executableBytes, "executable replaced by actual downloaded binary");
    require(read(appDir + "/lib/runtime.so") == "new runtime", "runtime replaced");
    require(read(appDir + "/models/personal.pmx") == "my model", "personal model preserved");
    require(read(appDir + "/desktop.ini") == "my settings", "personal settings preserved");
    require(read(appDir + "/saves/progress.json") == "my save", "save preserved");
    require(QFile::exists(appDir + "/.perch-updated.json"), "restart announcement persisted");
#ifdef Q_OS_LINUX
    const auto restartFixture = temp.filePath("service restart with spaces");
    QProcess oldApp;
    oldApp.start(QCoreApplication::applicationFilePath(), {"--service-restart-child", restartFixture});
    require(oldApp.waitForStarted() && oldApp.waitForFinished(10000) && oldApp.exitCode() == 0, "controlled service restart child");
    wait([&] { return QFile::exists(restartFixture + "/started"); }, "Linux restart started before the old single-instance lock was released");
    // The restarted helper creates the proof file before writing its contents;
    // poll for the payload so a fast parent cannot observe the empty file.
    wait([&] { return read(restartFixture + "/started") == "restarted"; }, "Linux restart preserves arguments and waits for app exit");
#endif

    server.statuses[endpoint] = 404;
    Updates empty(configuration(appDir, server));
    empty.checkNow(false);
    wait([&] { return empty.state() != Updates::State::Checking; });
    require(empty.state() == Updates::State::NoReleases, "fork without releases is distinct from latest");
    server.statuses[endpoint] = 503;
    Updates failed(configuration(appDir, server));
    failed.checkNow(false);
    wait([&] { return failed.state() != Updates::State::Checking; });
    require(failed.state() == Updates::State::Error, "HTTP error not latest");
    server.statuses[endpoint] = 200;
    server.responses[endpoint] = server.release("v1.9.0", bytes);
    Updates latest(configuration(appDir, server));
    latest.checkNow(false);
    wait([&] { return latest.state() != Updates::State::Checking; });
    require(latest.state() == Updates::State::UpToDate, "same version is latest");
    server.responses[endpoint] = server.release("v1.10.0", bytes, "sha256:" + QString(64, '0'));
    Updates damaged(configuration(appDir, server));
    damaged.checkNow(false);
    wait([&] { return damaged.state() != Updates::State::Checking; });
    damaged.downloadAndStage();
    wait([&] { return damaged.state() != Updates::State::Downloading && damaged.state() != Updates::State::Staging; });
    require(damaged.state() == Updates::State::Error, "digest mismatch blocks staging");

    // A target collision after the first file is replaced exercises actual rollback.
    const auto rollbackDir = temp.filePath("rollback");
    const auto rollbackPackage = temp.filePath("rollback-package");
    write(rollbackDir + "/MikuMikuPerch", "old executable");
    write(rollbackDir + "/z-runtime.so", "old z-runtime");
    write(rollbackPackage + "/MikuMikuPerch", "new executable");
    write(rollbackPackage + "/z-runtime.so", "new z-runtime");
    auto config = configuration(rollbackDir, server);
    const auto problem = Updates::installPackage(rollbackPackage, config, "1.10.0", [&](int done, int) {
        if (done == 1) { QFile::remove(rollbackDir + "/z-runtime.so"); QDir().mkpath(rollbackDir + "/z-runtime.so"); }
    });
    require(!problem.isEmpty(), "mid-install failure reported");
    require(read(rollbackDir + "/MikuMikuPerch") == "old executable", "transaction rollback restores replaced executable");

    // Preparing the detached helper must copy the whole transaction and leave app files
    // untouched, because the download directory disappears when the old app exits.
    const auto helperDir = temp.filePath("helper-app");
    write(helperDir + "/MikuMikuPerch", "old helper executable");
    auto helperConfig = configuration(helperDir, server);
    QString planPath;
    require(Updates::prepareWindowsInstall(rollbackPackage, helperConfig, "1.10.0", 12345, &planPath).isEmpty(), "prepare detached helper transaction");
    require(read(helperDir + "/MikuMikuPerch") == "old helper executable", "helper preparation does not change running executable");
    const auto plan = QJsonDocument::fromJson(read(planPath)).object();
    require(plan.value("parentProcessId").toInteger() == 12345, "helper waits for configured old process");
    require(read(QFileInfo(planPath).absolutePath() + "/new/MikuMikuPerch") == "new executable", "helper owns independent staged executable");
    QDir(QFileInfo(planPath).absolutePath()).removeRecursively();

    // Hand-built real tar headers exercise traversal and links on both Windows and Linux.
    unsafeArchive(temp.filePath("unsafe.tar"), "MikuMikuPerch/link", '2', "../../outside");
    QString packageRoot;
    require(!Updates::unpackPackage(temp.filePath("unsafe.tar"), temp.filePath("unsafe"), "MikuMikuPerch", &packageRoot).isEmpty(), "archive symlink rejected before extraction");
    require(!QFile::exists(temp.filePath("unsafe")), "unsafe archive never extracted");
    unsafeArchive(temp.filePath("traversal.tar"), "../outside", '0');
    require(!Updates::unpackPackage(temp.filePath("traversal.tar"), temp.filePath("traversal"), "MikuMikuPerch", &packageRoot).isEmpty(), "archive parent traversal rejected");
    require(!QFile::exists(temp.filePath("outside")), "archive cannot write outside stage");

    {
        auto completedConfig = configuration(appDir, server); completedConfig.currentVersion = "1.10.0";
        Updates completed(completedConfig);
        int announcements = 0;
        completed.setNotificationHandler([&](const QString &text) { if (text.contains("1.10.0")) ++announcements; });
        completed.start();
        wait([&] { return announcements == 1; });
        require(!QFile::exists(appDir + "/.perch-updated.json"), "successful update announcement marker consumed");
        completed.start(); QApplication::processEvents();
        require(announcements == 1, "successful update announced once");
    }

    const auto errorDir = temp.filePath("helper-error-app");
    write(errorDir + "/.perch-update-error.json", "{\"error\":\"a locked file prevented installation\"}");
    Updates restored(configuration(errorDir, server));
    restored.start();
    require(restored.state() == Updates::State::Error && restored.statusText().contains("locked file"), "restored app reports detached helper rollback failure");

    // The startup timer and daily timer honor the setting; manual checking still works.
    {
        server.responses[endpoint] = server.release("v1.10.0", bytes);
        auto automaticConfig = configuration(appDir, server);
        automaticConfig.startupDelayMs = 0; automaticConfig.checkIntervalMs = 1000;
        Updates automatic(automaticConfig);
        int offers = 0;
        automatic.setOfferHandler([&](const QString &, std::function<void(bool)> answer) { ++offers; answer(false); });
        const auto count = server.requests;
        automatic.start(); QApplication::processEvents();
        require(server.requests == count, "disabled automatic check sends no request");
        automatic.setAutomaticChecks(true);
        wait([&] { return offers == 1; });
        const auto startupCount = server.requests;
        automatic.setAutomaticChecks(true);
        QElapsedTimer unchanged; unchanged.start();
        while (unchanged.elapsed() < 100) { QApplication::processEvents(); QThread::msleep(2); }
        require(server.requests == startupCount, "applying unchanged update setting must not restart startup checks");
        wait([&] { return server.requests > startupCount && automatic.state() != Updates::State::Checking; });
        require(offers == 1, "daily check does not repeat declined release offer");
        automatic.checkNow(true);
        wait([&] { return offers == 2; });
        require(automatic.state() == Updates::State::UpdateAvailable, "manual check offers previously declined update");
        for (auto *widget : QApplication::topLevelWidgets()) if (widget->objectName() == "updatesDialog") widget->close();
    }
    {
        Updates cancelled(configuration(appDir, server));
        cancelled.checkNow(false); cancelled.cancel();
        wait([&] { return cancelled.state() != Updates::State::Checking; });
        require(cancelled.state() == Updates::State::Cancelled, "check cancellation is distinct from network failure");
    }
    {
        server.responses[endpoint] = server.release("v1.10.0", bytes);
        server.slowPaths.insert("/package.tar.gz");
        Updates cancelled(configuration(appDir, server));
        cancelled.checkNow(false);
        wait([&] { return cancelled.state() != Updates::State::Checking; });
        require(cancelled.state() == Updates::State::UpdateAvailable, "cancellable package selected");
        qint64 progressBytes = 0;
        QObject::connect(&cancelled, &Updates::downloadProgress, &cancelled, [&](qint64 received, qint64 total) {
            if (received > 0 && received < total) { progressBytes = received; cancelled.cancel(); }
        });
        cancelled.downloadAndStage();
        wait([&] { return cancelled.state() != Updates::State::Downloading; });
        require(progressBytes > 0 && cancelled.state() == Updates::State::Cancelled, "stream download reports partial progress and cancels");
        require(cancelled.stagedPackage().isEmpty(), "cancelled download cannot become installable");
        server.slowPaths.clear();
    }
    helperExecution(temp.path(), server);
    std::puts("Updates: HTTP metadata/archive, Qt package selection, SHA256, install/preservation, rollback, restart, path aliases/devices, extraction budgets, scheduling, choices, cancellation, and announcement passed");
}
}
int main(int argc, char **argv)
{
#ifndef Q_OS_WIN
    if (argc >= 4 && QString::fromLocal8Bit(argv[1]) == "--crlf-tar")
    {
        QCoreApplication core(argc, argv);
        QProcess extractor;
        QStringList arguments; for (int i = 3; i < argc; ++i) arguments.append(QString::fromLocal8Bit(argv[i]));
        extractor.start(QString::fromLocal8Bit(argv[2]), arguments);
        if (!extractor.waitForFinished(10000) || extractor.exitStatus() != QProcess::NormalExit) return 2;
        auto output = extractor.readAllStandardOutput();
        output.replace("\r\n", "\n"); output.replace("\n", "\r\n");
        std::fwrite(output.constData(), 1, output.size(), stdout);
        const auto errors = extractor.readAllStandardError(); std::fwrite(errors.constData(), 1, errors.size(), stderr);
        return extractor.exitCode();
    }
#endif
    QApplication app(argc, argv);
    if (argc == 3 && QString::fromLocal8Bit(argv[1]) == "--service-restart-child")
    {
        try { return serviceRestartChild(QString::fromLocal8Bit(argv[2])); }
        catch (const std::exception &e) { std::fprintf(stderr, "%s\n", e.what()); return 1; }
    }
    if (argc == 4 && QString::fromLocal8Bit(argv[1]) == "--helper-started")
    {
        QLockFile lock(QString::fromLocal8Bit(argv[3]));
        if (!lock.tryLock(0)) return 2;
        write(QString::fromLocal8Bit(argv[2]), "restarted"); return 0;
    }
    if (argc == 3 && QString::fromLocal8Bit(argv[1]) == "--helper-started") { write(QString::fromLocal8Bit(argv[2]), "restarted"); return 0; }
    if (argc == 3 && QString::fromLocal8Bit(argv[1]) == "--helper-parent")
    {
#ifdef Q_OS_WIN
        const auto path = QString::fromLocal8Bit(argv[2]);
        const HANDLE file = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return 2;
#endif
        QThread::sleep(60); return 0;
    }
    try { run(); return 0; }
    catch (const std::exception &e) { std::fprintf(stderr, "Updates failure: %s\n", e.what()); return 1; }
}
