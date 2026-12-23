#pragma once

#include <QtCore/QList>
#include <QtCore/QString>
#include <QtCore/QStringList>

/// Text matching of the app-wide search. No QGC dependency, so it is unit-tested alone.
namespace DroneHub::SearchMatch {

/// One typed word: itself first, then words that mean the same in parameter names and metadata
/// ("ბატარეა" also finds "batt", "ძაბვა" finds "volt"), because that metadata is English only.
struct Term
{
    QString     text;
    QStringList synonyms;
};

/// Splits on spaces, '_', '-', '/' and '.'; lower case. "BATT_LOW" gives batt + low.
QList<Term> parse(const QString &query);

/// How well an entry matches, 0 = not at all. Every term has to be found in `name` or in `text`
/// (description, keywords); a hit in the name, at a word start or exact, weighs more.
int score(const QList<Term> &terms, const QString &name, const QString &text);

} // namespace DroneHub::SearchMatch
