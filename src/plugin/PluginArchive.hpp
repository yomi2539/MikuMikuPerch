// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QString>
namespace mmp::plugins {
// Recognized plugin package archive extensions.
bool isPluginArchivePath(const QString &path);
// Extracts a .zip, .tar, .tar.gz or .tgz archive into destination. Entries that
// would escape destination or use unsupported compression are rejected.
bool extractPluginArchive(const QString &archivePath, const QString &destination, QString *error);
}
