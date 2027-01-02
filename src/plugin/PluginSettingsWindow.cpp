// SPDX-License-Identifier: GPL-3.0-only
#include "PluginSettingsWindow.hpp"
#include "PluginArchive.hpp"
#include "PluginManager.hpp"
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QMimeData>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>
namespace mmp::plugins {
namespace {
QString pluginIdAt(QTableWidget*table,int row){
 auto*item=table->item(row,0);return item?item->data(Qt::UserRole).toString():QString{};
}
QString pluginArchiveFromMimeData(const QMimeData*mimeData){
 if(!mimeData||!mimeData->hasUrls()||mimeData->urls().size()!=1)return{};
 const auto url=mimeData->urls().constFirst();
 if(!url.isLocalFile())return{};
 const auto path=url.toLocalFile();
 return isPluginArchivePath(path)?path:QString{};
}
}
PluginSettingsWindow::PluginSettingsWindow(PluginManager&manager,QWidget*parent):QWidget(parent),manager_(&manager){
 setWindowTitle(tr("Plugins"));resize(780,420);setAcceptDrops(true);
 auto*layout=new QVBoxLayout(this);
 auto*notice=new QLabel(tr("Enable or disable plugins for the next application startup. Right-click an entry to remove the plugin."),this);notice->setWordWrap(true);layout->addWidget(notice);
 dropHint_=new QLabel(tr("Drop a plugin package anywhere in this window to import it."),this);dropHint_->setWordWrap(true);layout->addWidget(dropHint_);
 table_=new QTableWidget(this);table_->setColumnCount(6);
 table_->setHorizontalHeaderLabels({tr("Enabled"),tr("Name"),tr("Version"),tr("Path"),tr("Status"),tr("Error")});
 table_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);table_->horizontalHeader()->setStretchLastSection(true);
 table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
 table_->setContextMenuPolicy(Qt::CustomContextMenu);layout->addWidget(table_,1);
 auto*buttons=new QHBoxLayout;buttons->addStretch();
 auto*import=new QPushButton(tr("Import plugin…"),this);buttons->addWidget(import);
 layout->addLayout(buttons);
 refresh();
 connect(&manager,&PluginManager::recordsChanged,this,&PluginSettingsWindow::refresh);
 connect(table_,&QTableWidget::itemChanged,this,[this](QTableWidgetItem*item){
  if(item->column()==0&&manager_)manager_->setEnabled(item->data(Qt::UserRole).toString(),item->checkState()==Qt::Checked);
 });
 connect(import,&QPushButton::clicked,this,[this]{
  const auto archive=QFileDialog::getOpenFileName(this,tr("Import plugin"),{},
   tr("Plugin package(*.zip *.tar *.tar.gz *.tgz)"));
  if(!archive.isEmpty())importPluginArchive(archive);
 });
 connect(table_,&QTableWidget::customContextMenuRequested,this,[this](const QPoint&position){
  const auto index=table_->indexAt(position);if(!index.isValid())return;
  const auto id=pluginIdAt(table_,index.row());if(id.isEmpty())return;
  QString name=id;for(const auto&record:manager_->records())if(record.id==id){name=record.name;break;}
  QMenu menu(this);
  auto*remove=menu.addAction(tr("Remove plugin"));
  if(menu.exec(table_->viewport()->mapToGlobal(position))!=remove)return;
  const auto answer=QMessageBox::question(this,tr("Remove plugin"),
   tr("Remove plugin \"%1\"? Its files and data will be deleted.").arg(name),
   QMessageBox::Yes|QMessageBox::No,QMessageBox::No);
  if(answer!=QMessageBox::Yes)return;
  QString error;
  if(!manager_->removePlugin(id,&error))
   QMessageBox::warning(this,tr("Plugins"),tr("Cannot remove plugin: %1").arg(error));
 });
}
void PluginSettingsWindow::dragEnterEvent(QDragEnterEvent*event){
 if(pluginArchiveFromMimeData(event->mimeData()).isEmpty()){event->ignore();return;}
 dropHint_->setText(tr("Release to import the plugin package."));
 event->acceptProposedAction();
}
void PluginSettingsWindow::dragLeaveEvent(QDragLeaveEvent*event){
 resetDropHint();
 event->accept();
}
void PluginSettingsWindow::dragMoveEvent(QDragMoveEvent*event){
 if(pluginArchiveFromMimeData(event->mimeData()).isEmpty()){event->ignore();return;}
 event->acceptProposedAction();
}
void PluginSettingsWindow::dropEvent(QDropEvent*event){
 const auto archive=pluginArchiveFromMimeData(event->mimeData());
 resetDropHint();
 if(archive.isEmpty()){event->ignore();return;}
 importPluginArchive(archive);
 event->acceptProposedAction();
}
void PluginSettingsWindow::importPluginArchive(const QString&archive){
 if(!manager_)return;
 QString error;bool restartRequired=false;
 if(!manager_->installPlugin(archive,&error,&restartRequired))
  QMessageBox::warning(this,tr("Plugins"),tr("Cannot import plugin: %1").arg(error));
 else if(restartRequired)
  QMessageBox::information(this,tr("Plugins"),tr("Plugin replaced. Restart MikuMikuPerch for the new version to take effect."));
}
void PluginSettingsWindow::resetDropHint(){
 dropHint_->setText(tr("Drop a plugin package anywhere in this window to import it."));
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
