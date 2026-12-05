// SPDX-License-Identifier: MIT
#include "DesktopPet.hpp"
#include "pmx/OriginalModel.hpp"
#include "PetMotion.hpp"
#include "RigBridge.hpp"
#include "VmdMotion.hpp"
#include "VmdMusicLibrary.hpp"
#include "VmdMusicClock.hpp"
#include "VmdMusicTargets.hpp"
#include "VmdMusicWindow.hpp"
#include "QtTestSupport.hpp"
#include <QDataStream>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QSlider>
#include <QStandardPaths>
#include <QTimer>
#include <QMediaPlayer>
#include <QMediaDevices>
#include <QAudioDevice>
#include <QAction>
#include <QMenu>
#include <QPointer>
#include <QMessageBox>
#include <QThread>
#include <QSettings>
#include <QTemporaryDir>
#include <cmath>
#include <cstdio>
#include <string>

using namespace mmp::qtapp;
using mmptest::require;
namespace
{
void near(double value, double expected, const char *message)
{
    require(std::abs(value - expected) < 1e-7, message);
}
using namespace mmp;
Model skeleton()
{
    Model model;
    auto node = [&](std::string name, int parent, Vec3 p) {
        Node n;
        n.path = n.name = std::move(name);
        n.parent = parent;
        n.position = p;
        model.nodes.push_back(n);
    };
    node("Root", -1, {});
    node("Hip", 0, {0, .9f, 0});
    node("Spine", 1, {0, .14f, 0});
    node("Neck", 2, {0, .25f, 0});
    node("Head", 3, {0, .11f, 0});
    for (int side = 0; side < 2; ++side)
    {
        const std::string prefix = side == 0 ? "L_" : "R_";
        const float sign = side == 0 ? 1.f : -1.f;
        const int start = int(model.nodes.size());
        node(prefix + "Thigh", 1, {sign * .10f, 0, 0});
        node(prefix + "Calf", start, {0, -.44f, -.015f});
        node(prefix + "Foot", start + 1, {0, -.44f, .015f});
        node(prefix + "UpperArm", 2, {sign * .16f, .19f, 0});
        node(prefix + "ForeArm", start + 3, {sign * .27f, -.03f, 0});
        node(prefix + "Hand", start + 4, {sign * .22f, -.03f, 0});
    }
    Primitive part;
    part.node = 4;
    MorphTarget blink;
    blink.name = "Blink";
    part.morphs.push_back(blink);
    part.morphWeights.push_back(0);
    MorphTarget mouth;
    mouth.name = "MouthOpen";
    part.morphs.push_back(mouth);
    part.morphWeights.push_back(0);
    model.primitives.push_back(part);
    return model;
}
void writeMotion(const QString &path, int last = 90)
{
    QFile file(path);
    require(file.open(QIODevice::WriteOnly), "could not write music VMD fixture");
    QDataStream out(&file);
    out.setByteOrder(QDataStream::LittleEndian);
    out.setFloatingPointPrecision(QDataStream::SinglePrecision);
    const auto header = QByteArray("Vocaloid Motion Data 0002").leftJustified(50, 0);
    out.writeRawData(header.constData(), header.size());
    out << quint32(2);
    for (int frame : {0, last})
    {
        const auto name = QByteArray::fromHex("835a8393835e815b").leftJustified(15, 0);
        out.writeRawData(name.constData(), name.size());
        out << quint32(frame) << float(frame) / 30 << 0.f << 0.f << 0.f << 0.f << 0.f << 1.f;
        const QByteArray curves(64, 20);
        out.writeRawData(curves.constData(), curves.size());
    }
    out << quint32(0);
}
void writeMorphMotion(const QString &path, const QByteArray &name = QByteArray::fromHex("82a0"),
                      int last = 60)
{
    QFile file(path);
    require(file.open(QIODevice::WriteOnly), "could not write morph VMD fixture");
    QDataStream out(&file);
    out.setByteOrder(QDataStream::LittleEndian);
    out.setFloatingPointPrecision(QDataStream::SinglePrecision);
    const auto header = QByteArray("Vocaloid Motion Data 0002").leftJustified(50, 0);
    out.writeRawData(header.constData(), header.size());
    out << quint32(0); // no bones: a pure expression clip
    out << quint32(2);
    for (int frame : {0, last})
    {
        const auto field = name.leftJustified(15, 0);
        out.writeRawData(field.constData(), field.size());
        // Morph weights are 0..1, so the ramp closes over the clip length.
        out << quint32(frame) << float(frame) / float(last);
    }
}
void expressionTests(const QString &directory)
{
    const auto bodyPath = directory + "/expression_body.vmd";
    const auto expressionPath = directory + "/expression_face.vmd";
    writeMotion(bodyPath);
    writeMorphMotion(expressionPath);
    Scene scene{skeleton()};
    RigBridge rig{scene};
    const auto rest = rig.ReadPose();
    const auto mouth = rig.Description().morphAliases.find(L"あ");
    require(mouth != rig.Description().morphAliases.end(), "test skeleton lacks mouth morph alias");
    PetMotion motion(directory);
    motion.setAutomatic(false);
    double seconds = 0;
    QString error;
    auto render = [&](double dt = 1. / 60) {
        auto pose = rest;
        motion.apply(rig, pose, dt);
        rig.ApplyPose(pose);
        return pose;
    };
    const auto body = std::make_shared<const VmdMotion>(bodyPath);
    const auto expression = std::make_shared<const VmdMotion>(expressionPath);
    require(motion.playVmdFrom(body, 15, [&] { return seconds; }, expression, error),
            "expression VMD failed to start");
    auto pose = render();
    near(pose.morphKeys[size_t(mouth->second)].value, 0, "expression VMD changed frame 0");
    seconds = 1;
    pose = render();
    near(pose.morphKeys[size_t(mouth->second)].value, .5, "expression VMD did not follow music time");
    near(motion.currentFrame(), 45, "expression VMD disturbed the body start frame");
    seconds = 2;
    pose = render();
    near(pose.morphKeys[size_t(mouth->second)].value, 1, "expression VMD did not reach full weight");
    require(motion.playVmd(bodyPath, error), "ordinary VMD replacement failed");
    render(.5);
    pose = render();
    near(pose.morphKeys[size_t(mouth->second)].value, 0, "expression layer survived body replacement");
}
void motionTests(const QString &directory)
{
    const auto path = directory + "/motion.vmd";
    writeMotion(path);
    Scene scene{skeleton()};
    RigBridge rig{scene};
    const auto rest = rig.ReadPose();
    PetMotion motion(directory);
    motion.setAutomatic(false);
    auto advance = [&](double dt = 1. / 60) {
        auto pose = rest;
        motion.apply(rig, pose, dt);
        rig.ApplyPose(pose);
    };
    advance();
    double seconds = 0;
    QString error;
    require(motion.playVmdFrom(path, 15, [&] { return seconds; }, error), "synced VMD failed to start");
    require(motion.playingSynced() && !motion.syncedEnding(), "synced start flags incorrect");
    advance();
    near(motion.currentFrame(), 15, "synced VMD did not hold start frame");
    seconds = 1;
    advance(.2);
    near(motion.currentFrame(), 45, "low FPS changed external clock speed");
    seconds = 2;
    advance(.001);
    near(motion.currentFrame(), 75, "external clock did not jump forward");
    seconds = .5;
    advance();
    near(motion.currentFrame(), 30, "external clock seek did not jump backward");
    seconds = 20;
    advance();
    near(motion.currentFrame(), 90, "external clock exceeded last frame");
    require(motion.syncedEnding(), "natural synced end not reported");
    for (int i = 0; i < 60; ++i) advance();
    require(!motion.playingSynced() && !motion.syncedEnding(), "synced fade did not finish");

    auto token = std::make_shared<int>(1);
    std::weak_ptr<int> weak = token;
    require(motion.playVmdFrom(path, 0, [token] { return 0.; }, error), "synced restart failed");
    token.reset();
    motion.stop();
    require(weak.expired() && !motion.playingSynced(), "stop retained clock capture");
    require(motion.playVmdFrom(path, 1000, [&] { return 0.; }, error), "clamped start failed");
    near(motion.currentFrame(), 90, "start frame not clamped to clip");
    motion.reset();
    require(!motion.playingSynced(), "reset retained synced playback");
    require(motion.playVmdFrom(path, -1, [&] { return 0.; }, error), "negative start failed");
    near(motion.currentFrame(), 0, "negative start not clamped");
    require(motion.playVmd(path, error), "ordinary VMD replacement failed");
    require(!motion.playingSynced(), "ordinary VMD retained old clock");
    advance(.1);
    near(motion.currentFrame(), 3, "ordinary VMD no longer uses delta time");
    require(motion.playVmdFrom(path, 0, [&] { return 0.; }, error), "synced activity start failed");
    motion.setActivity(PetActivity::Walk);
    require(!motion.playingSynced(), "activity change did not interrupt synced motion");
    motion.setActivity(PetActivity::Idle);
    require(motion.playVmdFrom(path, 0, [&] { return 0.; }, error), "synced click start failed");
    require(motion.react(true) && !motion.playingSynced(), "click did not interrupt synced preview");
    require(motion.playVmdFrom(path, 0, [&] { return 0.; }, error), "synced model start failed");
    motion.setCharacterPath({});
    require(!motion.playingSynced(), "model change retained external clock");
    require(!motion.playVmdFrom(directory + "/missing.vmd", 0, [] { return 0.; }, error) &&
                !error.isEmpty(), "missing VMD should return an error");
    auto clip = std::make_shared<const VmdMotion>(path);
    require(motion.playVmdFrom(clip, 30, [] { return 0.; }, error), "preloaded immutable clip failed");
    advance();
    near(motion.currentFrame(), 30, "preloaded clip lost start frame");
}
void libraryTests(const QString &directory)
{
    VmdMusicLibrary library;
    library.characters.push_back({directory + "/miku.pmx", directory + "/dance.vmd",
                                  directory + "/expression.vmd", 45});
    library.characters.push_back({directory + "/rin.pmx", directory + "/other.vmd", {}, 0});
    library.musicPath = directory + "/song.wav";
    library.musicStartSeconds = 12.5;
    library.musicOffsetSeconds = -1.25;
    library.volume = 73;
    library.syncToAudio = false;
    QString error;
    VmdMusicLibrary restored;
    require(restored.fromJson(library.toJson(), error), "valid library JSON did not load");
    require(error.isEmpty() && restored.characters.size() == 2, "JSON order/count lost");
    const auto &binding = restored.characters.front();
    require(binding.characterPath == directory + "/miku.pmx" &&
                binding.vmdPath == directory + "/dance.vmd" &&
                binding.expressionVmdPath == directory + "/expression.vmd",
            "JSON lost character binding strings");
    near(binding.motionStartFrame, 45, "JSON lost motion start");
    require(restored.characters.back().expressionVmdPath.isEmpty(), "JSON invented an expression VMD");
    require(restored.musicPath == directory + "/song.wav" && restored.volume == 73,
            "JSON lost shared music");
    near(restored.musicStartSeconds, 12.5, "JSON lost music start");
    near(restored.musicOffsetSeconds, -1.25, "JSON lost music offset");
    require(restored.find(directory + "/miku.pmx") && !restored.find(directory + "/absent.pmx"),
            "binding lookup failed");
    auto &extra = restored.ensure(directory + "/extra.pmx");
    require(extra.characterPath == directory + "/extra.pmx" &&
                &extra == &restored.ensure(directory + "/extra.pmx"),
            "ensure did not reuse the character binding");
    require(restored.characters.size() == 3, "ensure duplicated a character");
    {
        QSettings settings(directory + "/desktop.ini", QSettings::IniFormat);
        library.save(settings);
    }
    QSettings settings(directory + "/desktop.ini", QSettings::IniFormat);
    require(restored.load(settings, error) && !restored.syncToAudio, "settings lost sync switch");
    require(restored.toJson() == library.toJson(), "settings changed library data/order");

    require(restored.fromJson(
                R"({"characters":[{"vmd":"relative.vmd","unknown":123}],"music":"relative.wav"})",
                error),
            "missing/unknown fields rejected");
    const auto &defaults = restored.characters.front();
    require(QFileInfo(defaults.vmdPath).isAbsolute() && QFileInfo(restored.musicPath).isAbsolute(),
            "defaults lost absolute paths");
    require(defaults.expressionVmdPath.isEmpty() && restored.volume == 100,
            "wrong default expression VMD/volume");
    near(defaults.motionStartFrame, 0, "wrong default frame");
    near(restored.musicStartSeconds, 0, "wrong default music start");
    near(restored.musicOffsetSeconds, 0, "wrong default offset");
    require(restored.fromJson(
                R"({"characters":[{"character":"a.pmx","motionStartFrame":-30},{"character":"b.pmx"}],"musicStartSeconds":-1,"musicOffsetSeconds":120,"volume":999})",
                error),
            "out of range JSON rejected");
    near(restored.characters[0].motionStartFrame, 0, "negative frame not clamped");
    near(restored.musicStartSeconds, 0, "negative music start not clamped");
    near(restored.musicOffsetSeconds, 60, "positive offset not clamped");
    require(restored.volume == 100, "volume not clamped");
    require(restored.fromJson(
                R"({"characters":[{"character":"a.pmx"}],"musicOffsetSeconds":-120,"volume":-5})",
                error),
            "negative offset JSON rejected");
    near(restored.musicOffsetSeconds, -60, "negative offset not clamped");
    require(restored.volume == 0, "negative volume not clamped");
    require(!restored.fromJson("broken json", error) && !error.isEmpty() &&
                restored.characters.empty(),
            "damaged JSON did not yield empty library and error");
    require(!restored.fromJson("[]", error) && restored.characters.empty(),
            "non-object JSON accepted");
    require(restored.fromJson("{}", error) && restored.characters.empty() &&
                restored.musicPath.isEmpty() && restored.volume == 100,
            "empty object should load defaults");
    require(restored.fromJson(
                R"({"characters":[{"character":"same.pmx","vmd":"a.vmd"},{"character":"same.pmx","vmd":"b.vmd"}]})",
                error) &&
                restored.characters.size() == 1,
            "duplicate character bindings were not merged");
    QSettings empty(directory + "/empty.ini", QSettings::IniFormat);
    require(restored.load(empty, error) && restored.syncToAudio && restored.characters.empty() &&
                restored.musicPath.isEmpty(),
            "sync/empty defaults incorrect");
    for (int seconds = 0; seconds <= 3; ++seconds)
    {
        near(secondsForFrame(seconds * 30), seconds, "VMD seconds conversion is not 30fps");
        near(frameForSeconds(seconds), seconds * 30, "VMD frames conversion is not 30fps");
    }
}
template<class T> T *control(QWidget &window, const char *name)
{
    auto *widget = window.findChild<T *>(QString::fromLatin1(name));
    require(widget, "missing VMD music control");
    return widget;
}
int characterRow(QWidget &window, const QString &identity)
{
    auto *list = control<QListWidget>(window, "vmdMusicCharacters");
    const auto wanted = vmdMusicIdentity(identity);
    for (int row = 0; row < list->count(); ++row)
        if (list->item(row)->data(Qt::UserRole).toString() == wanted)
            return row;
    return -1;
}
void windowTests(const QString &directory)
{
    writeMotion(directory + "/motion.vmd");
    writeMotion(directory + "/other.vmd");
    writeMorphMotion(directory + "/expression.vmd");
    PetMotion motion(directory), otherMotion(directory), sharedMotion(directory);
    motion.setAutomatic(false);
    otherMotion.setAutomatic(false);
    sharedMotion.setAutomatic(false);
    VmdMusicTargets::instance().add({directory + "/other.pmx", "Other", &sharedMotion, [] {}});
    VmdMusicWindow window(motion, [] {}, directory + "/owner.pmx", "Owner");
    window.show();
    auto *list = control<QListWidget>(window, "vmdMusicCharacters");
    auto *vmd = control<QLineEdit>(window, "vmdMusicVmdPath");
    auto *expression = control<QLineEdit>(window, "vmdMusicExpressionVmdPath");
    auto *frame = control<QDoubleSpinBox>(window, "vmdMusicStartFrame");
    auto *music = control<QLineEdit>(window, "vmdMusicMusicPath");
    auto *musicStart = control<QDoubleSpinBox>(window, "vmdMusicMusicStart");
    auto *offset = control<QDoubleSpinBox>(window, "vmdMusicOffset");
    auto *volume = control<QSlider>(window, "vmdMusicVolume");
    auto *sync = control<QCheckBox>(window, "vmdMusicSync");
    auto *playSelected = control<QPushButton>(window, "vmdMusicPlaySelected");
    auto *playAll = control<QPushButton>(window, "vmdMusicPlayAll");
    auto *stop = control<QPushButton>(window, "vmdMusicStop");
    auto *status = control<QLabel>(window, "vmdMusicStatus");
    require(list->count() == 2 && list->item(0)->text().contains("Owner") &&
                list->item(1)->text().contains("Other"),
            "manager did not list every desktop character");
    require(!playSelected->isEnabled() && !playAll->isEnabled(),
            "unbound characters enabled playback");
    require(vmd->isEnabled() && expression->isEnabled() && music->isEnabled(),
            "binding fields should be editable");

    vmd->setText(directory + "/motion.vmd");
    expression->setText(directory + "/expression.vmd");
    frame->setValue(45);
    require(control<QLabel>(window, "vmdMusicFrameSeconds")->text().contains("1.50"),
            "frame/seconds label incorrect");
    require(list->item(characterRow(window, directory + "/owner.pmx"))->text().contains("motion.vmd"),
            "binding did not appear in the character list");
    const auto ini = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) +
                     "/desktop.ini";
    QString error;
    VmdMusicLibrary library;
    auto reload = [&] {
        QSettings settings(ini, QSettings::IniFormat);
        return library.load(settings, error);
    };
    require(reload(), "edited character binding no longer loads");
    auto *owner = library.find(vmdMusicIdentity(directory + "/owner.pmx"));
    require(owner && owner->vmdPath == directory + "/motion.vmd" &&
                owner->expressionVmdPath == directory + "/expression.vmd",
            "character binding did not save");
    near(owner->motionStartFrame, 45, "frame editor did not persist");
    require(playSelected->isEnabled() && playAll->isEnabled(),
            "bound character did not enable playback");
    require(vmd->actions().size() == 1 && expression->actions().size() == 1 &&
                music->actions().size() == 1,
            "VMD and music fields lack the recent-file dropdown");
    auto recentIni = [&] { return QSettings(ini, QSettings::IniFormat); };
    const auto recentVmd = recentIni().value("vmdMusic/recentVmd").toStringList();
    require(recentVmd.contains(directory + "/motion.vmd") &&
                recentVmd.contains(directory + "/expression.vmd"),
            "recent VMD list did not record the bound files");
    const auto recentMusic = directory + "/recent-song.wav";
    {
        QFile file(recentMusic);
        require(file.open(QIODevice::WriteOnly), "recent music fixture could not be created");
        file.write("RIFF", 4);
    }
    music->setText(recentMusic);
    require(recentIni().value("vmdMusic/recentMusic").toStringList().contains(recentMusic),
            "recent music list did not record the chosen file");
    require(QFile::remove(recentMusic), "recent music fixture could not be removed");
    {
        VmdMusicWindow reopened(motion, [] {}, directory + "/owner.pmx", "Owner");
        require(!recentIni().value("vmdMusic/recentMusic").toStringList().contains(recentMusic),
                "recent file list kept paths that no longer exist");
    }
    music->setText(directory + "/song.wav");

    VmdMusicWindow second(otherMotion, [] {}, directory + "/other.pmx", "Other");
    second.show();
    auto *secondList = control<QListWidget>(second, "vmdMusicCharacters");
    require(secondList->count() == 2, "second manager did not share the character list");
    list->setCurrentRow(characterRow(window, directory + "/other.pmx"));
    require(vmd->text().isEmpty() && expression->text().isEmpty(),
            "selection kept the previous character's binding");
    vmd->setText(directory + "/other.vmd");
    frame->setValue(15);
    require(reload() && library.characters.size() == 2, "second binding did not save");
    auto *other = library.find(vmdMusicIdentity(directory + "/other.pmx"));
    require(other && other->vmdPath == directory + "/other.vmd" && other->expressionVmdPath.isEmpty(),
            "second character binding incorrect");
    require(secondList->item(characterRow(second, directory + "/other.pmx"))
                ->text().contains("other.vmd"),
            "other manager did not receive the character edit");

    music->setText(directory + "/song.wav");
    musicStart->setValue(12.5);
    offset->setValue(-1.25);
    volume->setValue(73);
    sync->setChecked(false);
    require(reload() && !library.syncToAudio && library.volume == 73,
            "shared music settings did not persist");
    require(library.musicPath == directory + "/song.wav", "music path did not persist");
    near(library.musicStartSeconds, 12.5, "music start did not persist");
    near(library.musicOffsetSeconds, -1.25, "music offset did not persist");
    require(control<QLineEdit>(second, "vmdMusicMusicPath")->text() == directory + "/song.wav" &&
                control<QSlider>(second, "vmdMusicVolume")->value() == 73 &&
                !control<QCheckBox>(second, "vmdMusicSync")->isChecked(),
            "shared music was not mirrored in the other manager");

    list->setCurrentRow(characterRow(window, directory + "/owner.pmx"));
    vmd->setCursorPosition(1);
    vmd->insert("x");
    require(vmd->cursorPosition() == 2, "saving an edit moved the typing cursor");
    vmd->setText(directory + "/motion.vmd");
    list->setCurrentRow(characterRow(window, directory + "/other.pmx"));
    window.close();
    window.show();
    require(list->currentRow() == characterRow(window, directory + "/other.pmx"),
            "reopen lost the selected character");
    list->setCurrentRow(characterRow(window, directory + "/owner.pmx"));

    // Validation happens before asynchronous loading, so broken bindings are deterministic.
    music->setText(directory + "/motion.vmd");
    vmd->setText(directory + "/missing.vmd");
    playSelected->click();
    require(list->currentRow() == characterRow(window, directory + "/owner.pmx") &&
                status->text().contains("VMD file is missing"),
            "missing character VMD did not block playback");
    vmd->setText(directory + "/motion.vmd");
    expression->setText(directory + "/missing-expression.vmd");
    playSelected->click();
    require(status->text().contains("expression VMD"), "missing expression VMD did not block playback");
    expression->setText(directory + "/expression.vmd");
    music->setText(directory + "/missing.wav");
    playSelected->click();
    require(status->text().contains("Music"), "missing shared music did not block playback");
    music->setText(directory + "/song.wav");
    expression->clear();

    // Clearing all bindings should disable group playback but keep the characters listed.
    list->setCurrentRow(characterRow(window, directory + "/other.pmx"));
    vmd->clear();
    list->setCurrentRow(characterRow(window, directory + "/owner.pmx"));
    vmd->clear();
    require(!playAll->isEnabled() && !playSelected->isEnabled(),
            "cleared bindings still enabled playback");
    list->setCurrentRow(characterRow(window, directory + "/other.pmx"));
    vmd->setText(directory + "/other.vmd");
    list->setCurrentRow(characterRow(window, directory + "/owner.pmx"));
    vmd->setText(directory + "/motion.vmd");

    if (!QMediaDevices::audioOutputs().isEmpty())
    {
        const auto silent = directory + "/silent.wav";
        QFile audio(silent);
        require(audio.open(QIODevice::WriteOnly), "cannot create placeholder audio");
        audio.write("invalid audio");
        audio.close();
        music->setText(silent);
        playSelected->click();
        stop->click();
        mmptest::wait(150);
        require(!motion.playingSynced(), "stopped loading restarted motion");
        playSelected->click();
        list->setCurrentRow(characterRow(window, directory + "/other.pmx"));
        mmptest::wait(150);
        require(!motion.playingSynced(), "character change restarted stale loading");
        list->setCurrentRow(characterRow(window, directory + "/owner.pmx"));
        playSelected->click();
        window.close();
        mmptest::wait(150);
        require(!motion.playingSynced(), "closed loading restarted motion");
        {
            auto closing = std::make_unique<VmdMusicWindow>(motion, [] {},
                                                           directory + "/owner.pmx", "Owner");
            closing->show();
            control<QPushButton>(*closing, "vmdMusicPlaySelected")->click();
        }
        mmptest::wait(150);
        require(!motion.playingSynced(), "destroyed manager restarted motion");
    }
    else
        window.close();

    VmdMusicTargets::instance().remove(&sharedMotion);
    require(list->count() == 1, "removed character remained in the list");
    require(reload() && library.find(vmdMusicIdentity(directory + "/other.pmx")),
            "removing a character discarded its saved binding");
}

void writeAudio(const QString &path)
{
    QFile file(path);
    require(file.open(QIODevice::WriteOnly), "cannot write silent WAV");
    QDataStream out(&file);
    out.setByteOrder(QDataStream::LittleEndian);
    const QByteArray samples(8 * 8000 * 2, 0);
    out.writeRawData("RIFF", 4);
    out << quint32(36 + samples.size());
    out.writeRawData("WAVEfmt ", 8);
    out << quint32(16) << quint16(1) << quint16(1) << quint32(8000) << quint32(16000)
        << quint16(2) << quint16(16);
    out.writeRawData("data", 4);
    out << quint32(samples.size());
    out.writeRawData(samples.constData(), samples.size());
}
void scenePlayerTests(const QString &directory, bool audio)
{
    const QString identity = directory + "/scene.pmx";
    const QString vmd = directory + "/scene.vmd", expression = directory + "/scene-face.vmd";
    writeMotion(vmd, 240);
    writeMorphMotion(expression);
    PetMotion desktop(directory);
    VmdMusicTargets::instance().add({identity, "Desktop", &desktop, [] {}});
    QWidget parent;
    auto scene = makeSceneMotion(&parent, identity, "Scene");
    scene->showPlayer();
    QPointer<QWidget> window = parent.findChild<QWidget *>("vmdMusicWindow");
    require(window && window->isWindow(), "scene player must be a separate window");
    auto *targets = control<QListWidget>(*window, "vmdMusicCharacters");
    require(targets->count() == 1 && targets->item(0)->text().contains("Scene"),
            "same-identity desktop avatar leaked into the scene player");
    control<QLineEdit>(*window, "vmdMusicVmdPath")->setText(vmd);
    control<QLineEdit>(*window, "vmdMusicExpressionVmdPath")->setText(expression);
    QString music;
    if (audio)
    {
        music = directory + "/scene.wav";
        writeAudio(music);
    }
    control<QLineEdit>(*window, "vmdMusicMusicPath")->setText(music);
    control<QDoubleSpinBox>(*window, "vmdMusicMusicStart")->setValue(0);
    control<QDoubleSpinBox>(*window, "vmdMusicOffset")->setValue(0);
    auto *player = control<QMediaPlayer>(*window, "vmdMusicPlayer");
    control<QPushButton>(*window, "vmdMusicPlaySelected")->click();
    mmptest::waitUntil([&] { return scene->playing() && (!audio || player->position() > 40); });
    require(!desktop.playing(), "scene motion started on the desktop");
    control<QPushButton>(*window, "vmdMusicHide")->click();
    require(!window->isVisible() && scene->playing(), "hiding stopped the scene");
    Scene model{skeleton()};
    RigBridge rig{model};
    const auto mouth = rig.Description().morphAliases.at(L"あ");
    auto sample = [&] {
        auto pose = rig.ReadPose();
        scene->apply(rig, pose, .05);
        return pose.morphKeys.at(size_t(mouth)).value;
    };
    mmptest::waitUntil([&] { return sample() > .025f; });
    scene->togglePause();
    require(scene->paused() && (!audio || player->playbackState() == QMediaPlayer::PausedState),
            "audio did not pause with VMD");
    const auto frozen = sample();
    mmptest::wait(110);
    near(sample(), frozen, "expression clock kept advancing while paused");
    scene->togglePause();
    mmptest::waitUntil([&] { return sample() > frozen + .02f; });
    scene->stop();
    for (int i = 0; i < 12; ++i) sample();
    require(!scene->playing() && player->playbackState() == QMediaPlayer::StoppedState,
            "stopping left scene playback active");
    scene->showPlayer();
    control<QPushButton>(*window, "vmdMusicPlaySelected")->click();
    scene.reset();
    require(!window, "player outlived the scene during async load");
    VmdMusicTargets::instance().remove(&desktop);
}
bool audioTests(const QString &directory)
{
    if (QMediaDevices::audioOutputs().isEmpty())
    {
        std::puts("Audio integration skipped: no audio output device");
        return false;
    }
    const auto wav = directory + "/audio.wav";
    scenePlayerTests(directory, true);
    const auto vmd = directory + "/audio.vmd";
    writeAudio(wav);
    writeMotion(vmd);
    QSettings settings(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) +
                           "/desktop.ini", QSettings::IniFormat);
    VmdMusicLibrary library;
    library.characters.push_back(
        {vmdMusicIdentity(directory + "/owner.pmx"), vmd, {}, 0});
    library.musicPath = wav;
    library.save(settings);
    Scene scene{skeleton()};
    RigBridge rig{scene};
    const auto rest = rig.ReadPose();
    PetMotion motion(directory);
    motion.setAutomatic(false);
    VmdMusicWindow window(motion, [] {}, directory + "/owner.pmx", "Owner");
    window.show();
    auto *list = control<QListWidget>(window, "vmdMusicCharacters");
    auto *player = control<QMediaPlayer>(window, "vmdMusicPlayer");
    auto *play = control<QPushButton>(window, "vmdMusicPlaySelected");
    auto *playAll = control<QPushButton>(window, "vmdMusicPlayAll");
    auto *stop = control<QPushButton>(window, "vmdMusicStop");
    auto *status = control<QLabel>(window, "vmdMusicStatus");
    auto apply = [&](double dt) {
        auto pose = rest;
        motion.apply(rig, pose, dt);
        rig.ApplyPose(pose);
    };
    QTimer render;
    render.setTimerType(Qt::PreciseTimer);
    QObject::connect(&render, &QTimer::timeout, &window, [&] { apply(render.interval() / 1000.); });
    auto start = [&](double frame, double musicStart, double offset) {
        control<QDoubleSpinBox>(window, "vmdMusicStartFrame")->setValue(frame);
        control<QDoubleSpinBox>(window, "vmdMusicMusicStart")->setValue(musicStart);
        control<QDoubleSpinBox>(window, "vmdMusicOffset")->setValue(offset);
        play->click();
        mmptest::waitUntil([&] { return motion.playingSynced() || status->text().startsWith(QStringLiteral("Error")); });
        if (!motion.playingSynced())
            throw std::runtime_error(status->text().toStdString());
    };
    auto stopped = [&] {
        return !stop->isEnabled() && player->playbackState() == QMediaPlayer::StoppedState;
    };
    for (int fps : {5, 30, 60})
    {
        render.start(1000 / fps);
        start(15, .3, 0);
        // Some audio backends need well over a second after a seek before the
        // reported position moves. Compare against the audio clock only once
        // it is actually running, not while it still sits on the seek point.
        mmptest::waitUntil([&] { return player->position() > 600; });
        mmptest::wait(800);
        const double expected = 15 + (player->position() / 1000. - .3) * 30;
        require(motion.currentFrame() > 30, "low render FPS slowed music motion");
        const auto drift = std::string("motion drifted away from real audio position (fps ") +
                           std::to_string(fps) + ", frame " +
                           std::to_string(motion.currentFrame()) + ", expected " +
                           std::to_string(expected) + ", audio " +
                           std::to_string(player->position()) + " ms)";
        require(std::abs(motion.currentFrame() - expected) < 30 * (1. / fps + .12),
                drift.c_str());
        const auto before = motion.currentFrame();
        QThread::msleep(200);
        apply(.2);
        require(motion.currentFrame() > before + 4, "stall did not skip to current wall/audio time");
        stop->click();
        require(stopped() && !motion.playingSynced(), "stop did not stop real audio and motion");
    }
    render.start(16);
    start(0, 0, .5);
    stop->click();
    mmptest::wait(600);
    require(stopped() && !motion.playingSynced(), "stop left delayed audio start armed");
    start(0, 0, .5);
    mmptest::wait(200);
    require(player->playbackState() == QMediaPlayer::StoppedState && motion.currentFrame() > 3,
            "positive offset did not delay audio while motion advanced");
    mmptest::waitUntil([&] { return player->position() > 100; });
    stop->click();
    start(15, 0, -.3);
    mmptest::wait(100);
    near(motion.currentFrame(), 15, "negative offset did not hold initial pose");
    mmptest::wait(450);
    require(motion.currentFrame() > 18, "negative offset did not resume motion");
    window.close();
    require(stopped() && !motion.playingSynced(), "close retained real audio or clock");
    window.show();
    start(87, 0, 0);
    mmptest::waitUntil(stopped);
    require(status->text().contains(QStringLiteral("Motion playback finished")), "motion endpoint did not stop audio");
    start(0, 7.8, 0);
    mmptest::waitUntil(stopped);
    require(!motion.playingSynced(), "audio endpoint retained motion clock");
    start(0, 0, 0);
    QString error;
    require(motion.playVmd(vmd, error), "replacement motion failed");
    mmptest::waitUntil(stopped);
    require(motion.playing() && !motion.playingSynced(), "manager stopped replacement motion");
    // The 50ms management timer can see an endpoint before the first render.
    render.stop();
    start(90, 0, 0);
    mmptest::waitUntil(stopped);
    require(!motion.playingSynced(), "endpoint before first render retained manager clock");
    control<QDoubleSpinBox>(window, "vmdMusicMusicStart")->setValue(9);
    play->click();
    mmptest::waitUntil([&] { return status->text().startsWith(QStringLiteral("Error")); });
    require(!motion.playingSynced(), "out of range music start began motion");
    control<QDoubleSpinBox>(window, "vmdMusicMusicStart")->setValue(0);
    control<QLineEdit>(window, "vmdMusicMusicPath")->setText(directory + "/silent.wav");
    play->click();
    mmptest::waitUntil([&] { return status->text().startsWith(QStringLiteral("Error")); });
    require(!motion.playingSynced(), "damaged audio file began motion");

    PetMotion second(directory);
    second.setAutomatic(false);
    VmdMusicTargets::instance().add({directory + "/second.pmx", "Second", &second, [] {}});
    auto secondRow = characterRow(window, directory + "/second.pmx");
    require(secondRow >= 0, "audio manager did not list the second character");
    list->setCurrentRow(secondRow);
    control<QLineEdit>(window, "vmdMusicVmdPath")->setText(vmd);
    control<QDoubleSpinBox>(window, "vmdMusicStartFrame")->setValue(0);
    control<QLineEdit>(window, "vmdMusicMusicPath")->setText(wav);
    list->setCurrentRow(characterRow(window, directory + "/owner.pmx"));
    control<QDoubleSpinBox>(window, "vmdMusicStartFrame")->setValue(0);
    render.start(16);
    playAll->click();
    mmptest::waitUntil([&] {
        return (motion.playingSynced() && second.playingSynced()) ||
               status->text().startsWith(QStringLiteral("Error"));
    });
    require(motion.playingSynced() && second.playingSynced(),
            "all bound characters did not start together");
    second.setActivity(PetActivity::Walk);
    mmptest::wait(150);
    require(motion.playingSynced() && !second.playingSynced(),
            "interrupting one character stopped the whole group");
    stop->click();
    require(!motion.playingSynced() && !second.playingSynced(),
            "stop did not stop the group");
    second.setActivity(PetActivity::Idle);
    VmdMusicTargets::instance().remove(&second);
    std::puts("Real silent audio: FPS 5/30/60, stall, offsets, endpoints, stop/close/group passed");
    return true;
}

bool audioRegressionTests(const QString &directory, const QString &mode)
{
    if (QMediaDevices::audioOutputs().isEmpty()) return false;
    const auto wav = directory + "/regression.wav", vmd = directory + "/regression.vmd";
    writeAudio(wav);
    writeMotion(vmd);
    QSettings settings(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) +
                           "/desktop.ini", QSettings::IniFormat);
    VmdMusicLibrary library;
    library.characters.push_back(
        {vmdMusicIdentity(directory + "/owner.pmx"), vmd, {}, 0});
    library.musicPath = wav;
    library.musicStartSeconds = .3;
    library.save(settings);
    PetMotion motion(directory);
    motion.setAutomatic(false);
    VmdMusicWindow window(motion, [] {}, directory + "/owner.pmx", "Owner");
    window.show();
    auto *player = control<QMediaPlayer>(window, "vmdMusicPlayer");
    auto *play = control<QPushButton>(window, "vmdMusicPlaySelected");
    auto *stop = control<QPushButton>(window, "vmdMusicStop");
    auto *status = control<QLabel>(window, "vmdMusicStatus");
    if (mode == "audio_loaded")
    {
        bool beganInsideLoadSignal = false;
        QObject::connect(player, &QMediaPlayer::mediaStatusChanged, &window,
            [&](QMediaPlayer::MediaStatus media) {
                if (media == QMediaPlayer::LoadedMedia) beganInsideLoadSignal |= motion.playingSynced();
            });
        play->click();
        mmptest::waitUntil([&] { return motion.playingSynced() || !stop->isEnabled(); });
        require(motion.playingSynced() && !beganInsideLoadSignal,
                "motion started before loaded-signal metadata/seekability settled");
    }
    else if (mode == "audio_cancel")
    {
        play->click();
        QString error;
        require(motion.playVmd(vmd, error), "replacement during VMD loading failed");
        mmptest::wait(350);
        const bool first = !motion.playingSynced() && motion.playing() && !stop->isEnabled();
        stop->click();
        motion.reset();
        bool resetDuringAudioLoad = false;
        QObject::connect(player, &QMediaPlayer::sourceChanged, &window, [&](const QUrl &source) {
            if (!source.isEmpty() && !resetDuringAudioLoad)
            {
                resetDuringAudioLoad = true;
                motion.setCharacterPath({});
                motion.reset();
            }
        });
        play->click();
        mmptest::wait(350);
        const bool second = resetDuringAudioLoad && !motion.playingSynced() && !stop->isEnabled();
        std::printf("Cancel loading: VMD=%d audio=%d\n", first, second);
        require(first && second, "pending manager load overwrote a newer motion/reset/model command");
        play->click();
        mmptest::waitUntil([&] { return motion.playingSynced() || !stop->isEnabled(); });
        require(motion.playingSynced(), "replacement clock fixture did not start");
        require(motion.playVmdFrom(vmd, 0, [] { return 0.; }, error), "replacement external clock failed");
        window.close();
        require(motion.playingSynced(), "closing old manager stopped a newer synchronized motion");
        motion.reset();
    }
    else
    {
        play->click();
        mmptest::waitUntil([&] { return motion.playingSynced() || !stop->isEnabled(); });
        require(motion.playingSynced(), "buffer-stall fixture did not start");
        // Inject only the backend notification; the real player, motion and manager remain active.
        require(QMetaObject::invokeMethod(player, "mediaStatusChanged", Qt::DirectConnection,
                    Q_ARG(QMediaPlayer::MediaStatus, QMediaPlayer::StalledMedia)),
                "could not deliver backend stall notification");
        require(!motion.playingSynced() && !stop->isEnabled() && player->source().isEmpty() &&
                    status->text().startsWith(QStringLiteral("Error")),
                "audio buffering stall let motion continue silently");
    }
    return true;
}

void menuTests(const std::filesystem::path &model, const std::filesystem::path &shaders)
{
    const auto managers = [] {
        QList<QWidget *> result;
        for (auto *widget : QApplication::topLevelWidgets())
            if (widget->objectName() == "vmdMusicWindow") result.push_back(widget);
        return result;
    };
    QPointer<QWidget> manager;
    {
        auto actor = std::shared_ptr<mmp::Character>(openOriginalModel(model));
        DesktopPet pet(actor, shaders, [] {}, std::make_unique<mmptest::Surfaces>());
        auto *action = pet.actionsMenu()->findChild<QAction *>("petVmdMusicManager");
        require(action, "desktop menu has no VMD music manager");
        require(pet.actionsMenu()->findChild<QAction *>("petPlayVmd"), "local VMD menu was removed");
        action->trigger();
        require(managers().size() == 1, "menu did not open independent manager");
        manager = managers().front();
        require(manager->isVisible() && !manager->parentWidget(), "manager is not a top level window");
        const auto screenshot = qEnvironmentVariable("MMP_TEST_SCREENSHOT");
        if (!screenshot.isEmpty()) manager->grab().save(screenshot);
        manager->close();
        action->trigger();
        require(managers().size() == 1 && manager->isVisible(), "reopen replaced manager");
        auto secondActor = std::shared_ptr<mmp::Character>(openOriginalModel(model));
        DesktopPet second(secondActor, shaders, [] {}, std::make_unique<mmptest::Surfaces>());
        second.actionsMenu()->findChild<QAction *>("petVmdMusicManager")->trigger();
        require(managers().size() == 2, "each character should own its own manager");
        auto *listed = manager->findChild<QListWidget *>("vmdMusicCharacters");
        require(listed && listed->count() == 2, "manager did not list every desktop character");
    }
    require(manager.isNull() && managers().isEmpty(), "pet destruction did not destroy managers");
}

void clockTests()
{
    VmdMusicClock clock;
    clock.reset(10, 2, true);
    near(clock.motionSeconds(1), 1, "positive offset should start motion before music");
    clock.observe(2, 10);
    near(clock.motionSeconds(2), 2, "positive offset lost alignment");
    clock.observe(3.2, 11);
    near(clock.motionSeconds(3.2), 3, "200ms lag not corrected to audio");
    near(clock.motionSeconds(3.25), 3.05, "sparse positions should interpolate smoothly");
    clock.observe(8.7, 16.7);
    near(clock.motionSeconds(8.7), 8.7, "long frame stall should jump to audio time");
    clock.reset(10, -2, true);
    near(clock.motionSeconds(1), 0, "negative offset did not hold starting frame");
    clock.observe(1, 11);
    near(clock.motionSeconds(2.5), .5, "negative offset did not resume at aligned time");
    clock.observe(3.3, 13);
    near(clock.motionSeconds(3.3), 1, "negative offset audio correction incorrect");
    clock.reset(10, 0, false);
    clock.observe(2, 11);
    near(clock.motionSeconds(2), 2, "disabled sync should use wall clock");
    clock.reset(10, 0, true);
    clock.observe(1.04, 11);
    near(clock.motionSeconds(1.04), 1.04, "small jitter should not jump the frame");
}
}
int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    mmptest::ApplicationPaths paths(app, "VmdMusicTest");
    QTemporaryDir directory;
    try
    {
        require(directory.isValid(), "cannot create test directory");
        if (argc == 2 && QString::fromLocal8Bit(argv[1]).startsWith("audio_"))
        {
            return audioRegressionTests(directory.path(), QString::fromLocal8Bit(argv[1])) ? 0 : 77;
        }
        if (argc == 4 && QString::fromLocal8Bit(argv[1]) == "menu")
        {
            menuTests(std::filesystem::path(argv[2]), std::filesystem::path(argv[3]));
            std::puts("VMD music menu/lifetime tests passed");
            return 0;
        }
        libraryTests(directory.path());
        clockTests();
        motionTests(directory.path());
        expressionTests(directory.path());
        windowTests(directory.path());
        scenePlayerTests(directory.path(), false);
        if (argc > 1 && QString::fromLocal8Bit(argv[1]) == "audio" && !audioTests(directory.path()))
            return 77;
        std::puts("VMD music tests passed");
        return 0;
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "VMD music test: %s\n", e.what());
        return 1;
    }
}
