// SPDX-License-Identifier: MIT
#include "VmdMusicTargets.hpp"
#include <QCoreApplication>
#include <QFileInfo>
#include <QPointer>
#include <algorithm>
#include <utility>

namespace mmp::qtapp
{
QString vmdMusicIdentity(const QString &path)
{
    if (path.isEmpty())
        return {};
    const QFileInfo file(path);
    auto identity = file.canonicalFilePath();
    if (identity.isEmpty())
        identity = file.absoluteFilePath();
#ifdef Q_OS_WIN
    identity = identity.toCaseFolded();
#endif
    return identity;
}

VmdMusicTargets &VmdMusicTargets::instance()
{
    static QPointer<VmdMusicTargets> shared;
    if (!shared)
        shared = new VmdMusicTargets(QCoreApplication::instance());
    return *shared;
}

VmdMusicTargets::VmdMusicTargets(QObject *parent) : QObject(parent) {}

void VmdMusicTargets::add(VmdMusicTarget target)
{
    target.identity = vmdMusicIdentity(target.identity);
    const auto existing = std::find_if(targets.begin(), targets.end(),
        [&](const auto &item) { return item.motion == target.motion; });
    if (existing == targets.end())
        targets.push_back(std::move(target));
    else
        *existing = std::move(target);
    Q_EMIT changed();
}

void VmdMusicTargets::remove(mmp::sdk::MotionPlayback *motion)
{
    const auto count = std::erase_if(targets,
        [&](const auto &item) { return item.motion == motion; });
    if (count)
        Q_EMIT changed();
}

std::vector<VmdMusicTarget> VmdMusicTargets::all() const
{
    return targets;
}
} // namespace mmp::qtapp
