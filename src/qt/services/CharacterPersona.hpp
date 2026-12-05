// SPDX-License-Identifier: MIT
#pragma once
#include "CharacterData.hpp"
#include <QStringConverter>

// The original Windows host writes a UTF-16LE BOM and its Name and Persona in [Mascot].
// Preserve the other sections/keys when updating a profile from that host.
namespace mmp::qtapp
{
class CharacterPersona
{
  public:
    explicit CharacterPersona(const std::wstring &model)
        : path(QString::fromStdWString(
              MikuMikuPerch::CharacterDataFile(model, L".ini", true)))
    {
        QFile f(path);
        if (f.open(QIODevice::ReadOnly) && f.size() <= 1024 * 1024)
        {
            auto bytes = f.readAll();
            QStringDecoder decode(
                QStringConverter::encodingForData(bytes).value_or(QStringConverter::Utf8));
            QString text = decode(bytes);
            rows = text.replace("\r\n", "\n").split('\n');
        }
    }
    QString read(QString key) const
    {
        bool mascot = false;
        for (const auto &line : rows)
        {
            if (line.startsWith('['))
                mascot = line.trimmed().compare("[Mascot]", Qt::CaseInsensitive) == 0;
            else if (mascot && line.startsWith(key + '=', Qt::CaseInsensitive))
            {
                QString value = line.mid(key.size() + 1), result;
                for (qsizetype i = 0; i < value.size(); ++i)
                {
                    if (key == "Persona" && value[i] == '\\' && i + 1 < value.size())
                    {
                        ++i;
                        result += value[i] == 'n' ? QChar('\n') : value[i];
                    }
                    else
                        result += value[i];
                }
                return result;
            }
        }
        return {};
    }
    bool save(QString name, QString persona)
    {
        name.remove('\r').replace('\n', ' ');
        persona.replace("\\", "\\\\").remove('\r').replace("\n", "\\n");
        auto first = std::find_if(rows.begin(), rows.end(), [](const QString &row) {
            return row.trimmed().compare("[Mascot]", Qt::CaseInsensitive) == 0;
        });
        if (first == rows.end())
        {
            rows.append("[Mascot]");
            first = std::prev(rows.end());
        }
        auto pos = std::distance(rows.begin(), first) + 1;
        for (auto item : {std::pair{QString("Name"), name}, std::pair{QString("Persona"), persona}})
        {
            auto i = pos;
            while (i < rows.size() && !rows[i].startsWith('[') &&
                   !rows[i].startsWith(item.first + '=', Qt::CaseInsensitive))
                ++i;
            if (i < rows.size() && rows[i].startsWith(item.first + '=', Qt::CaseInsensitive))
                rows[i] = item.first + '=' + item.second;
            else
                rows.insert(i, item.first + '=' + item.second);
        }
        QStringEncoder encode(QStringConverter::Utf16LE, QStringConverter::Flag::WriteBom);
        QByteArray data = encode(rows.join("\r\n"));
        QSaveFile f(path);
        return f.open(QIODevice::WriteOnly) && f.write(data) == data.size() && f.commit();
    }

  private:
    QString path;
    QStringList rows;
};
} // namespace mmp::qtapp
