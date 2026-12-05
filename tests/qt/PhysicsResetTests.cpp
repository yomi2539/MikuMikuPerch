// SPDX-License-Identifier: GPL-3.0-only
#include "pmx/OriginalModel.hpp"
#include <QApplication>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTemporaryDir>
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
    app.setApplicationName("PerchPhysicsReset-" + QFileInfo(temporary.path()).fileName());
    QStandardPaths::setTestModeEnabled(true);
    try
    {
        const auto args = app.arguments();
        require(args.size() == 2, "PHYSICS MODEL required");
        auto actor = std::shared_ptr<Character>(openOriginalModel(args[1].toStdU16String()));
        actor->SetProcedural(false, false, false);
        const auto state = actor->CurrentState();
        int skirt = -1;
        for (size_t i = 0; i < state->scene.nodes.size(); ++i)
            if (QString::fromStdString(state->scene.nodes[i].name) == QStringLiteral("スカート"))
                skirt = int(i);
        require(skirt >= 0, "fixture has no simulated skirt bone");
        const auto height = [&] {
            return TransformPoint(state->scene.WorldMatrices().at(size_t(skirt)), {}).y;
        };
        actor->Update(0);
        const float rest = height();
        // Let gravity carry the skirt away from its animated rest pose.
        for (int i = 0; i < 45; ++i)
            actor->Update(1. / 60);
        const float settled = height();
        require(std::abs(settled - rest) > .2f, "fixture skirt did not simulate");
        actor->ResetPhysics();
        actor->Update(1. / 60);
        const float recovered = height();
        require(std::abs(recovered - rest) < .1f,
                "physics reset resumed the previous simulation pose instead of the animation pose");
        std::puts("Physics reset passed: simulated bones return to the animation pose");
    }
    catch (const std::exception &error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    return 0;
}
