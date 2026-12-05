// SPDX-License-Identifier: GPL-3.0-only
#include "Updates.hpp"
#include <QAction>
#include <QApplication>
#include <QCryptographicHash>
#include <QDialog>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>
#include <QVersionNumber>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <cstdio>
#include <string>
#include <utility>
#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#endif

namespace mmp::qtapp
{
namespace
{
#include "UpdatesWindowsHelper.inc"
struct Version
{
    QVersionNumber number;
    QString prerelease;
};
Version version(QString text)
{
    text = text.trimmed();
    if (text.startsWith('v', Qt::CaseInsensitive)) text.remove(0, 1);
    static const QRegularExpression pattern(QStringLiteral("^(\\d+(?:\\.\\d+){0,3})(?:-([0-9A-Za-z.-]+))?(?:\\+[0-9A-Za-z.-]+)?$"));
    const auto match = pattern.match(text);
    if (!match.hasMatch()) return {};
    return {QVersionNumber::fromString(match.captured(1)), match.captured(2)};
}
bool safeRelativePath(const QString &name)
{
    if (name.isEmpty() || name.startsWith('/') || name.contains('\\') || name.contains(':') || name.contains(QChar::Null)) return false;
    for (const auto &component : name.split('/'))
    {
        if (component.isEmpty() || component == ".") continue; // ordinary tar "./" prefixes
        if (component == ".." || component.endsWith('.') || component.endsWith(' ')) return false;
        // Win32 normalizes terminal dots/spaces and recognizes device names even with an
        // extension. Superscript 1/2/3 are also DOS device digits (Microsoft naming docs).
        static const QRegularExpression forbidden(QStringLiteral("[<>\"|?*]"));
        if (component.contains(forbidden)) return false;
        QString base = component.section('.', 0, 0);
        while (base.endsWith(' ')) base.chop(1);
        static const QRegularExpression device(QStringLiteral("^(?:CON|PRN|AUX|NUL|COM[1-9\\x{00b9}\\x{00b2}\\x{00b3}]|LPT[1-9\\x{00b9}\\x{00b2}\\x{00b3}])$"),
                                               QRegularExpression::CaseInsensitiveOption);
        if (device.match(base).hasMatch()) return false;
    }
    for (const auto character : name)
        if (character.unicode() < 32 || character.unicode() == 127) return false;
    return !QDir::isAbsolutePath(name);
}
QString systemTar()
{
#ifdef Q_OS_WIN
    wchar_t directory[MAX_PATH]{};
    const UINT count = GetSystemDirectoryW(directory, MAX_PATH);
    return count && count < MAX_PATH ? QDir(QString::fromWCharArray(directory)).filePath("tar.exe") : QString();
#else
    return QStringLiteral("tar");
#endif
}
QString runTar(const QStringList &arguments, QByteArray *output = nullptr)
{
    QProcess process;
    process.start(systemTar(), arguments);
    if (!process.waitForStarted(10000)) return QObject::tr("Could not start the system archive extractor (tar).");
    QByteArray result, errors;
    int elapsed = 0;
    while (!process.waitForFinished(100) && elapsed < 120000)
    {
        elapsed += 100;
        result += process.readAllStandardOutput();
        errors += process.readAllStandardError();
        if (result.size() > 8 * 1024 * 1024 || errors.size() > 1024 * 1024)
        {
            process.kill(); process.waitForFinished();
            return QObject::tr("The archive contains too many entries.");
        }
    }
    result += process.readAllStandardOutput(); errors += process.readAllStandardError();
    if (result.size() > 8 * 1024 * 1024 || errors.size() > 1024 * 1024)
    {
        if (process.state() != QProcess::NotRunning) { process.kill(); process.waitForFinished(); }
        return QObject::tr("The archive listing is too large.");
    }
    if (process.state() != QProcess::NotRunning)
    {
        process.kill(); process.waitForFinished();
        return QObject::tr("Extracting the update timed out.");
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode())
        return QObject::tr("Could not read or extract the update archive: %1").arg(QString::fromLocal8Bit(errors).left(1500));
    if (output) *output = result;
    return {};
}
QString renameFile(const QString &source, const QString &destination)
{
#ifdef Q_OS_WIN
    // Windows allows the running image to be renamed while its mapped contents remain in
    // use. Avoid QFile's copy fallback: a locked DLL must fail the transaction, not partially
    // replace its bytes. MOVEFILE_WRITE_THROUGH keeps the rename durable before proceeding.
    if (MoveFileExW(reinterpret_cast<LPCWSTR>(source.utf16()), reinterpret_cast<LPCWSTR>(destination.utf16()), MOVEFILE_WRITE_THROUGH)) return {};
    return QObject::tr("Could not move %1 (Windows error %2).").arg(source).arg(GetLastError());
#else
    const auto from = QFile::encodeName(source), to = QFile::encodeName(destination);
    if (::rename(from.constData(), to.constData()) == 0) return {};
    return QObject::tr("Could not move %1: %2").arg(source, QString::fromLocal8Bit(strerror(errno)));
#endif
}
bool protectedPath(const QString &relative, const Updates::Config &config)
{
    const auto path = relative.toLower();
    static const QStringList roots{"models", "characters", "saves", "save", "userdata", "user-data", "personal", "album", "screenshots"};
    for (const auto &root : roots)
        if (path == root || path.startsWith(root + '/')) return true;
    for (auto root : config.preservedPaths)
    {
        root = QDir::cleanPath(root).toLower();
        if (path == root || path.startsWith(root + '/')) return true;
    }
    static const QStringList suffixes{".ini", ".db", ".sqlite", ".sqlite3"};
    for (const auto &suffix : suffixes) if (path.endsWith(suffix)) return true;
    static const QStringList names{"memory.txt", "planner.txt", "bond.txt", "settings.json", "preferences.json", "character-data.json", "desktop.json", ".perch-updated.json", ".perch-update-error.json"};
    return names.contains(path);
}
bool protectedDestination(const QString &relative, const Updates::Config &config, QString *error)
{
    if (protectedPath(relative, config)) return true;
#ifdef Q_OS_WIN
    // Resolve existing directory/file components before deciding preservation. A spelling
    // such as CHARAC~1 can be an actual NTFS short alias for the protected "characters"
    // directory. A literal tilde filename on a volume without such an alias remains valid.
    QString current = QDir(config.applicationDir).absolutePath();
    QStringList expanded;
    for (const auto &component : relative.split('/', Qt::SkipEmptyParts))
    {
        if (component == ".") continue;
        current = QDir(current).filePath(component);
        if (QFileInfo::exists(current))
        {
            const auto native = QDir::toNativeSeparators(current);
            const DWORD required = GetLongPathNameW(reinterpret_cast<LPCWSTR>(native.utf16()), nullptr, 0);
            if (!required)
            {
                if (error) *error = QObject::tr("Could not resolve the update destination safely (Windows error %1).").arg(GetLastError());
                return false;
            }
            std::wstring name(required, L'\0');
            const DWORD length = GetLongPathNameW(reinterpret_cast<LPCWSTR>(native.utf16()), name.data(), required);
            if (!length || length >= required)
            {
                if (error) *error = QObject::tr("Could not resolve the update destination safely (Windows error %1).").arg(GetLastError());
                return false;
            }
            current = QDir::fromNativeSeparators(QString::fromWCharArray(name.data(), int(length)));
            expanded.append(current.section('/', -1));
        }
        else expanded.append(component);
    }
    return protectedPath(expanded.join('/'), config);
#else
    Q_UNUSED(error);
    return false;
#endif
}
QString ensureDirectory(const QString &root, const QString &relative, QStringList *created = nullptr)
{
    QString path = root;
    for (const auto &component : relative.split('/', Qt::SkipEmptyParts))
    {
        if (component == ".") continue;
        path = QDir(path).filePath(component);
        const QFileInfo info(path);
        if (info.isSymLink() || (info.exists() && !info.isDir()))
            return QObject::tr("The update destination contains a link or a file where a directory is needed: %1").arg(path);
        if (!info.exists())
        {
            if (!QDir().mkdir(path)) return QObject::tr("Could not create the update directory: %1").arg(path);
            if (created) created->append(path);
        }
    }
    return {};
}
QString normalizedPlatform(QString platform)
{
    if (!platform.isEmpty()) return platform.toLower();
#ifdef Q_OS_WIN
    return QStringLiteral("windows");
#else
    return QStringLiteral("linux");
#endif
}
bool assetMatches(const QString &name, const Updates::Config &config)
{
    const auto lower = name.toLower();
    if (!QRegularExpression("(^|[._-])qt([._-]|$)").match(lower).hasMatch()) return false;
    const auto platform = normalizedPlatform(config.platform);
    const QString os = platform == "windows" ? "(?:win|windows)" : "linux";
    if (!QRegularExpression("(^|[._-])" + os + "([._-]|$)").match(lower).hasMatch()) return false;
    const QString architecture = config.architecture == "arm64" ? "(?:arm64|aarch64)" : "(?:x64|x86_64|amd64)";
    if (!QRegularExpression("(^|[._-])" + architecture + "([._-]|$)").match(lower).hasMatch()) return false;
    return platform == "windows" ? lower.endsWith(".zip") : lower.endsWith(".tar.gz");
}
bool permittedUrl(const QUrl &url, const Updates::Config &config)
{
    if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty()) return false;
    if (url.scheme() == "https") return true;
    // An HTTP repository gateway is an explicit configuration choice; the default GitHub
    // configuration never accepts HTTP package URLs or downgrades an HTTPS redirect.
    return config.apiBaseUrl.scheme() == "http" && url.scheme() == "http" && url.host() == config.apiBaseUrl.host() && url.port() == config.apiBaseUrl.port();
}
struct StageResult { QString error, root; };
}

bool Updates::isNewer(const QString &candidate, const QString &current)
{
    const auto a = version(candidate), b = version(current);
    if (a.number.isNull() || b.number.isNull()) return false;
    const auto comparison = QVersionNumber::compare(a.number.normalized(), b.number.normalized());
    if (comparison) return comparison > 0;
    if (a.prerelease.isEmpty() || b.prerelease.isEmpty()) return a.prerelease.isEmpty() && !b.prerelease.isEmpty();
    const auto x = a.prerelease.split('.'), y = b.prerelease.split('.');
    for (int i = 0; i < std::min(x.size(), y.size()); ++i)
    {
        if (x[i] == y[i]) continue;
        bool nx = false, ny = false;
        const auto ix = x[i].toULongLong(&nx), iy = y[i].toULongLong(&ny);
        if (nx && ny) return ix > iy;
        if (nx != ny) return !nx;
        return x[i] > y[i];
    }
    return x.size() > y.size();
}

QString Updates::prepareWindowsInstall(const QString &packageRoot, const Config &config,
                                      const QString &newVersion, qint64 parentProcessId, QString *planPath)
{
    if (planPath) planPath->clear();
    const QFileInfo appInfo(config.applicationDir), packageInfo(packageRoot);
    if (!appInfo.isDir() || appInfo.isSymLink() || !packageInfo.isDir() || packageInfo.isSymLink() || parentProcessId <= 0)
        return tr("The Windows update directories or parent process are invalid.");
    const auto app = appInfo.canonicalFilePath(), package = packageInfo.canonicalFilePath();
    if (app == package || package.startsWith(app + '/') || app.startsWith(package + '/')) return tr("The update package must be separate from the application directory.");
    if (!safeRelativePath(config.executableName) || config.executableName.contains('/')) return tr("The executable name is invalid.");
    QStringList files;
    // System includes entries whose Win32 metadata lookup cannot classify their literal
    // spelling, plus dangling links. Validate every name before filtering package files.
    QDirIterator it(package, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
    while (it.hasNext())
    {
        it.next(); const auto info = it.fileInfo();
        // Inspect the iterator's lexical spelling before absolute/canonical Win32 APIs can
        // normalize an untrusted trailing-dot directory or device filename.
        const auto relative = QDir(package).relativeFilePath(it.filePath());
        if (!safeRelativePath(relative) || info.isSymLink() || (!info.isDir() && !info.isFile())) return tr("The staged package contains unsafe files.");
        if (info.isFile())
        {
            QString error;
            const bool preserved = protectedDestination(relative, config, &error);
            if (!error.isEmpty()) return error;
            if (!preserved) files.append(relative);
        }
    }
    if (!files.contains(config.executableName)) return tr("The staged package has no application executable.");
    std::sort(files.begin(), files.end());
    QTemporaryDir transaction(QDir(appInfo.absolutePath()).filePath(".perch-update-XXXXXX"));
    if (!transaction.isValid()) return tr("Could not prepare a Windows update transaction beside the app.");
    const auto fresh = transaction.filePath("new");
    if (!QDir().mkpath(fresh) || !QDir().mkpath(transaction.filePath("backup"))) return tr("Could not prepare Windows update directories.");
    for (const auto &relative : files)
    {
        const auto target = QDir(fresh).filePath(relative), source = QDir(package).filePath(relative);
        if (!QDir().mkpath(QFileInfo(target).absolutePath()) || !QFile::copy(source, target)) return tr("Could not prepare %1 for the detached update.").arg(relative);
        QFile::setPermissions(target, QFile::permissions(source));
    }
    const auto save = [](const QString &path, const QByteArray &bytes) {
        QSaveFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
    };
    const auto marker = QJsonDocument(QJsonObject{{"from", config.currentVersion}, {"to", newVersion}, {"transaction", transaction.path()}}).toJson();
    if (!save(QDir(fresh).filePath(".perch-updated.json"), marker)) return tr("Could not prepare the update announcement.");
    files.append(".perch-updated.json");
    QJsonArray paths; for (const auto &path : files) paths.append(path);
    QJsonArray arguments; for (const auto &argument : config.restartArguments) arguments.append(argument);
    const auto plan = QJsonDocument(QJsonObject{{"applicationDir", app}, {"executableName", config.executableName},
                                              {"parentProcessId", parentProcessId}, {"arguments", arguments}, {"files", paths},
                                              {"preservedPaths", QJsonArray::fromStringList(config.preservedPaths)}}).toJson();
    const auto preparedPlan = transaction.filePath("plan.json");
    if (!save(preparedPlan, plan) || !save(transaction.filePath("update.ps1"), QByteArray(WindowsUpdateHelper))) return tr("Could not write the detached update helper.");
    transaction.setAutoRemove(false);
    if (planPath) *planPath = preparedPlan;
    return {};
}

QString Updates::unpackPackage(const QString &archive, const QString &destination,
                              const QString &executableName, QString *packageRoot, qint64 maximumBytes)
{
    if (packageRoot) packageRoot->clear();
    if (!safeRelativePath(executableName) || executableName != QFileInfo(executableName).fileName()) return tr("The application executable name is invalid.");
    if (maximumBytes < 0) return tr("The extraction size limit is invalid.");
    if (QFileInfo::exists(destination)) return tr("The staging directory already exists.");
    QByteArray names, details;
    if (auto error = runTar({"-tf", archive}, &names); !error.isEmpty()) return error;
    if (auto error = runTar({"--numeric-owner", "-tvf", archive}, &details); !error.isEmpty()) return error;
    // Windows tar writes CRLF records through its text-mode stdout. Normalize only
    // those record endings; genuine filename controls are escaped by tar and rejected.
    names.replace("\r\n", "\n"); details.replace("\r\n", "\n");
    int entries = 0;
    for (const auto &line : names.split('\n'))
    {
        if (line.isEmpty()) continue;
        const auto name = QString::fromUtf8(line);
        if (!safeRelativePath(name) || name.contains(QChar::ReplacementCharacter))
            return tr("The archive contains an unsafe path: %1").arg(name.left(200));
        ++entries;
    }
    if (!entries) return tr("The update archive is empty.");
    qint64 advertised = 0;
    static const QRegularExpression gnuSize(QStringLiteral("^[-d]\\S*\\s+[0-9]+/[0-9]+\\s+([0-9]+)\\s"));
    static const QRegularExpression bsdSize(QStringLiteral("^[-d]\\S*\\s+[0-9]+\\s+[+-]?[0-9]+\\s+[+-]?[0-9]+\\s+([0-9]+)\\s"));
    for (const auto &line : details.split('\n'))
    {
        if (line.isEmpty()) continue;
        // Both GNU tar (Linux) and bsdtar (Windows) lead each verbose entry with its type.
        // Refuse links and devices before extracting anything, preventing linked-directory
        // traversal. Qt release bundles must contain regular files and directories.
        if (line[0] != '-' && line[0] != 'd') return tr("The update archive contains a link or special file.");
        // Numeric owner output has stable size columns: GNU "mode uid/gid size",
        // Windows/libarchive bsdtar "mode links uid gid size". Fail closed if the
        // system extractor cannot supply a size, before creating any staging directory.
        const auto text = QString::fromUtf8(line);
        auto match = gnuSize.match(text);
        if (!match.hasMatch()) match = bsdSize.match(text);
        bool number = false;
        const auto bytes = match.hasMatch() ? match.captured(1).toULongLong(&number) : 0;
        if (!number) return tr("Could not determine the update archive's uncompressed size.");
        if (bytes > qulonglong(maximumBytes - advertised)) return tr("The update archive exceeds the extraction size limit.");
        advertised += qint64(bytes);
    }
    if (!QDir().mkpath(destination)) return tr("Could not create the staging directory.");
    if (auto error = runTar({"-xf", archive, "-C", destination}); !error.isEmpty())
    {
        QDir(destination).removeRecursively(); return error;
    }
    const auto canonical = QFileInfo(destination).canonicalFilePath() + '/';
    QStringList executables;
    QDirIterator files(destination, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
    qint64 total = 0;
    while (files.hasNext())
    {
        files.next(); const auto info = files.fileInfo();
        if (info.isSymLink() || !info.canonicalFilePath().startsWith(canonical) || (!info.isDir() && !info.isFile()))
        {
            QDir(destination).removeRecursively(); return tr("The unpacked update contains unsafe files.");
        }
        const auto bytes = info.isFile() ? info.size() : 0;
        if (bytes < 0 || bytes > maximumBytes - total)
        {
            QDir(destination).removeRecursively(); return tr("The unpacked update is too large.");
        }
        total += bytes;
        if (info.isFile() && info.fileName() == executableName) executables.append(info.absoluteFilePath());
    }
    if (executables.size() != 1)
    {
        QDir(destination).removeRecursively(); return tr("The update must contain exactly one %1 executable.").arg(executableName);
    }
    const auto root = QFileInfo(executables.front()).absolutePath();
    const auto relative = QDir(destination).relativeFilePath(root);
    if (relative != "." && relative.contains('/'))
    {
        QDir(destination).removeRecursively(); return tr("The update executable is not at the package root.");
    }
    if (packageRoot) *packageRoot = root;
    return {};
}

QString Updates::installPackage(const QString &packageRoot, const Config &config,
                               const QString &newVersion, InstallProgress progress)
{
    const QFileInfo appInfo(config.applicationDir), packageInfo(packageRoot);
    if (!appInfo.isDir() || appInfo.isSymLink() || !packageInfo.isDir() || packageInfo.isSymLink()) return tr("The application or staged package directory is invalid.");
    const auto app = appInfo.canonicalFilePath();
    const auto package = packageInfo.canonicalFilePath();
    if (app == package || package.startsWith(app + '/') || app.startsWith(package + '/')) return tr("The staged package must be separate from the application directory.");
    if (!QFileInfo(QDir(package).filePath(config.executableName)).isFile()) return tr("The staged package has no application executable.");
    QStringList files;
    QDirIterator it(package, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
    while (it.hasNext())
    {
        it.next(); const auto info = it.fileInfo();
        const auto relative = QDir(package).relativeFilePath(it.filePath());
        if (!safeRelativePath(relative) || info.isSymLink() || (!info.isDir() && !info.isFile())) return tr("The staged package contains unsafe files.");
        if (info.isFile())
        {
            QString error;
            const bool preserved = protectedDestination(relative, config, &error);
            if (!error.isEmpty()) return error;
            if (!preserved) files.append(relative);
        }
    }
    if (!files.contains(config.executableName)) return tr("The application executable is excluded from the update.");
    // Qt embeds Windows plugin paths in the executable. A shared external qt.conf would
    // redirect the Linux executable away from its packaged/system plugin paths.
    if (normalizedPlatform(config.platform) == "linux" && files.contains("qt.conf")) return tr("The Linux package contains a conflicting qt.conf file.");
    std::sort(files.begin(), files.end());
    QTemporaryDir transaction(QDir(appInfo.absolutePath()).filePath(".perch-update-XXXXXX"));
    if (!transaction.isValid()) return tr("Could not create an update transaction beside the application.");
    const auto fresh = transaction.filePath("new"), backup = transaction.filePath("backup");
    if (!QDir().mkpath(fresh) || !QDir().mkpath(backup)) return tr("Could not prepare the update transaction.");
    // Copy completely before moving any installed file. The final renames are on the same
    // filesystem as the app, and rollback keeps every file replaced in this transaction.
    for (const auto &relative : files)
    {
        const auto source = QDir(package).filePath(relative), target = QDir(fresh).filePath(relative);
        if (!QDir().mkpath(QFileInfo(target).absolutePath()) || !QFile::copy(source, target)) return tr("Could not stage %1 on the application filesystem.").arg(relative);
        QFile::setPermissions(target, QFile::permissions(source));
    }
    const auto marker = QDir(fresh).filePath(".perch-updated.json");
    QSaveFile record(marker);
    if (!record.open(QIODevice::WriteOnly) || record.write(QJsonDocument(QJsonObject{{"from", config.currentVersion}, {"to", newVersion}}).toJson(QJsonDocument::Compact)) < 0 || !record.commit()) return tr("Could not record the installed update.");
    files.append(".perch-updated.json");
    struct Change { QString relative; bool previous = false, installed = false; };
    QList<Change> changes;
    QStringList created;
    QString problem;
    for (const auto &relative : files)
    {
        if (auto error = ensureDirectory(app, QFileInfo(relative).path(), &created); !error.isEmpty()) { problem = error; break; }
        const auto target = QDir(app).filePath(relative), saved = QDir(backup).filePath(relative);
        const QFileInfo old(target);
        if (old.isSymLink() || (old.exists() && !old.isFile())) { problem = tr("The destination is not a regular file: %1").arg(relative); break; }
        Change change{relative};
        if (old.exists())
        {
            if (!QDir().mkpath(QFileInfo(saved).absolutePath())) { problem = tr("Could not create the rollback directory."); break; }
            problem = renameFile(target, saved);
            if (!problem.isEmpty()) break;
            change.previous = true;
        }
        changes.append(change);
        problem = renameFile(QDir(fresh).filePath(relative), target);
        if (!problem.isEmpty()) break;
        changes.back().installed = true;
        if (progress) progress(changes.size(), files.size());
    }
    if (!problem.isEmpty())
    {
        QStringList rollbackErrors;
        for (auto change = changes.crbegin(); change != changes.crend(); ++change)
        {
            const auto target = QDir(app).filePath(change->relative);
            if (change->installed && !QFile::remove(target)) rollbackErrors.append(target);
            if (change->previous)
            {
                const auto error = renameFile(QDir(backup).filePath(change->relative), target);
                if (!error.isEmpty()) rollbackErrors.append(error);
            }
        }
        for (auto directory = created.crbegin(); directory != created.crend(); ++directory) QDir().rmdir(*directory);
        if (!rollbackErrors.isEmpty())
        {
            transaction.setAutoRemove(false);
            return problem + tr("\nRollback could not restore every file. The original files are retained in %1.\n%2").arg(backup, rollbackErrors.join('\n'));
        }
        return problem + tr("\nThe files replaced by this update were restored.");
    }
    return {};
}

struct Updates::Impl
{
    Updates *q;
    Config config;
    State state = State::Idle;
    QString status;
    UpdateRelease release;
    Notify notify;
    Offer offer;
    Restart restart;
    QNetworkAccessManager network;
    QPointer<QNetworkReply> reply;
    QTimer startup, daily;
    QPointer<QWidget> owner;
    QPointer<QDialog> dialog;
    std::unique_ptr<QTemporaryDir> work;
    std::unique_ptr<QFile> download;
    std::unique_ptr<QCryptographicHash> hash;
    QFutureWatcher<StageResult> stage;
    QFutureWatcher<QString> install;
    QFutureWatcher<StageResult> helper;
    QString package, networkProblem, declined;
    qint64 received = 0;
    bool started = false, cancelled = false;

    explicit Impl(Updates *q, Config c) : q(q), config(std::move(c))
    {
        if (config.currentVersion.isEmpty()) config.currentVersion = QCoreApplication::applicationVersion();
        if (config.applicationDir.isEmpty()) config.applicationDir = QCoreApplication::applicationDirPath();
        if (config.executableName.isEmpty()) config.executableName = QFileInfo(QCoreApplication::applicationFilePath()).fileName();
        config.platform = normalizedPlatform(config.platform);
        if (config.architecture.isEmpty())
        {
            const auto cpu = QSysInfo::currentCpuArchitecture();
            config.architecture = cpu.contains("arm") || cpu == "aarch64" ? "arm64" : "x64";
        }
        if (config.restartArguments.isEmpty()) config.restartArguments = QCoreApplication::arguments().mid(1);
        startup.setSingleShot(true);
        daily.setInterval(std::max(1000, config.checkIntervalMs));
        QObject::connect(&startup, &QTimer::timeout, q, [this] { if (config.automaticChecks) check(false, true); });
        QObject::connect(&daily, &QTimer::timeout, q, [this] { if (config.automaticChecks) check(false, true); });
        QObject::connect(&stage, &QFutureWatcher<StageResult>::finished, q, [this] {
            const auto result = stage.result();
            if (cancelled) { set(State::Cancelled, tr("Update cancelled.")); return; }
            if (!result.error.isEmpty()) { fail(result.error); return; }
            package = result.root;
            set(State::Ready, tr("Version %1 is ready to install. Restart to finish updating.").arg(release.version));
        });
        QObject::connect(&install, &QFutureWatcher<QString>::finished, q, [this] {
            const auto problem = install.result();
            if (!problem.isEmpty()) { fail(problem); return; }
            set(State::Installed, tr("Version %1 has been installed.").arg(release.version));
            if (notify) notify(tr("The update is installed. I will restart when you are ready."));
        });
#ifdef Q_OS_WIN
        QObject::connect(&helper, &QFutureWatcher<StageResult>::finished, q, [this] {
            const auto result = helper.result();
            if (!result.error.isEmpty()) { fail(result.error); return; }
            set(State::Installing, tr("The update is ready. Closing the app will install it and restart."));
            if (notify) notify(tr("The update is ready. I will close and restart to finish installing it."));
            afterSpeech([this, planPath = result.root] { launchWindowsHelper(planPath); });
        });
#endif
    }
    ~Impl()
    {
        if (reply) reply->abort();
        stage.waitForFinished(); install.waitForFinished(); helper.waitForFinished();
    }
    bool busy() const { return stage.isRunning() || install.isRunning() || helper.isRunning() || state == State::Checking || state == State::Downloading || state == State::Staging || state == State::Installing || state == State::Installed; }
    void afterSpeech(std::function<void()> action)
    {
        auto called = std::make_shared<bool>(false);
        QPointer<Updates> guard(q);
        const auto finish = [guard, called, action = std::move(action)] {
            if (!guard || std::exchange(*called, true)) return;
            action();
        };
        if (restart) { QTimer::singleShot(20000, q, finish); restart(finish); }
        else QTimer::singleShot(1200, q, finish);
    }
#ifdef Q_OS_WIN
    void launchWindowsHelper(const QString &planPath)
    {
        const auto directory = QFileInfo(planPath).absolutePath();
        wchar_t system[MAX_PATH]{};
        const UINT length = GetSystemDirectoryW(system, MAX_PATH);
        const auto powershell = length && length < MAX_PATH ? QDir(QString::fromWCharArray(system)).filePath("WindowsPowerShell/v1.0/powershell.exe") : QString();
        QProcess process;
        process.setProgram(powershell);
        process.setArguments({"-NoProfile", "-NonInteractive", "-WindowStyle", "Hidden", "-ExecutionPolicy", "Bypass", "-File", QDir(directory).filePath("update.ps1"), "-PlanPath", planPath});
        process.setWorkingDirectory(directory);
        process.setStandardOutputFile(QDir(directory).filePath("helper.log"));
        process.setStandardErrorFile(QDir(directory).filePath("helper-error.log"));
        if (!process.startDetached()) { fail(tr("Could not start the Windows update helper. No application files were changed.")); return; }
        auto *poll = new QTimer(q);
        auto attempts = std::make_shared<int>(0);
        QObject::connect(poll, &QTimer::timeout, q, [this, poll, attempts, directory] {
            if (QFileInfo::exists(QDir(directory).filePath("ready")))
            {
                poll->stop(); poll->deleteLater();
                QCoreApplication::quit();
            }
            else if (++*attempts > 100)
            {
                poll->stop(); poll->deleteLater();
                QFile cancellation(QDir(directory).filePath("cancel")); cancellation.open(QIODevice::WriteOnly);
                fail(tr("The Windows update helper did not become ready. No application files were changed. Details: %1").arg(directory));
            }
        });
        poll->start(100);
    }
#endif
    void set(State value, const QString &text)
    {
        state = value; status = text;
        Q_EMIT q->stateChanged(value); Q_EMIT q->statusChanged(text);
    }
    void fail(const QString &text) { set(State::Error, text); }
    QNetworkRequest request(const QUrl &url, bool metadata)
    {
        QNetworkRequest result(url);
        result.setRawHeader("User-Agent", "MikuMikuPerch/" + config.currentVersion.toUtf8());
        result.setRawHeader("Accept", metadata ? "application/vnd.github+json" : "application/octet-stream");
        result.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
        result.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
        result.setTransferTimeout(30000);
        return result;
    }
    void presentOffer()
    {
        if (declined == release.version) return;
        const auto text = tr("A new version of MikuMikuPerch (%1) is available. Shall I update now?").arg(release.version);
        if (!offer && notify) notify(text);
        QPointer<Updates> guard(q);
        const auto answer = [guard](bool accepted) {
            if (!guard) return;
            if (accepted) guard->showDialog(); else guard->d->declined = guard->d->release.version;
        };
        if (offer) offer(text, answer);
        else
        {
            auto *question = new QMessageBox(QMessageBox::Information, tr("Update available"), text,
                                             QMessageBox::Yes | QMessageBox::No, owner);
            question->setAttribute(Qt::WA_DeleteOnClose);
            QObject::connect(question, &QMessageBox::finished, q, [answer](int result) { answer(result == QMessageBox::Yes); });
            question->open();
        }
    }
    void check(bool interactive, bool ask)
    {
        if (!interactive && ask && state == State::Ready) return;
        if (busy()) { if (interactive) q->showDialog(); return; }
        if (version(config.currentVersion).number.isNull()) { fail(tr("This build has no valid application version, so updates cannot be compared.")); if (interactive) q->showDialog(); return; }
        if (!QRegularExpression("^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$").match(config.repository).hasMatch()) { fail(tr("The update repository is invalid.")); return; }
        QUrl endpoint(config.apiBaseUrl);
        endpoint.setPath(endpoint.path().remove(QRegularExpression("/+$")) + "/repos/" + config.repository + "/releases/latest");
        if (!permittedUrl(endpoint, config)) { fail(tr("The update server address is invalid.")); return; }
        if (interactive) { declined.clear(); q->showDialog(); }
        release = {}; package.clear(); cancelled = false;
        set(State::Checking, tr("Checking for a new version…"));
        auto *response = network.get(request(endpoint, true)); reply = response;
        auto body = std::make_shared<QByteArray>();
        auto tooLarge = std::make_shared<bool>(false);
        QObject::connect(response, &QNetworkReply::readyRead, q, [response, body, tooLarge] {
            if (response->isOpen()) body->append(response->readAll());
            if (body->size() > 1024 * 1024) { *tooLarge = true; response->abort(); }
        });
        QObject::connect(response, &QNetworkReply::finished, q, [this, response, body, tooLarge, ask] {
            if (response->isOpen()) body->append(response->readAll());
            const int code = response->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const auto error = response->errorString(); const bool failed = response->error() != QNetworkReply::NoError;
            reply = nullptr; response->deleteLater();
            if (cancelled) { set(State::Cancelled, tr("Update check cancelled.")); return; }
            if (*tooLarge) { fail(tr("The release metadata is too large.")); return; }
            if (code == 404) { set(State::NoReleases, tr("This repository has no published releases.")); return; }
            if (failed || code != 200) { fail(tr("Could not check for updates (HTTP %1): %2").arg(code).arg(error)); return; }
            QJsonParseError parse;
            const auto document = QJsonDocument::fromJson(*body, &parse);
            if (parse.error != QJsonParseError::NoError || !document.isObject()) { fail(tr("The release server returned invalid metadata.")); return; }
            const auto metadata = document.object(); const auto tag = metadata.value("tag_name").toString();
            if (version(tag).number.isNull() || !metadata.value("assets").isArray()) { fail(tr("The release metadata has no valid version or package list.")); return; }
            if (metadata.value("draft").toBool() || metadata.value("prerelease").toBool()) { set(State::NoReleases, tr("There is no published stable release.")); return; }
            if (!Updates::isNewer(tag, config.currentVersion)) { set(State::UpToDate, tr("Version %1 is the latest available version.").arg(config.currentVersion)); return; }
            QList<UpdateRelease> candidates;
            for (const auto &value : metadata.value("assets").toArray())
            {
                const auto asset = value.toObject(); const auto name = asset.value("name").toString();
                const QUrl url(asset.value("browser_download_url").toString());
                if (!assetMatches(name, config) || !permittedUrl(url, config)) continue;
                const auto digest = asset.value("digest").toString();
                QString sha;
                if (!digest.isEmpty())
                {
                    if (!QRegularExpression("^sha256:[0-9a-fA-F]{64}$").match(digest).hasMatch()) { fail(tr("The release package has an unsupported or invalid digest.")); return; }
                    sha = digest.mid(7).toLower();
                }
                QString cleanTag = tag; if (cleanTag.startsWith('v', Qt::CaseInsensitive)) cleanTag.remove(0, 1);
                candidates.append({cleanTag, name, sha, url, QUrl(metadata.value("html_url").toString()), qint64(asset.value("size").toDouble())});
            }
            if (candidates.isEmpty()) { set(State::Unsupported, tr("Version %1 is available, but there is no Qt package for %2 %3.").arg(tag, config.platform, config.architecture)); return; }
            if (candidates.size() != 1) { fail(tr("The release contains more than one matching Qt package; the publisher must identify a single package for this platform.")); return; }
            release = candidates.front();
            if (release.size < 0 || release.size > config.maximumDownloadBytes) { fail(tr("The release package exceeds the download size limit.")); return; }
            set(State::UpdateAvailable, tr("Version %1 is available (current: %2).").arg(release.version, config.currentVersion));
            if (ask) presentOffer();
        });
    }
};

Updates::Updates(QObject *parent) : Updates(Config{}, parent) {}
Updates::Updates(Config config, QObject *parent) : QObject(parent), d(std::make_unique<Impl>(this, std::move(config))) {}
Updates::~Updates() = default;
Updates::State Updates::state() const { return d->state; }
QString Updates::statusText() const { return d->status; }
UpdateRelease Updates::release() const { return d->release; }
QString Updates::stagedPackage() const { return d->package; }
const Updates::Config &Updates::config() const { return d->config; }
bool Updates::automaticChecks() const { return d->config.automaticChecks; }
void Updates::setNotificationHandler(Notify notify) { d->notify = std::move(notify); }
void Updates::setOfferHandler(Offer offer) { d->offer = std::move(offer); }
void Updates::setRestartHandler(Restart restart) { d->restart = std::move(restart); }
void Updates::setAutomaticChecks(bool enabled)
{
    if (d->config.automaticChecks == enabled && (!d->started || !enabled || d->daily.isActive())) return;
    d->config.automaticChecks = enabled;
    if (d->started)
    {
        if (enabled) { d->startup.start(std::max(0, d->config.startupDelayMs)); d->daily.start(); }
        else { d->startup.stop(); d->daily.stop(); }
    }
}
void Updates::start()
{
    if (d->started) return;
    d->started = true;
    setAutomaticChecks(d->config.automaticChecks);
    const auto failurePath = QDir(d->config.applicationDir).filePath(".perch-update-error.json");
    QFile failure(failurePath);
    if (failure.open(QIODevice::ReadOnly))
    {
        const auto record = QJsonDocument::fromJson(failure.read(1024 * 1024)).object(); failure.close();
        const auto error = record.value("error").toString();
        if (!error.isEmpty())
        {
            d->fail(tr("The update could not be installed. %1").arg(error));
            QTimer::singleShot(3000, this, [this, failurePath] {
                if (d->notify) d->notify(d->status);
                showDialog(); QFile::remove(failurePath);
            });
            return;
        }
    }
    const auto marker = QDir(d->config.applicationDir).filePath(".perch-updated.json");
    QFile record(marker);
    if (!record.open(QIODevice::ReadOnly)) return;
    const auto updated = QJsonDocument::fromJson(record.readAll()).object(); record.close();
    const auto to = updated.value("to").toString();
    if (version(to).number.isNull() || isNewer(to, d->config.currentVersion) || isNewer(d->config.currentVersion, to) || updated.value("from").toString().isEmpty()) return;
    const auto transaction = updated.value("transaction").toString();
    QTimer::singleShot(3000, this, [this, marker, transaction] {
        if (!d->notify) return;
        d->notify(tr("The update is done! This is version %1 now.").arg(d->config.currentVersion));
        QFile::remove(marker);
        if (!transaction.isEmpty())
        {
            const QFileInfo work(transaction), application(d->config.applicationDir);
            if (!work.isSymLink() && work.fileName().startsWith(".perch-update-") && work.absolutePath() == application.absolutePath())
            {
                QFile result(QDir(transaction).filePath("result.json"));
                if (result.open(QIODevice::ReadOnly) && QJsonDocument::fromJson(result.read(1024 * 1024)).object().value("success").toBool())
                    QDir(transaction).removeRecursively();
            }
        }
    });
}
void Updates::checkNow(bool interactive) { d->check(interactive, interactive); }
void Updates::populateMenu(QMenu &menu, QWidget *owner)
{
    if (owner) d->owner = owner;
    auto *action = menu.addAction(tr("Check for updates…"));
    action->setObjectName("checkForUpdates");
    connect(action, &QAction::triggered, this, [this] { checkNow(); });
}
void Updates::showDialog(QWidget *owner)
{
    if (owner) d->owner = owner;
    if (d->dialog) { d->dialog->show(); d->dialog->raise(); d->dialog->activateWindow(); return; }
    auto *dialog = new QDialog(d->owner); d->dialog = dialog;
    dialog->setObjectName("updatesDialog"); dialog->setWindowTitle(tr("MikuMikuPerch updates"));
    dialog->setAttribute(Qt::WA_DeleteOnClose); dialog->resize(470, 250);
    auto *layout = new QVBoxLayout(dialog);
    auto *label = new QLabel(dialog); label->setObjectName("updateStatus"); label->setWordWrap(true); label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(label);
    auto *progress = new QProgressBar(dialog); progress->setObjectName("updateProgress"); layout->addWidget(progress);
    auto *check = new QPushButton(tr("Check now"), dialog); check->setObjectName("updateCheckNow"); layout->addWidget(check);
    auto *update = new QPushButton(tr("Download update"), dialog); update->setObjectName("updateDownloadInstall"); layout->addWidget(update);
    auto *cancel = new QPushButton(tr("Cancel download"), dialog); cancel->setObjectName("updateCancel"); layout->addWidget(cancel);
    auto *close = new QPushButton(tr("Close"), dialog); layout->addWidget(close);
    const auto refresh = [this, label, progress, check, update, cancel] {
        label->setText(d->status.isEmpty() ? tr("Current version: %1").arg(d->config.currentVersion) : d->status);
        check->setEnabled(!d->busy());
        update->setEnabled(d->state == State::UpdateAvailable || d->state == State::Ready || d->state == State::Installed);
        update->setText(d->state == State::Ready ? tr("Install update and restart") : d->state == State::Installed ? tr("Restart now") : tr("Download update"));
        cancel->setVisible(d->state == State::Downloading || d->state == State::Staging);
        progress->setVisible(d->state == State::Downloading || d->state == State::Staging || d->state == State::Installing);
        if (d->state != State::Downloading) progress->setRange(0, 0);
    };
    connect(this, &Updates::statusChanged, dialog, [refresh](const QString &) { refresh(); });
    connect(this, &Updates::downloadProgress, dialog, [progress](qint64 received, qint64 total) {
        if (total <= 0) { progress->setRange(0, 0); return; }
        progress->setRange(0, 1000); progress->setValue(int(std::min<qint64>(1000, received * 1000 / total)));
    });
    connect(check, &QPushButton::clicked, this, [this] { checkNow(true); });
    connect(update, &QPushButton::clicked, this, [this] {
        if (d->state == State::UpdateAvailable) downloadAndStage();
        else if (d->state == State::Ready) installStaged(true);
        else if (d->state == State::Installed)
        {
            QString error; if (!restartInstalled(&error)) d->fail(error);
        }
    });
    connect(cancel, &QPushButton::clicked, this, &Updates::cancel);
    connect(close, &QPushButton::clicked, dialog, &QDialog::close);
    refresh(); dialog->show();
}
void Updates::downloadAndStage()
{
    if (d->busy() || d->state != State::UpdateAvailable || !permittedUrl(d->release.downloadUrl, d->config)) return;
    d->work = std::make_unique<QTemporaryDir>(QDir::tempPath() + "/perch-qt-update-XXXXXX");
    if (!d->work->isValid()) { d->fail(tr("Could not create an update download directory.")); return; }
    d->download = std::make_unique<QFile>(d->work->filePath(d->config.platform == "windows" ? "update.zip" : "update.tar.gz"));
    if (!d->download->open(QIODevice::WriteOnly)) { d->fail(tr("Could not save the downloaded update.")); return; }
    d->hash = std::make_unique<QCryptographicHash>(QCryptographicHash::Sha256);
    d->received = 0; d->cancelled = false; d->networkProblem.clear();
    d->set(State::Downloading, tr("Downloading version %1…").arg(d->release.version));
    auto *response = d->network.get(d->request(d->release.downloadUrl, false)); d->reply = response;
    const auto consume = [this, response] {
        const auto bytes = response->isOpen() ? response->readAll() : QByteArray{};
        if (d->cancelled || !d->networkProblem.isEmpty()) return;
        d->received += bytes.size();
        if (d->received > d->config.maximumDownloadBytes) d->networkProblem = tr("The downloaded package exceeds the size limit.");
        else if (d->download->write(bytes) != bytes.size()) d->networkProblem = tr("Could not write the downloaded package.");
        else d->hash->addData(bytes);
        if (!d->networkProblem.isEmpty()) response->abort();
    };
    connect(response, &QNetworkReply::readyRead, this, consume);
    connect(response, &QNetworkReply::downloadProgress, this, &Updates::downloadProgress);
    connect(response, &QNetworkReply::finished, this, [this, response, consume] {
        consume(); d->download->close();
        const auto code = response->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool failed = response->error() != QNetworkReply::NoError;
        const auto error = response->errorString(); response->deleteLater(); d->reply = nullptr;
        if (d->cancelled) { d->set(State::Cancelled, tr("Update download cancelled.")); return; }
        if (!d->networkProblem.isEmpty()) { d->fail(d->networkProblem); return; }
        if (failed || code != 200) { d->fail(tr("Could not download the update (HTTP %1): %2").arg(code).arg(error)); return; }
        if (d->release.size > 0 && d->received != d->release.size) { d->fail(tr("The downloaded package size does not match the release metadata.")); return; }
        if (!d->release.sha256.isEmpty() && QString::fromLatin1(d->hash->result().toHex()) != d->release.sha256) { d->fail(tr("The downloaded package failed SHA-256 verification.")); return; }
        const auto archive = d->download->fileName(), destination = d->work->filePath("files"), executable = d->config.executableName;
        const auto maximumBytes = d->config.maximumUnpackedBytes;
        d->set(State::Staging, tr("Checking and unpacking the update…"));
        d->stage.setFuture(QtConcurrent::run([archive, destination, executable, maximumBytes] {
            StageResult result; result.error = Updates::unpackPackage(archive, destination, executable, &result.root, maximumBytes); return result;
        }));
    });
}
void Updates::cancel()
{
    if (d->state != State::Checking && d->state != State::Downloading && d->state != State::Staging) return;
    d->cancelled = true;
    if (d->reply) d->reply->abort();
    if (d->state == State::Staging) d->set(State::Cancelled, tr("Update cancelled; waiting for the archive check to finish."));
}
void Updates::installStaged(bool restart)
{
    if (d->state != State::Ready || d->package.isEmpty()) return;
    const auto package = d->package, targetVersion = d->release.version;
    const auto config = d->config;
    d->set(State::Installing, tr("Installing version %1…").arg(targetVersion));
#ifdef Q_OS_WIN
    if (restart)
    {
        const auto pid = QCoreApplication::applicationPid();
        d->helper.setFuture(QtConcurrent::run([package, config, targetVersion, pid] {
            StageResult result; result.error = Updates::prepareWindowsInstall(package, config, targetVersion, pid, &result.root); return result;
        }));
        return;
    }
#endif
    if (restart)
    {
        auto connection = std::make_shared<QMetaObject::Connection>();
        *connection = connect(this, &Updates::stateChanged, this, [this, connection](State state) {
            if (state != State::Installed && state != State::Error) return;
            disconnect(*connection);
            if (state == State::Installed)
                d->afterSpeech([this] { QString error; if (!restartInstalled(&error)) d->fail(error); });
        });
    }
    d->install.setFuture(QtConcurrent::run([package, config, targetVersion] { return Updates::installPackage(package, config, targetVersion); }));
}
bool Updates::restartInstalled(QString *error)
{
    if (d->state != State::Installed) { if (error) *error = tr("No update has been installed."); return false; }
    const auto executable = QDir(d->config.applicationDir).filePath(d->config.executableName);
    QProcess process;
    process.setWorkingDirectory(d->config.applicationDir);
    process.setStandardInputFile(QProcess::nullDevice());
    process.setStandardOutputFile(QProcess::nullDevice());
    process.setStandardErrorFile(QProcess::nullDevice());
#ifdef Q_OS_LINUX
    if (!QFileInfo(executable).isExecutable()) { if (error) *error = tr("The installed application is not executable: %1").arg(executable); return false; }
    // The main application keeps a single-instance lock until it exits. Starting the new
    // ELF now would let it activate the old process and exit. A detached shell waits for
    // this exact parent PID to disappear, then execs the new image. All paths/arguments are
    // separate QProcess arguments; none is interpolated into shell source.
    process.setProgram("/bin/sh");
    QStringList arguments{"-c", "perch_parent_pid=$1; shift; while kill -0 \"$perch_parent_pid\" 2>/dev/null; do sleep 0.1; done; exec \"$@\"", "perch-update-restart", QString::number(QCoreApplication::applicationPid()), executable};
    arguments.append(d->config.restartArguments);
    process.setArguments(arguments);
#else
    process.setProgram(executable); process.setArguments(d->config.restartArguments);
#endif
    if (!process.startDetached()) { if (error) *error = tr("The update is installed, but the new application could not be started. Start %1 manually.").arg(executable); return false; }
    QCoreApplication::quit(); return true;
}
} // namespace mmp::qtapp
