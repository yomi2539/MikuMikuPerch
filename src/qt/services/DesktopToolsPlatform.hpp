// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QString>
namespace mmp::qtapp
{
void initializeDesktopLanguage();
void setDesktopLanguage(const QString &language);
bool registeredAtLogin();
QString registerAtLogin(bool enabled);
} // namespace mmp::qtapp
