// SPDX-License-Identifier: GPL-3.0-only
#include "PluginSettingsWindow.hpp"
#include "PluginManager.hpp"
#include <QHeaderView>
#include <QLabel>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QTabWidget>
#include <QVBoxLayout>
namespace mmp::plugins {
PluginSettingsWindow::PluginSettingsWindow(PluginManager&manager,QWidget*parent):QWidget(parent),manager_(&manager){
 setWindowTitle(tr("Plugins"));resize(780,420);
 auto*layout=new QVBoxLayout(this);
 auto*notice=new QLabel(tr("Enable or disable plugins for the next application startup."),this);notice->setWordWrap(true);layout->addWidget(notice);
 table_=new QTableWidget(this);table_->setColumnCount(6);
 table_->setHorizontalHeaderLabels({tr("Enabled"),tr("Name"),tr("Version"),tr("Path"),tr("Status"),tr("Error")});
 table_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);table_->horizontalHeader()->setStretchLastSection(true);
 table_->setEditTriggers(QAbstractItemView::NoEditTriggers);layout->addWidget(table_);
 refresh();
 connect(&manager,&PluginManager::recordsChanged,this,&PluginSettingsWindow::refresh);
 connect(table_,&QTableWidget::itemChanged,this,[this](QTableWidgetItem*item){
  if(item->column()==0&&manager_)manager_->setEnabled(item->data(Qt::UserRole).toString(),item->checkState()==Qt::Checked);
 });
 auto*tabs=new QTabWidget(this);const auto widgets=manager.settingsWidgets(tabs);
 for(auto*widget:widgets)tabs->addTab(widget,widget->windowTitle().isEmpty()?tr("Plugin settings"):widget->windowTitle());
 if(!widgets.isEmpty())layout->addWidget(tabs);else delete tabs;
}
void PluginSettingsWindow::refresh(){
 if(!manager_)return;
 QSignalBlocker blocker(table_);const auto records=manager_->records();table_->setRowCount(records.size());
 for(qsizetype row=0;row<records.size();++row){
  const auto&record=records[row];auto*enabled=new QTableWidgetItem;
  enabled->setFlags(Qt::ItemIsEnabled|Qt::ItemIsUserCheckable);enabled->setCheckState(record.enabled?Qt::Checked:Qt::Unchecked);enabled->setData(Qt::UserRole,record.id);table_->setItem(row,0,enabled);
  const QString status=record.loaded?tr("Loaded"):!record.error.isEmpty()?tr("Unavailable"):record.enabled?tr("Not loaded"):tr("Disabled");
  const QStringList values{record.name,record.version,record.path,status,record.error};
  for(qsizetype column=0;column<values.size();++column){auto*item=new QTableWidgetItem(values[column]);item->setToolTip(values[column]);table_->setItem(row,column+1,item);}
 }
}
}
