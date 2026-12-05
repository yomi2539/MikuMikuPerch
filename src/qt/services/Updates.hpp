// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QObject>
#include <QStringList>
#include <QUrl>
#include <functional>
#include <memory>

class QMenu;
class QWidget;

namespace mmp::qtapp
{
// A release asset comes from the configured repository's public GitHub metadata.
struct UpdateRelease
{
    QString version, assetName, sha256;
    QUrl downloadUrl, releaseUrl;
    qint64 size = 0;
};

class Updates final : public QObject
{
    Q_OBJECT
  public:
    enum class State { Idle, Checking, UpToDate, NoReleases, Unsupported, UpdateAvailable,
                       Downloading, Staging, Ready, Installing, Installed, Cancelled, Error };
    Q_ENUM(State)
    struct Config
    {
        QUrl apiBaseUrl = QUrl(QStringLiteral("https://api.github.com"));
        QString repository = QStringLiteral("yomi2539/MikuMikuPerch");
        QString currentVersion;
        QString applicationDir;
        QString executableName;
        QString platform; // "windows" or "linux"; empty selects this build's platform.
        QString architecture; // "x64" or "arm64"; empty selects this build's architecture.
        QStringList restartArguments;
        QStringList preservedPaths;
        bool automaticChecks = true;
        int startupDelayMs = 15000;
        int checkIntervalMs = 24 * 60 * 60 * 1000;
        qint64 maximumDownloadBytes = qint64(2) * 1024 * 1024 * 1024;
        qint64 maximumUnpackedBytes = qint64(8) * 1024 * 1024 * 1024;
    };
    using Notify = std::function<void(const QString &)>;
    using Offer = std::function<void(const QString &, std::function<void(bool)>)>;
    using Restart = std::function<void(std::function<void()>)>;
    using InstallProgress = std::function<void(int completed, int total)>;

    explicit Updates(QObject *parent = nullptr);
    explicit Updates(Config config, QObject *parent = nullptr);
    ~Updates() override;
    void start();
    void setAutomaticChecks(bool enabled);
    bool automaticChecks() const;
    void setNotificationHandler(Notify notify);
    void setOfferHandler(Offer offer);
    // Wait for the companion's installation line to finish before invoking completion.
    // A 20-second fallback bounds the wait if a voice backend never finishes.
    void setRestartHandler(Restart restart);
    void populateMenu(QMenu &menu, QWidget *owner = nullptr);
    void checkNow(bool interactive = true);
    void showDialog(QWidget *owner = nullptr);
    void downloadAndStage();
    void cancel();
    void installStaged(bool restart = true);
    bool restartInstalled(QString *error = nullptr);
    State state() const;
    QString statusText() const;
    UpdateRelease release() const;
    QString stagedPackage() const;
    const Config &config() const;

    // Also usable by package-management frontends. No operation replaces an installed file
    // until the complete archive has passed preflight and been staged on disk.
    static bool isNewer(const QString &candidate, const QString &current);
    static QString unpackPackage(const QString &archive, const QString &destination,
                                 const QString &executableName, QString *packageRoot,
                                 qint64 maximumBytes = qint64(8) * 1024 * 1024 * 1024);
    static QString installPackage(const QString &packageRoot, const Config &config,
                                  const QString &newVersion, InstallProgress progress = {});
    // Prepares a self-contained Windows helper transaction without replacing any app file.
    // The generated PowerShell helper waits for parentProcessId to exit before installation.
    static QString prepareWindowsInstall(const QString &packageRoot, const Config &config,
                                         const QString &newVersion, qint64 parentProcessId,
                                         QString *planPath);

    Q_SIGNAL void stateChanged(State state);
    Q_SIGNAL void statusChanged(const QString &text);
    Q_SIGNAL void downloadProgress(qint64 received, qint64 total);

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
} // namespace mmp::qtapp
