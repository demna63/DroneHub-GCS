#pragma once

#include <QtCore/QFile>
#include <QtCore/QMap>
#include <QtCore/QString>
#include <QtCore/QXmlStreamReader>

/// The Georgian texts of a context, as the app has them in it. Empty: there is no such context
inline QMap<QString, QString> georgianOf(const QString &wanted)
{
    QFile file(QStringLiteral(":/custom/i18n/qgc_ka.ts"));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    QMap<QString, QString> georgian;
    QXmlStreamReader xml(&file);
    QString context, source;
    while (!xml.atEnd()) {
        if (xml.readNext() != QXmlStreamReader::StartElement) {
            continue;
        }
        if (xml.name() == QStringLiteral("name")) {
            context = xml.readElementText();
        } else if (xml.name() == QStringLiteral("source")) {
            source = xml.readElementText();
        } else if (xml.name() == QStringLiteral("translation") && context == wanted) {
            georgian[source] = xml.readElementText();
        }
    }
    return georgian;
}
