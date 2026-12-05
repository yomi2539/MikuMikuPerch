// SPDX-License-Identifier: GPL-3.0-only
#include "DesktopToolsPlatform.hpp"
#include "../../Text.hpp"
#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QGroupBox>
#include <QLabel>
#include <QLibraryInfo>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QPointer>
#include <QSaveFile>
#include <QScopedValueRollback>
#include <QSettings>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTranslator>

namespace mmp::qtapp
{
namespace
{
const char *const translations[] = {
#include "DesktopTranslations.inc"
};
class DesktopTranslator final : public QTranslator
{
    QHash<QString, QStringList> table;
    QTranslator stock;
    int language = -1;
    bool updating = false;
    QString text(const QString &s) const
    {
        const auto it = table.constFind(s);
        return it == table.cend() || language < 0 ? s : (*it)[language];
    }
    void updateWidget(QWidget *w)
    {
        if (!w || updating || language < 0)
            return;
        QScopedValueRollback guard(updating, true);
        auto change = [this](const QString &before, auto setter) {
            const auto label = text(before);
            if (label != before)
                setter(label);
        };
        if (w->isWindow())
            change(w->windowTitle(), [w](const QString &s) { w->setWindowTitle(s); });
        if (auto *b = qobject_cast<QAbstractButton *>(w))
            change(b->text(), [b](const QString &s) { b->setText(s); });
        if (auto *l = qobject_cast<QLabel *>(w);
            l && l->textFormat() != Qt::RichText && l->objectName() != "petSpeechBubble")
            change(l->text(), [l](const QString &s) { l->setText(s); });
        if (auto *g = qobject_cast<QGroupBox *>(w))
            change(g->title(), [g](const QString &s) { g->setTitle(s); });
        if (auto *line = qobject_cast<QLineEdit *>(w))
            change(line->placeholderText(),
                   [line](const QString &s) { line->setPlaceholderText(s); });
        if (auto *tabs = qobject_cast<QTabWidget *>(w))
            for (int i = 0; i < tabs->count(); ++i)
                change(tabs->tabText(i), [tabs, i](const QString &s) { tabs->setTabText(i, s); });
        if (auto *box = qobject_cast<QComboBox *>(w); box && !box->isEditable())
            for (int i = 0; i < box->count(); ++i)
                change(box->itemText(i), [box, i](const QString &s) { box->setItemText(i, s); });
        for (auto *a : w->actions())
            change(a->text(), [a](const QString &s) { a->setText(s); });
        change(w->toolTip(), [w](const QString &s) { w->setToolTip(s); });
    }
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (event->type() == QEvent::Show || event->type() == QEvent::WindowTitleChange)
            updateWidget(qobject_cast<QWidget *>(object));
        return false;
    }

  public:
    DesktopTranslator() : QTranslator(qApp)
    {
        for (const char *block : translations)
            for (const auto &row : QString::fromUtf8(block).split('\n', Qt::SkipEmptyParts))
            {
                auto fields = row.split('\t');
                for (auto &entry : fields)
                    entry.replace("\\n", "\n");
                if (fields.size() != 3)
                    continue;
                for (const auto &s : fields)
                    table.insert(s, fields);
            }
        qApp->installEventFilter(this);
    }
    bool isEmpty() const override
    {
        return false;
    }
    QString translate(const char *, const char *source, const char *, int) const override
    {
        if (language < 0 || !source)
            return {};
        const auto it = table.constFind(QString::fromUtf8(source));
        return it == table.cend() ? QString{} : (*it)[language];
    }
    void select(const QString &preference)
    {
        const QLocale locale =
            preference.isEmpty() || preference == "auto" ? QLocale::system() : QLocale(preference);
        const int next = locale.language() == QLocale::Chinese    ? 0
                         : locale.language() == QLocale::Japanese ? 2
                                                                  : 1;
        if (language == next)
            return;
        language = next;
        const QLocale selected(next == 0 ? "zh_CN" : next == 2 ? "ja_JP" : "en_US");
        QLocale::setDefault(selected);
        MikuMikuPerch::SetLanguage(next == 2 ? L"ja" : L"en");
        qApp->removeTranslator(this);
        qApp->removeTranslator(&stock);
        if (stock.load(selected, "qtbase", "_", QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
            qApp->installTranslator(&stock);
        qApp->installTranslator(this);
        for (QWidget *w : QApplication::allWidgets())
            updateWidget(w);
    }
};
QSettings preferences()
{
    QDir d(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation));
    return QSettings(d.filePath("desktop.ini"), QSettings::IniFormat);
}
#ifdef Q_OS_WIN
const QString runKey =
    QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run");
QString loginCommand()
{
    return '"' + QDir::toNativeSeparators(QCoreApplication::applicationFilePath()) + '"';
}
#else
QString entryPath()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation))
        .filePath("autostart/MikuMikuPerch.desktop");
}
QByteArray execLine()
{
    auto file = QCoreApplication::applicationFilePath();
    file.replace("%", "%%");
    // First quote an Exec argument, then escape backslashes for the Desktop Entry string.
    QString arg;
    for (const auto c : file)
    {
        if (QStringLiteral("\\\"`$").contains(c))
            arg += '\\';
        arg += c;
    }
    arg.replace("\\", "\\\\");
    arg.replace("\n", "\\n");
    arg.replace("\r", "\\r");
    arg.replace("\t", "\\t");
    return "Exec=\"" + arg.toUtf8() + "\"";
}
#endif
} // namespace
void setDesktopLanguage(const QString &value)
{
    static QPointer<DesktopTranslator> translator;
    if (!translator)
        translator = new DesktopTranslator;
    translator->select(value);
}
void initializeDesktopLanguage()
{
    setDesktopLanguage(preferences().value("Mascot/Language").toString());
}
bool registeredAtLogin()
{
#ifdef Q_OS_WIN
    QSettings registry(runKey, QSettings::NativeFormat);
    return registry.value("MikuMikuPerch")
               .toString()
               .compare(loginCommand(), Qt::CaseInsensitive) == 0;
#else
    QFile entry(entryPath());
    if (!entry.open(QIODevice::ReadOnly))
        return false;
    const auto lines = entry.readAll().split('\n');
    return lines.contains(execLine()) && !lines.contains("Hidden=true");
#endif
}
QString registerAtLogin(bool enabled)
{
    if (registeredAtLogin() == enabled)
        return {};
#ifdef Q_OS_WIN
    QSettings registry(runKey, QSettings::NativeFormat);
    if (enabled)
        registry.setValue("MikuMikuPerch", loginCommand());
    else
        registry.remove("MikuMikuPerch");
    registry.sync();
    return registry.status() == QSettings::NoError ? QString{}
                                                   : QObject::tr("无法更新登录启动设置。");
#else
    const auto path = entryPath();
    if (!enabled)
        return QFile::remove(path) ? QString{} : QObject::tr("无法更新登录启动设置。");
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
        return QObject::tr("无法更新登录启动设置。");
    const QByteArray body = "[Desktop Entry]\nType=Application\nName=MikuMikuPerch\n" +
                            execLine() + "\nTerminal=false\n";
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(body) == body.size() && file.commit()
               ? QString{}
               : QObject::tr("无法更新登录启动设置。");
#endif
}
} // namespace mmp::qtapp
