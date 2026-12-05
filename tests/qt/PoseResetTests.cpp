// SPDX-License-Identifier: GPL-3.0-only
#include "DesktopPet.hpp"
#include "pmx/OriginalModel.hpp"
#include <QAction>
#include <QApplication>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>

using namespace mmp;
using namespace mmp::qtapp;
namespace
{
void require(bool value, const char *reason)
{
    if (!value) throw std::runtime_error(reason);
}
}
int main(int argc, char **argv)
{
    QTemporaryDir temporary;
    qputenv("XDG_CONFIG_HOME", temporary.path().toUtf8());
    qputenv("XDG_DATA_HOME", temporary.path().toUtf8());
    QApplication app(argc, argv);
    app.setApplicationName("PerchPoseReset-" + QFileInfo(temporary.path()).fileName());
    QStandardPaths::setTestModeEnabled(true);
    try
    {
        const auto args = app.arguments();
        require(args.size() == 3, "MODEL SHADERS required");
        auto model = std::shared_ptr<Character>(openOriginalModel(args[1].toStdU16String()));
        DesktopPet pet(model, args[2].toStdU16String(), [] {});
        pet.findChild<QAction *>("petAutoWalk")->setChecked(false);
        pet.findChild<QAction *>("petAutoPerch")->setChecked(false);
        pet.motionController().setAutomatic(false);
        auto *reset = pet.findChild<QAction *>("resetPetPose");
        require(reset, "a real PMX pet offers pose/physics recovery");
        const auto clip = std::filesystem::path(args[2].toStdU16String())
                              .parent_path().parent_path() / "res/idle/kneebend.vmd";
        QString error;
        require(pet.motionController().playVmd(QString::fromStdU16String(clip.u16string()), error),
                "recovery fixture starts an original VMD");
        for (int i = 0; i < 20; ++i)
            model->Update(1. / 60, [&](RigBridge &rig, RigPose &pose, double dt) {
                pet.motionController().apply(rig, pose, dt);
            });
        require(pet.motionController().playing(), "VMD is active before recovery");
        reset->trigger();
        require(!pet.motionController().playing(), "recovery clears the stuck/opened VMD");
        const auto matrices = model->CurrentState()->scene.WorldMatrices();
        require(std::all_of(matrices.begin(), matrices.end(), [](const auto &matrix) {
            return std::all_of(matrix.v.begin(), matrix.v.end(), [](float x) { return std::isfinite(x); });
        }), "recovered PMX bones remain finite");
        require(!pet.motionController().automatic(), "recovery preserves idle action settings");
        std::puts("Pose reset passed: opened VMD cleared, finite bones and idle settings preserved");
    }
    catch (const std::exception &error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
