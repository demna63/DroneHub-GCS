#pragma once

#include <QtCore/QHash>
#include <QtCore/QList>
#include <QtCore/QRegularExpression>
#include <QtCore/QString>
#include <QtCore/QStringView>

class QIODevice;

namespace DroneHub {

/// Maps translated (Georgian) speech text back to its English source string.
///
/// QGC pins the TTS voice to en_US, and no desktop/mobile platform ships a Georgian voice, so a
/// translated alert ("კომუნიკაცია დაიკარგა") would be spoken as silence or letter-by-letter noise.
/// The catalog is built from qgc_ka.ts (translation -> source), so every string the UI translates
/// is spoken in English.
///
/// Lookup order for the whole (whitespace-normalized) text: exact match (case-insensitive), then
/// placeholder patterns ("%1 ... %2" in the translation, captured and re-substituted into the
/// source; captured arguments are mapped too). If the whole text matches nothing, it is segmented
/// into the longest known word spans (sentences assembled from several tr() pieces). Text without
/// Georgian script is returned unchanged; unknown Georgian words are left as they are.
///
/// Thread-safety: load() must complete before any toEnglish() call; toEnglish() is const and
/// re-entrant afterwards.
class SpeechEnglishFallback
{
public:
    /// Parses a Qt Linguist .ts document. Returns false (catalog cleared) on XML errors.
    bool load(QIODevice& tsDevice);

    /// See class documentation.
    QString toEnglish(const QString& text) const;

    static bool containsGeorgian(QStringView text);

    qsizetype exactCount() const { return _exact.size(); }
    qsizetype patternCount() const { return _patterns.size(); }

private:
    struct Pattern {
        QRegularExpression regex;
        QString source;
        QList<int> argNumbers;   ///< placeholder number captured by each regex group, in group order
        qsizetype literalLength = 0;
    };

    void _addEntry(const QString& source, const QString& translation);
    QString _toEnglish(const QString& text, int depth) const;
    /// Exact catalog entry, then (if allowed) placeholder patterns, for the whole normalized text.
    bool _matchWhole(const QString& normalized, int depth, bool allowPatterns, QString& result) const;

    QHash<QString, QString> _exact;   ///< lower-cased, trimmed translation -> source
    QList<Pattern> _patterns;         ///< most specific (longest literal text) first
};

} // namespace DroneHub
