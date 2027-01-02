// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QWidget>
#include <QPointer>
class QTableWidget;
class QDragEnterEvent;
class QDragLeaveEvent;
class QDragMoveEvent;
class QDropEvent;
class QLabel;
namespace mmp::plugins {
class PluginManager;
class PluginSettingsWindow final : public QWidget {
 Q_OBJECT
 public:
 explicit PluginSettingsWindow(PluginManager&,QWidget*parent=nullptr);
 protected:
 void dragEnterEvent(QDragEnterEvent*) override;
 void dragLeaveEvent(QDragLeaveEvent*) override;
 void dragMoveEvent(QDragMoveEvent*) override;
 void dropEvent(QDropEvent*) override;
 private:
 void importPluginArchive(const QString&);
 void resetDropHint();
 void refresh();
 QPointer<PluginManager>manager_;
 QLabel*dropHint_=nullptr;
 QTableWidget*table_=nullptr;
};
}
