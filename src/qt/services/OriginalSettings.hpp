// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QDir>
#include <QSettings>
#include <filesystem>

namespace mmp::qtapp
{
QString loadOriginalSettings(QSettings &settings, const QDir &applicationDirectory);
QString modelMotionGroup(const std::filesystem::path &model);
QString modelVoiceSpeakerKey(const std::filesystem::path &model);
}
