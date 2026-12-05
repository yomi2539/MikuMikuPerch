// SPDX-License-Identifier: MIT
#include "VmdMusicWindow.hpp"
#include "PetMotion.hpp"
#include "MotionPreparation.hpp"
#include "VmdMusicClock.hpp"
#include "VmdMusicLibrary.hpp"
#include "VmdMusicTargets.hpp"
#include <QAction>
#include <QAudioDevice>
#include <QAudioOutput>
#include <QCheckBox>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDir>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMediaDevices>
#include <QMediaPlayer>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QSettings>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSlider>
#include <QStandardPaths>
#include <QStyle>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

namespace mmp::qtapp
{
namespace
{
QString settingsFile()
{
    const auto path = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QDir().mkpath(path);
    return QDir(path).filePath("desktop.ini");
}
QString absolutePath(const QString &path)
{
    return path.isEmpty() ? QString{} : QFileInfo(path).absoluteFilePath();
}
// All managers in this application share one live library, including open windows.
class SharedLibrary final : public QObject
{
    Q_OBJECT
  public:
    VmdMusicLibrary library;
    QSettings settings{settingsFile(), QSettings::IniFormat};
    QString error;
    explicit SharedLibrary(QObject *parent) : QObject(parent)
    {
        library.load(settings, error);
    }
    void reload()
    {
        const auto old = library.toJson();
        const auto oldSync = library.syncToAudio;
        const auto oldError = error;
        settings.sync();
        library.load(settings, error);
        if (old != library.toJson() || oldSync != library.syncToAudio || oldError != error)
            Q_EMIT changed();
    }
    void save()
    {
        library.save(settings);
        error = settings.status() == QSettings::NoError
                    ? QString{} : QStringLiteral("Could not save the VMD music library; check permissions on the settings directory.");
        Q_EMIT changed();
    }
  Q_SIGNALS:
    void changed();
};
SharedLibrary &sharedLibrary()
{
    static QPointer<SharedLibrary> shared;
    if (!shared)
        shared = new SharedLibrary(QCoreApplication::instance());
    return *shared;
}
using LoadedTarget=MotionLoadResult;
} // namespace

struct VmdMusicWindow::Impl
{
    VmdMusicWindow &window;
    mmp::sdk::MotionPlayback *motion;
    std::vector<QPointer<QFutureWatcher<std::vector<LoadedTarget>>>> workers;
    std::function<void()> prepare;
    QString ownerIdentity, ownerName;
    SharedLibrary &shared = sharedLibrary();

    QListWidget *characters;
    QLineEdit *vmd, *expression, *music;
    QDoubleSpinBox *frame, *musicStart, *offset;
    QSlider *volume;
    QLabel *frameSeconds, *volumePercent, *status;
    QCheckBox *sync;
    QPushButton *playSelected, *playAll, *stop, *pause = nullptr;
    const bool scene;
    bool paused = false;
    qint64 pauseStart = 0, pausedNs = 0;

    struct PlaybackMusic
    {
        QString path;
        double start = 0, offset = 0;
        int volume = 100;
        bool sync = true;
    } playingMusic;
    struct ActiveTarget
    {
        mmp::sdk::MotionPlayback *motion = nullptr;
        std::function<void()> prepare;
        QString name;
        double startFrame = 0, lastFrame = 0;
        std::uint64_t revision = 0;
        bool started = false;
        mmp::sdk::MotionRef clip,expression;
        std::shared_ptr<mmp::sdk::MotionPlayback> lease;
    };
    std::vector<ActiveTarget> playingTargets;

    QAudioOutput output;
    QMediaPlayer player;
    QTimer poll, delay, loadTimeout;
    QElapsedTimer wall;
    VmdMusicClock clock;
    enum class State { Idle, LoadingMotion, LoadingAudio, Running };
    State state = State::Idle;
    QString selectedIdentity;
    quint64 generation = 0;
    qint64 observedPosition = -1;
    bool editing = false;

    explicit Impl(VmdMusicWindow &owner, mmp::sdk::MotionPlayback *controller, std::function<void()> ready,
                  QString identity, QString characterName)
        : window(owner), motion(controller), prepare(std::move(ready)),
          ownerIdentity(std::move(identity)), ownerName(std::move(characterName)), scene(owner.parentWidget() != nullptr), output(&owner),
          player(&owner), poll(&owner), delay(&owner), loadTimeout(&owner)
    {
        window.setObjectName("vmdMusicWindow");
        window.setWindowTitle(QStringLiteral("VMD 音乐管理器"));
        window.setAttribute(Qt::WA_QuitOnClose, false);
        window.resize(scene ? 560 : 820, 600);

        auto *layout = new QVBoxLayout(&window);
        auto *intro = new QLabel(
            scene ? QStringLiteral("仅控制当前场景角色。音乐留空时只播放动作。")
                  : QStringLiteral("每个桌面角色可以分别绑定身体动作和表情动作；音乐由所有角色共享。"),
            &window);
        intro->setWordWrap(true);
        layout->addWidget(intro);

        auto *columns = new QHBoxLayout;
        layout->addLayout(columns, 1);
        characters = new QListWidget(&window);
        characters->setObjectName("vmdMusicCharacters");
        if (scene) characters->hide();
        else
        {
            auto *left = new QVBoxLayout;
            columns->addLayout(left, 1);
            left->addWidget(new QLabel(QStringLiteral("桌面角色"), &window));
            characters->setMinimumWidth(260);
            left->addWidget(characters, 1);
            auto *hint = new QLabel(QStringLiteral("选中角色后，在右侧编辑它的动作绑定。"), &window);
            hint->setWordWrap(true);
            left->addWidget(hint);
        }

        auto *right = new QVBoxLayout;
        columns->addLayout(right, 2);
        auto *characterGroup = new QGroupBox(QStringLiteral("角色动作"), &window);
        if (scene) characterGroup->setTitle(ownerName);
        auto *characterForm = new QFormLayout(characterGroup);
        auto pathRow = [&](QFormLayout *form, QWidget *parent, QLineEdit *&field,
                           const char *objectName, const QString &label, bool vmdFile) {
            auto *row = new QWidget(parent);
            auto *rowLayout = new QHBoxLayout(row);
            rowLayout->setContentsMargins(0, 0, 0, 0);
            field = new QLineEdit(row);
            field->setObjectName(objectName);
            auto *recent = field->addAction(field->style()->standardIcon(QStyle::SP_ArrowDown),
                                            QLineEdit::TrailingPosition);
            recent->setObjectName(QString::fromLatin1(objectName) + QStringLiteral("Recent"));
            recent->setToolTip(QStringLiteral("最近使用的文件"));
            QObject::connect(recent, &QAction::triggered, &window,
                             [this, field, vmdFile] { showRecentMenu(field, vmdFile); });
            auto *browse = new QPushButton(QStringLiteral("浏览…"), row);
            rowLayout->addWidget(field, 1);
            rowLayout->addWidget(browse);
            QObject::connect(browse, &QPushButton::clicked, &window, [this, field, vmdFile] {
                const auto path = chooseFile(vmdFile);
                if (!path.isEmpty())
                    field->setText(path);
            });
            form->addRow(label, row);
        };
        pathRow(characterForm, characterGroup, vmd, "vmdMusicVmdPath",
                QStringLiteral("身体 VMD"), true);
        pathRow(characterForm, characterGroup, expression, "vmdMusicExpressionVmdPath",
                QStringLiteral("表情 VMD（可选）"), true);
        frame = new QDoubleSpinBox(characterGroup);
        frame->setObjectName("vmdMusicStartFrame");
        frame->setRange(0, double(std::numeric_limits<quint32>::max()));
        frame->setDecimals(0);
        frame->setSingleStep(1);
        frame->setSuffix(QStringLiteral(" frames"));
        frameSeconds = new QLabel(characterGroup);
        frameSeconds->setObjectName("vmdMusicFrameSeconds");
        auto *frameRow = new QHBoxLayout;
        frameRow->addWidget(frame);
        frameRow->addWidget(frameSeconds);
        characterForm->addRow(QStringLiteral("动作起始帧"), frameRow);
        right->addWidget(characterGroup);

        auto *musicGroup = new QGroupBox(QStringLiteral("共享音乐"), &window);
        auto *musicForm = new QFormLayout(musicGroup);
        pathRow(musicForm, musicGroup, music, "vmdMusicMusicPath", QStringLiteral("音乐"), false);
        auto spin = [&](const char *objectName, double low, double high, int decimals) {
            auto *field = new QDoubleSpinBox(musicGroup);
            field->setObjectName(objectName);
            field->setRange(low, high);
            field->setDecimals(decimals);
            field->setSingleStep(decimals ? .01 : 1);
            return field;
        };
        musicStart = spin("vmdMusicMusicStart", 0, double(std::numeric_limits<qint64>::max() / 1000), 2);
        musicStart->setSuffix(QStringLiteral(" s"));
        musicForm->addRow(QStringLiteral("音乐起始"), musicStart);
        offset = spin("vmdMusicOffset", -60, 60, 2);
        offset->setSuffix(QStringLiteral(" s"));
        offset->setToolTip(QStringLiteral("正数：音乐晚开始；负数：动作晚开始。"));
        musicForm->addRow(QStringLiteral("音乐偏移"), offset);
        volume = new QSlider(Qt::Horizontal, musicGroup);
        volume->setObjectName("vmdMusicVolume");
        volume->setRange(0, 100);
        volumePercent = new QLabel(musicGroup);
        volumePercent->setObjectName("vmdMusicVolumePercent");
        auto *volumeRow = new QHBoxLayout;
        volumeRow->addWidget(volume, 1);
        volumeRow->addWidget(volumePercent);
        musicForm->addRow(QStringLiteral("音量"), volumeRow);
        sync = new QCheckBox(QStringLiteral("同步到音乐（音乐为主时钟）"), musicGroup);
        sync->setObjectName("vmdMusicSync");
        musicForm->addRow(sync);
        right->addWidget(musicGroup);

        auto *transport = new QHBoxLayout;
        playSelected = new QPushButton(QStringLiteral("播放选中角色"), &window);
        playSelected->setObjectName("vmdMusicPlaySelected");
        playAll = new QPushButton(QStringLiteral("全部播放"), &window);
        playAll->setObjectName("vmdMusicPlayAll");
        stop = new QPushButton(QStringLiteral("停止"), &window);
        stop->setObjectName("vmdMusicStop");
        transport->addWidget(playSelected);
        transport->addWidget(playAll);
        if (scene)
        {
            playSelected->setText(QStringLiteral("播放"));
            playAll->hide();
            pause = new QPushButton(QStringLiteral("暂停"), &window);
            pause->setObjectName("vmdMusicPause");
            transport->addWidget(pause);
            QObject::connect(pause, &QPushButton::clicked, &window, [this] { togglePause(); });
        }
        transport->addWidget(stop);
        transport->addStretch(1);
        if (scene)
        {
            auto *hide = new QPushButton(QStringLiteral("收起播放器"), &window);
            hide->setObjectName("vmdMusicHide");
            transport->addWidget(hide);
            QObject::connect(hide, &QPushButton::clicked, &window, &QWidget::hide);
        }
        right->addLayout(transport);
        right->addStretch(1);

        status = new QLabel(&window);
        status->setObjectName("vmdMusicStatus");
        status->setWordWrap(true);
        status->setTextInteractionFlags(Qt::TextSelectableByMouse);
        layout->addWidget(status);

        QObject::connect(&shared, &SharedLibrary::changed, &window, [this] { refresh(); });
        if (!scene)
            QObject::connect(&VmdMusicTargets::instance(), &VmdMusicTargets::changed, &window,
                             [this] { targetsChanged(); });
        QObject::connect(characters, &QListWidget::currentRowChanged, &window, [this](int row) {
            stopPlayback();
            selectedIdentity = row >= 0 ? characters->item(row)->data(Qt::UserRole).toString()
                                        : QString{};
            fillForm();
        });
        QObject::connect(vmd, &QLineEdit::textChanged, &window, [this] { editCharacter(); });
        QObject::connect(expression, &QLineEdit::textChanged, &window, [this] { editCharacter(); });
        QObject::connect(frame, &QDoubleSpinBox::valueChanged, &window,
                         [this] { editCharacter(); });
        QObject::connect(music, &QLineEdit::textChanged, &window, [this] { editMusic(); });
        QObject::connect(musicStart, &QDoubleSpinBox::valueChanged, &window,
                         [this] { editMusic(); });
        QObject::connect(offset, &QDoubleSpinBox::valueChanged, &window, [this] { editMusic(); });
        QObject::connect(volume, &QSlider::valueChanged, &window, [this] {
            output.setVolume(float(volume->value()) / 100);
            editMusic();
        });
        QObject::connect(sync, &QCheckBox::toggled, &window, [this](bool on) { editSync(on); });
        QObject::connect(playSelected, &QPushButton::clicked, &window,
                         [this] { startPlayback(false); });
        QObject::connect(playAll, &QPushButton::clicked, &window,
                         [this] { startPlayback(true); });
        QObject::connect(stop, &QPushButton::clicked, &window, [this] { stopPlayback(); });

        player.setAudioOutput(&output);
        player.setObjectName("vmdMusicPlayer");
        output.setObjectName("vmdMusicAudioOutput");
        poll.setInterval(50);
        poll.setTimerType(Qt::PreciseTimer);
        delay.setSingleShot(true);
        delay.setTimerType(Qt::PreciseTimer);
        loadTimeout.setSingleShot(true);
        loadTimeout.setInterval(30000);
        QObject::connect(&poll, &QTimer::timeout, &window, [this] { tick(); });
        QObject::connect(&delay, &QTimer::timeout, &window, [this] {
            if (state != State::Running)
                return;
            if (std::any_of(playingTargets.begin(), playingTargets.end(),
                    [](const auto &target) {
                        return target.started && target.motion &&
                               target.motion->playingSynced();
                    }))
                player.play();
        });
        QObject::connect(&loadTimeout, &QTimer::timeout, &window, [this] {
            fail(QStringLiteral("Loading the VMD or music timed out; check the files."));
        });
        QObject::connect(&player, &QMediaPlayer::mediaStatusChanged, &window,
            [this](QMediaPlayer::MediaStatus media) {
                if (state == State::LoadingAudio &&
                    (media == QMediaPlayer::LoadedMedia || media == QMediaPlayer::BufferedMedia))
                    scheduleMotion();
                else if (state == State::Running && media == QMediaPlayer::EndOfMedia)
                    stopPlayback(QStringLiteral("Music playback finished."));
                else if (state != State::Idle && media == QMediaPlayer::InvalidMedia)
                    fail(QStringLiteral("Cannot play the music file: %1").arg(player.errorString()));
                else if (state == State::Running && media == QMediaPlayer::StalledMedia)
                    fail(QStringLiteral("Music buffering was interrupted; playback stopped."));
            });
        QObject::connect(&player, &QMediaPlayer::errorOccurred, &window,
            [this](QMediaPlayer::Error, const QString &message) {
                if (state != State::Idle)
                    fail(QStringLiteral("Music playback failed: %1").arg(message));
            });
        QObject::connect(&player, &QMediaPlayer::positionChanged, &window, [this](qint64) {
            observeAudio();
        });
        // Drop recently used files that were moved or deleted, then list the ones still bound.
        recentFiles(true);
        recentFiles(false);
        for (const auto &binding : shared.library.characters)
        {
            recordFile(binding.vmdPath, true);
            recordFile(binding.expressionVmdPath, true);
        }
        recordFile(shared.library.musicPath, false);
        refresh();
    }
    ~Impl()
    {
        stopPlayback();
        for(auto watcher:workers)if(watcher)watcher->waitForFinished();
        QObject::disconnect(&shared, nullptr, &window, nullptr);
        QObject::disconnect(&player, nullptr, &window, nullptr);
    }

    VmdMusicTarget ownerTarget() const
    {
        return {vmdMusicIdentity(ownerIdentity),
                ownerName.isEmpty() ? QStringLiteral("Current character") : ownerName, motion, prepare};
    }
    std::vector<VmdMusicTarget> candidateTargets() const
    {
        if (scene) return {ownerTarget()};
        const auto registered = VmdMusicTargets::instance().all();
        const auto own = std::find_if(registered.begin(), registered.end(),
            [this](const auto &target) { return target.motion == motion; });
        std::vector<VmdMusicTarget> result;
        if(motion&&motion->filePatterns().contains("*.vmd"))result.push_back(own==registered.end()?ownerTarget():*own);
        for (const auto &target : registered)
            if (target.motion != motion&&target.motion&&target.motion->filePatterns().contains("*.vmd"))
                result.push_back(target);
        return result;
    }
    const VmdMusicCharacterBinding *binding() const
    {
        return shared.library.find(selectedIdentity);
    }
    QString targetTitle(const VmdMusicTarget &target) const
    {
        return target.name.isEmpty() ? QStringLiteral("Character") : target.name;
    }
    QString itemText(const VmdMusicTarget &target) const
    {
        auto text = target.name.isEmpty() ? QStringLiteral("Character") : target.name;
        const auto *bound = shared.library.find(target.identity);
        if (bound && !bound->vmdPath.isEmpty())
        {
            text += QStringLiteral(" — ") + QFileInfo(bound->vmdPath).fileName();
            if (!QFileInfo(bound->vmdPath).isFile())
                text += QStringLiteral("(VMD missing)");
        }
        else
            text += QStringLiteral(" — no motion bound");
        if (bound && !bound->expressionVmdPath.isEmpty())
        {
            text += QStringLiteral(" + 表情");
            if (!QFileInfo(bound->expressionVmdPath).isFile())
                text += QStringLiteral("(missing)");
        }
        return text;
    }
    void fillForm()
    {
        const QSignalBlocker a(vmd), b(expression), c(frame), d(music), e(musicStart), f(offset),
            g(volume), h(sync);
        const auto *bound = binding();
        vmd->setText(bound ? bound->vmdPath : QString{});
        expression->setText(bound ? bound->expressionVmdPath : QString{});
        frame->setValue(bound ? bound->motionStartFrame : 0);
        music->setText(shared.library.musicPath);
        musicStart->setValue(shared.library.musicStartSeconds);
        offset->setValue(shared.library.musicOffsetSeconds);
        volume->setValue(shared.library.volume);
        sync->setChecked(shared.library.syncToAudio);
        output.setVolume(float(shared.library.volume) / 100);
        updateLabels();
        updateControls();
        if (state == State::Idle)
            status->setText(shared.error.isEmpty() ? QStringLiteral("Ready") : shared.error);
    }
    void refresh()
    {
        const QSignalBlocker block(characters);
        const auto previous = selectedIdentity;
        characters->clear();
        int selected = -1;
        for (const auto &target : candidateTargets())
        {
            auto *row = new QListWidgetItem(itemText(target), characters);
            row->setData(Qt::UserRole, target.identity);
            auto tooltip = QStringLiteral("Character: %1").arg(
                target.identity.isEmpty() ? QStringLiteral("Current character") : target.identity);
            if (const auto *bound = shared.library.find(target.identity))
            {
                tooltip += QStringLiteral("\nVMD：%1").arg(bound->vmdPath);
                if (!bound->expressionVmdPath.isEmpty())
                    tooltip += QStringLiteral("\n表情 VMD: %1").arg(bound->expressionVmdPath);
            }
            row->setToolTip(tooltip);
            if (target.identity == previous)
                selected = characters->count() - 1;
        }
        if (selected < 0 && characters->count())
            selected = 0;
        selectedIdentity = selected >= 0
            ? characters->item(selected)->data(Qt::UserRole).toString() : QString{};
        characters->setCurrentRow(selected);
        sync->setChecked(shared.library.syncToAudio);
        if (editing)
            updateLabels();
        else
            fillForm();
        if (!shared.error.isEmpty())
            status->setText(shared.error);
    }
    void updateLabels()
    {
        frameSeconds->setText(QStringLiteral("= %1 s")
            .arg(secondsForFrame(frame->value()), 0, 'f', 2));
        volumePercent->setText(QStringLiteral("%1%").arg(volume->value()));
    }
    void updateControls()
    {
        const bool hasTarget = characters->count() > 0;
        vmd->setEnabled(hasTarget);
        expression->setEnabled(hasTarget);
        frame->setEnabled(hasTarget);
        const auto *bound = binding();
        playSelected->setEnabled(state == State::Idle && bound && !bound->vmdPath.isEmpty());
        bool anyBound = false;
        for (const auto &target : candidateTargets())
        {
            const auto *binding = shared.library.find(target.identity);
            if (binding && !binding->vmdPath.isEmpty())
            {
                anyBound = true;
                break;
            }
        }
        playAll->setEnabled(state == State::Idle && anyBound);
        stop->setEnabled(state != State::Idle);
        if (pause)
        {
            pause->setEnabled(state == State::Running);
            pause->setText(paused ? QStringLiteral("继续") : QStringLiteral("暂停"));
        }
    }
    static QString recentKey(bool vmdFile)
    {
        return vmdFile ? QStringLiteral("vmdMusic/recentVmd")
                       : QStringLiteral("vmdMusic/recentMusic");
    }
    QStringList recentFiles(bool vmdFile)
    {
        const auto stored = shared.settings.value(recentKey(vmdFile)).toStringList();
        QStringList valid;
        for (const auto &path : stored)
        {
            if (!QFileInfo(path).isFile() || valid.contains(path))
                continue;
            valid.push_back(path);
            if (valid.size() >= 10)
                break;
        }
        if (valid != stored)
        {
            shared.settings.setValue(recentKey(vmdFile), valid);
            shared.settings.sync();
        }
        return valid;
    }
    void recordFile(const QString &path, bool vmdFile)
    {
        if (path.isEmpty() || !QFileInfo(path).isFile())
            return;
        auto recent = recentFiles(vmdFile);
        if (!recent.isEmpty() && recent.front() == path)
            return;
        recent.removeAll(path);
        recent.prepend(path);
        while (recent.size() > 10)
            recent.removeLast();
        shared.settings.setValue(recentKey(vmdFile), recent);
        shared.settings.sync();
    }
    void showRecentMenu(QLineEdit *field, bool vmdFile)
    {
        QMenu menu(&window);
        const auto recent = recentFiles(vmdFile);
        if (recent.isEmpty())
            menu.addAction(QStringLiteral("（还没有最近使用的文件）"))->setEnabled(false);
        for (const auto &path : recent)
        {
            auto *action = menu.addAction(QFileInfo(path).fileName());
            action->setToolTip(path);
            QObject::connect(action, &QAction::triggered, &window, [field, path] {
                field->setText(path);
                field->setCursorPosition(int(field->text().size()));
            });
        }
        const auto size = menu.sizeHint();
        menu.exec(field->mapToGlobal(QPoint(field->width() - size.width(), field->height())));
    }
    QString chooseFile(bool vmdFile)
    {
        const auto key = vmdFile ? "vmdMusic/lastVmdDir" : "vmdMusic/lastMusicDir";
        const auto path = QFileDialog::getOpenFileName(&window,
            vmdFile ? QStringLiteral("选择 VMD 动作") : QStringLiteral("选择音乐"),
            shared.settings.value(key, QDir::homePath()).toString(),
            vmdFile ? QStringLiteral("VMD motion (*.vmd);;All files (*)")
                    : QStringLiteral("Music (*.mp3 *.wav *.ogg *.flac *.m4a *.aac *.opus);;All files (*)"));
        if (!path.isEmpty())
        {
            shared.settings.setValue(key, QFileInfo(path).absolutePath());
            shared.settings.sync();
        }
        return path.isEmpty() ? QString{} : QFileInfo(path).absoluteFilePath();
    }
    void editCharacter()
    {
        if (editing)
            return;
        const QScopedValueRollback<bool> guard(editing, true);
        auto &bound = shared.library.ensure(selectedIdentity);
        bound.vmdPath = absolutePath(vmd->text());
        bound.expressionVmdPath = absolutePath(expression->text());
        bound.motionStartFrame = frame->value();
        recordFile(bound.vmdPath, true);
        recordFile(bound.expressionVmdPath, true);
        shared.save();
        updateControls();
    }
    void editMusic()
    {
        if (editing)
            return;
        const QScopedValueRollback<bool> guard(editing, true);
        shared.library.musicPath = absolutePath(music->text());
        shared.library.musicStartSeconds = musicStart->value();
        shared.library.musicOffsetSeconds = offset->value();
        shared.library.volume = volume->value();
        output.setVolume(float(volume->value()) / 100);
        recordFile(shared.library.musicPath, false);
        shared.save();
    }
    void editSync(bool on)
    {
        if (editing)
            return;
        stopPlayback();
        const QScopedValueRollback<bool> guard(editing, true);
        shared.library.syncToAudio = on;
        shared.save();
    }
    void targetsChanged()
    {
        if (state == State::Running)
        {
            if (pruneMissingTargets() && playingTargets.empty())
                stopPlayback(QStringLiteral("The character left the desktop."), false);
        }
        else if (state != State::Idle && missingPlayingTarget())
            stopPlayback(QStringLiteral("A playing character left the desktop."));
        refresh();
    }
    bool missingPlayingTarget() const
    {
        if (state == State::Idle)
            return false;
        const auto registered = VmdMusicTargets::instance().all();
        for (const auto &target : playingTargets)
        {
            if (target.motion == motion)
                continue;
            const auto found = std::find_if(registered.begin(), registered.end(),
                [&](const auto &candidate) { return candidate.motion == target.motion; });
            if (found == registered.end())
                return true;
        }
        return false;
    }
    bool pruneMissingTargets()
    {
        const auto registered = VmdMusicTargets::instance().all();
        const auto before = playingTargets.size();
        std::erase_if(playingTargets, [&](const auto &target) {
            if (target.motion == motion)
                return false;
            return std::none_of(registered.begin(), registered.end(),
                [&](const auto &candidate) { return candidate.motion == target.motion; });
        });
        return playingTargets.size() != before;
    }
    void stopPlayback(const QString &message = QStringLiteral("Ready"), bool stopMotion = true)
    {
        if (state == State::Running && stopMotion)
            for (const auto &target : playingTargets)
                if (target.started && target.motion &&
                    target.motion->commandRevision() == target.revision &&
                    (target.motion->playingSynced() || target.motion->syncedEnding()))
                    target.motion->stop();
        playingTargets.clear();
        state = State::Idle;
        paused = false;
        pausedNs = 0;
        ++generation;
        poll.stop();
        delay.stop();
        loadTimeout.stop();
        player.stop();
        player.setSource({});
        wall.invalidate();
        observedPosition = -1;
        status->setText(message);
        updateControls();
    }
    void fail(const QString &message)
    {
        stopPlayback(QStringLiteral("Error: %1").arg(message));
    }
    void startPlayback(bool all)
    {
        stopPlayback();
        const auto candidates = candidateTargets();
        std::vector<VmdMusicTarget> selected;
        if (all)
        {
            for (const auto &target : candidates)
            {
                const auto *bound = shared.library.find(target.identity);
                if (bound && !bound->vmdPath.isEmpty())
                    selected.push_back(target);
            }
            if (selected.empty())
                return fail(QStringLiteral("No character has a VMD motion bound yet; choose motions for characters first."));
        }
        else
        {
            const auto found = std::find_if(candidates.begin(), candidates.end(),
                [&](const auto &target) { return target.identity == selectedIdentity; });
            if (found == candidates.end())
                return fail(QStringLiteral("The selected character is not on the desktop."));
            const auto *bound = shared.library.find(found->identity);
            if (!bound || bound->vmdPath.isEmpty())
                return fail(QStringLiteral("The selected character has no VMD motion bound."));
            selected.push_back(*found);
        }

        playingMusic.path = shared.library.musicPath;
        playingMusic.start = shared.library.musicStartSeconds;
        playingMusic.offset = shared.library.musicOffsetSeconds;
        playingMusic.volume = shared.library.volume;
        playingMusic.sync = shared.library.syncToAudio;
        const bool silent = scene && playingMusic.path.isEmpty();
        if (!silent && !QFileInfo(playingMusic.path).isFile())
            return fail(QStringLiteral("Music is not bound or the file is missing: %1").arg(playingMusic.path));

        playingTargets.clear();
        std::vector<MotionLoadRequest> requests;
        for (const auto &target : selected)
        {
            const auto *bound = shared.library.find(target.identity);
            if (!bound || !QFileInfo(bound->vmdPath).isFile())
                return fail(QStringLiteral("%1's VMD file is missing: %2")
                    .arg(targetTitle(target), bound ? bound->vmdPath : QString{}));
            if (!bound->expressionVmdPath.isEmpty() && !QFileInfo(bound->expressionVmdPath).isFile())
                return fail(QStringLiteral("%1's expression VMD file is missing: %2")
                    .arg(targetTitle(target), bound->expressionVmdPath));
            ActiveTarget active;
            active.motion = target.motion;
            active.lease=target.lease?target.lease:std::shared_ptr<mmp::sdk::MotionPlayback>(target.motion,[](auto*){});
            active.prepare = target.prepare;
            active.name = targetTitle(target);
            active.startFrame = bound->motionStartFrame;
            active.revision = target.motion->commandRevision();
            playingTargets.push_back(std::move(active));
            requests.push_back({playingTargets.back().lease,QUrl::fromLocalFile(bound->vmdPath),bound->expressionVmdPath.isEmpty()?QUrl{}:QUrl::fromLocalFile(bound->expressionVmdPath)});
        }
        if (playingTargets.empty())
            return fail(QStringLiteral("No characters to play."));
        if (!silent && (!player.isAvailable() || QMediaDevices::audioOutputs().isEmpty()))
            return fail(QStringLiteral("Audio unavailable: no audio output device or player."));

        if (!silent) output.setDevice(QMediaDevices::defaultAudioOutput());
        state = State::LoadingMotion;
        status->setText(QStringLiteral("Loading VMD and music…"));
        updateControls();
        loadTimeout.start();
        poll.start();
        const auto request = generation;
        auto *watcher = new QFutureWatcher<std::vector<LoadedTarget>>(&window);workers.push_back(watcher);
        QObject::connect(watcher, &QFutureWatcher<std::vector<LoadedTarget>>::finished, &window,
            [this, watcher, request] {
                const auto results = watcher->result();
                watcher->deleteLater();
                if (request != generation || state != State::LoadingMotion)
                    return;
                if (interrupted())
                    return;
                if (results.size() != playingTargets.size())
                    return fail(QStringLiteral("The VMD load result is incomplete."));
                for (size_t i = 0; i < results.size(); ++i)
                {
                    if (!results[i].clip)
                        return fail(QStringLiteral("Could not load %1's VMD: %2")
                            .arg(playingTargets[i].name, results[i].error));
                }
                for (size_t i = 0; i < results.size(); ++i)
                {
                    auto &target = playingTargets[i];
                    target.clip = results[i].clip;
                    target.expression = results[i].expression;
                    target.startFrame = std::clamp(target.startFrame, 0., target.clip->durationSeconds*30.);
                    target.lastFrame = target.clip->durationSeconds*30.;
                    if (target.prepare)
                        target.prepare();
                    target.motion->prepareForPlayback();
                    target.revision = target.motion->commandRevision();
                }
                state = State::LoadingAudio;
                if (playingMusic.path.isEmpty()) startTargets(0);
                else player.setSource(QUrl::fromLocalFile(playingMusic.path));
            });
        watcher->setFuture(QtConcurrent::run([requests=std::move(requests)]{return prepareMotionTargets(requests);}));
    }
    void scheduleMotion()
    {
        const auto request = generation;
        // GStreamer in Qt 6.8.0 can still update seekability after LoadedMedia.
        // Defer until the backend finishes handling its pending load messages.
        QTimer::singleShot(0, &window, [this, request] {
            if (request != generation || state != State::LoadingAudio)
                return;
            const auto media = player.mediaStatus();
            if (media == QMediaPlayer::LoadedMedia || media == QMediaPlayer::BufferedMedia)
                beginMotion();
        });
    }
    bool interrupted()
    {
        if (state != State::LoadingMotion && state != State::LoadingAudio)
            return false;
        const bool replaced = std::any_of(playingTargets.begin(), playingTargets.end(),
            [](const auto &target) { return target.motion->commandRevision() != target.revision; });
        if (!replaced)
            return false;
        stopPlayback(QStringLiteral("Playback was cancelled by a new character motion."), true);
        return true;
    }
    bool pruneRunningTargets()
    {
        bool changed = false;
        for (auto it = playingTargets.begin(); it != playingTargets.end();)
        {
            auto &target = *it;
            if (!target.started)
            {
                ++it;
                continue;
            }
            if (target.motion->commandRevision() != target.revision ||
                target.motion->syncedEnding() || !target.motion->playingSynced())
            {
                it = playingTargets.erase(it);
                changed = true;
                continue;
            }
            if ((target.motion->positionSeconds()*30.) >= target.lastFrame)
            {
                // At the final frame the first render may not have released the callback yet.
                target.motion->stop();
                it = playingTargets.erase(it);
                changed = true;
                continue;
            }
            ++it;
        }
        if (changed && playingTargets.empty())
            stopPlayback(QStringLiteral("Motion playback finished."), false);
        return changed;
    }
    void beginMotion()
    {
        if (interrupted())
            return;
        if (playingTargets.empty())
            return fail(QStringLiteral("No characters to play."));
        if (!player.hasAudio())
            return fail(QStringLiteral("The file has no playable audio track."));
        if (player.duration() <= 0 || playingMusic.start >= double(player.duration()) / 1000)
            return fail(QStringLiteral("The music start time is beyond the track length."));
        if (playingMusic.start > 0 && !player.isSeekable())
            return fail(QStringLiteral("The music cannot seek to the requested start time."));
        const auto position = qRound64(playingMusic.start * 1000);
        player.setPosition(position);
        startTargets(position);
    }
    void startTargets(qint64 position)
    {
        const bool silent = playingMusic.path.isEmpty();
        if (silent) playingMusic.offset = 0;
        output.setVolume(float(playingMusic.volume) / 100);
        loadTimeout.stop();
        clock.reset(double(position) / 1000, playingMusic.offset, playingMusic.sync);
        wall.start();
        state = State::Running;
        QString error;
        std::vector<ActiveTarget *> started;
        for (auto &target : playingTargets)
        {
            if (!target.motion->play(target.clip, target.startFrame/30.,
                    [this] { return clock.motionSeconds(wallSeconds()); }, target.expression, &error))
            {
                for (auto *item : started)
                    item->motion->stop();
                return fail(error);
            }
            target.started = true;
            target.revision = target.motion->commandRevision();
            started.push_back(&target);
        }
        updateControls();
        status->setText(QStringLiteral("Playing…"));
        poll.start();
        if (silent) return;
        if (playingMusic.offset > 0)
            delay.start(qRound(playingMusic.offset * 1000));
        else
            player.play();
    }
    double wallSeconds() const
    {
        return wall.isValid() ? double((paused ? pauseStart : wall.nsecsElapsed()) - pausedNs) / 1e9 : 0.;
    }
    void togglePause()
    {
        if (!scene || state != State::Running) return;
        paused = !paused;
        if (paused)
        {
            pauseStart = wall.nsecsElapsed();
            delay.stop();
            if (!playingMusic.path.isEmpty()) player.pause();
            status->setText(QStringLiteral("已暂停"));
        }
        else
        {
            pausedNs += wall.nsecsElapsed() - pauseStart;
            const int wait = qRound((playingMusic.offset - wallSeconds()) * 1000);
            if (wait > 0) delay.start(wait);
            else if (!playingMusic.path.isEmpty()) player.play();
        }
        updateControls();
    }
    void observeAudio()
    {
        if (state != State::Running || paused || player.playbackState() != QMediaPlayer::PlayingState)
            return;
        const auto position = player.position();
        if (position == observedPosition)
            return;
        observedPosition = position;
        clock.observe(wallSeconds(), double(position) / 1000);
    }
    void tick()
    {
        if (state == State::LoadingMotion || state == State::LoadingAudio)
        {
            interrupted();
            return;
        }
        if (state != State::Running)
            return;
        if (pruneRunningTargets())
        {
            if (state != State::Running)
                return;
        }
        if (state != State::Running || playingTargets.empty() || paused)
            return;
        if (playingMusic.path.isEmpty())
        {
            status->setText(QStringLiteral("VMD · %1 s").arg(playingTargets.front().motion->positionSeconds(), 0, 'f', 2));
            return;
        }
        observeAudio();
        status->setText(QStringLiteral("Playing: %1 characters · music %2 / %3 s")
            .arg(int(playingTargets.size()))
            .arg(double(player.position()) / 1000, 0, 'f', 2)
            .arg(double(player.duration()) / 1000, 0, 'f', 2));
    }
};

VmdMusicWindow::VmdMusicWindow(mmp::sdk::MotionPlayback&motion,std::function<void()>prepare,QString identity,QString name)
    :VmdMusicWindow(&motion,std::move(prepare),std::move(identity),std::move(name)){}
VmdMusicWindow::VmdMusicWindow(mmp::sdk::MotionPlayback *motion, std::function<void()> prepare,
                               QString identity, QString name, QWidget *sceneParent)
    : QWidget(sceneParent, Qt::Window), impl(std::make_unique<Impl>(*this, motion, std::move(prepare),
                                                   std::move(identity), std::move(name)))
{
}
VmdMusicWindow::~VmdMusicWindow() = default;
bool VmdMusicWindow::paused() const { return impl->paused; }
void VmdMusicWindow::togglePause() { impl->togglePause(); }
void VmdMusicWindow::stop() { impl->stopPlayback(); }
void VmdMusicWindow::closeEvent(QCloseEvent *event)
{
    if (!impl->scene) impl->stopPlayback();
    event->accept();
}
void VmdMusicWindow::showEvent(QShowEvent *event)
{
    impl->shared.reload();
    impl->refresh();
    QWidget::showEvent(event);
}

namespace
{
class ScenePlayer final : public sdk::SceneMotion
{
    PetMotion motion;
    VmdMusicWindow window;

  public:
    ScenePlayer(QWidget *parent, const QString &path, const QString &name)
        : window(&motion, {}, path, name, parent)
    {
        motion.setAutomatic(false);
        motion.setAuthoredIdle(true);
    }
    void showPlayer() override
    {
        window.showNormal();
        window.raise();
        window.activateWindow();
    }
    bool playing() const override { return motion.playing(); }
    bool paused() const override { return window.paused(); }
    void togglePause() override { window.togglePause(); }
    void stop() override { window.stop(); }
    void apply(RigBridge &rig, RigPose &pose, double dt) override
    {
        motion.apply(rig, pose, paused() ? 0 : dt);
    }
};
}

std::unique_ptr<sdk::SceneMotion> makeSceneMotion(QWidget *parent, const QString &path, const QString &name)
{
    if (!parent || path.isEmpty()) return {};
    return std::make_unique<ScenePlayer>(parent, path, name);
}
} // namespace mmp::qtapp
#include "VmdMusicWindow.moc"
