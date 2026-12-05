// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QWidget>
#include <QPointer>
class QTableWidget;
namespace mmp::plugins {
class PluginManager;
class PluginSettingsWindow final : public QWidget {
 Q_OBJECT
 public:
 explicit PluginSettingsWindow(PluginManager&,QWidget*parent=nullptr);
 private:
 void refresh();
 QPointer<PluginManager>manager_;
 QTableWidget*table_=nullptr;
};
}
