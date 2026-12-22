#include "SpeechEnglishFallback.h"

#include <QtCore/QIODevice>
#include <QtCore/QXmlStreamReader>

#include <algorithm>

namespace DroneHub {

namespace {

constexpr int kMaxArgDepth = 2;            ///< captured arguments are mapped this many levels deep
constexpr qsizetype kMinPatternLiteral = 3;
constexpr qsizetype kMaxSpanWords = 8;      ///< longest word span tried when segmenting a sentence
constexpr qsizetype kMaxPatternWords = 24;  ///< longer utterances are segmented with exact lookups only

/// %1..%99, %L1 and %n / %Ln — the placeholders QString::arg() and tr() plurals substitute.
const QRegularExpression& placeholderRegex()
{
    static const QRegularExpression re(QStringLiteral(R"(%L?(\d{1,2}|n))"));
    return re;
}

int placeholderNumber(QStringView token)
{
    // "n" (plural count) is stored as 0 so it never collides with a positional argument.
    return token == u"n" ? 0 : token.toInt();
}

/// Escapes a literal translation segment. Inner whitespace must be present (\s+); whitespace that
/// touches a placeholder is optional (\s*) because an argument may be empty (QGC passes "" for a
/// single battery or a single vehicle).
QString literalToRegex(QStringView literal, bool placeholderBefore, bool placeholderAfter)
{
    QString out;
    qsizetype i = 0;
    while (i < literal.size()) {
        if (literal.at(i).isSpace()) {
            const qsizetype start = i;
            while (i < literal.size() && literal.at(i).isSpace()) {
                ++i;
            }
            const bool touchesPlaceholder = (start == 0 && placeholderBefore) ||
                                            (i == literal.size() && placeholderAfter);
            out += touchesPlaceholder ? QStringLiteral(R"(\s*)") : QStringLiteral(R"(\s+)");
        } else {
            const qsizetype start = i;
            while (i < literal.size() && !literal.at(i).isSpace()) {
                ++i;
            }
            out += QRegularExpression::escape(literal.mid(start, i - start).toString());
        }
    }
    return out;
}

} // namespace

bool SpeechEnglishFallback::containsGeorgian(QStringView text)
{
    // Georgian (U+10A0–U+10FF), Georgian Extended / Mtavruli (U+1C90–U+1CBF), Supplement (U+2D00–U+2D2F).
    return std::any_of(text.begin(), text.end(), [](QChar c) {
        const char16_t u = c.unicode();
        return (u >= 0x10A0 && u <= 0x10FF) || (u >= 0x1C90 && u <= 0x1CBF) || (u >= 0x2D00 && u <= 0x2D2F);
    });
}

bool SpeechEnglishFallback::load(QIODevice& tsDevice)
{
    _exact.clear();
    _patterns.clear();

    QXmlStreamReader xml(&tsDevice);
    QString source;
    QStringList translations;
    bool inMessage = false;
    bool usable = false;

    while (!xml.atEnd()) {
        const QXmlStreamReader::TokenType token = xml.readNext();
        if (token == QXmlStreamReader::StartElement) {
            const QStringView name = xml.name();
            if (name == u"message") {
                inMessage = true;
                source.clear();
                translations.clear();
                usable = false;
            } else if (inMessage && name == u"source") {
                source = xml.readElementText();
            } else if (inMessage && name == u"translation") {
                const QStringView type = xml.attributes().value(QStringLiteral("type"));
                usable = type.isEmpty() || type == u"finished";
                if (!usable) {
                    xml.skipCurrentElement();
                    continue;
                }
                // Either plain text or <numerusform> children.
                QString text;
                while (!xml.atEnd()) {
                    const QXmlStreamReader::TokenType inner = xml.readNext();
                    if (inner == QXmlStreamReader::Characters) {
                        text += xml.text();
                    } else if (inner == QXmlStreamReader::StartElement && xml.name() == u"numerusform") {
                        translations.append(xml.readElementText());
                    } else if (inner == QXmlStreamReader::EndElement && xml.name() == u"translation") {
                        break;
                    }
                }
                if (!text.trimmed().isEmpty()) {
                    translations.append(text);
                }
            }
        } else if (token == QXmlStreamReader::EndElement && xml.name() == u"message") {
            if (usable && !source.isEmpty()) {
                for (const QString& translation : std::as_const(translations)) {
                    _addEntry(source, translation);
                }
            }
            inMessage = false;
        }
    }

    if (xml.hasError()) {
        _exact.clear();
        _patterns.clear();
        return false;
    }

    std::stable_sort(_patterns.begin(), _patterns.end(), [](const Pattern& a, const Pattern& b) {
        return a.literalLength > b.literalLength;
    });
    return true;
}

void SpeechEnglishFallback::_addEntry(const QString& source, const QString& translation)
{
    const QString normalized = translation.simplified();
    const QString normalizedSource = source.simplified();
    if (normalized.isEmpty() || normalized == normalizedSource || !containsGeorgian(normalized)) {
        return;
    }

    if (!placeholderRegex().match(normalized).hasMatch()) {
        // Several sources can share one translation; the first one in the catalog wins.
        _exact.tryEmplace(normalized.toLower(), normalizedSource);
        return;
    }

    Pattern pattern;
    pattern.source = normalizedSource;
    QString regexText = QStringLiteral("^");
    QString literalText;
    qsizetype pos = 0;
    bool placeholderBefore = false;
    QRegularExpressionMatchIterator it = placeholderRegex().globalMatch(normalized);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        const QStringView literal = QStringView(normalized).mid(pos, m.capturedStart() - pos);
        literalText += literal;
        regexText += literalToRegex(literal, placeholderBefore, true);
        regexText += QStringLiteral("(.*?)");
        pattern.argNumbers.append(placeholderNumber(m.capturedView(1)));
        placeholderBefore = true;
        pos = m.capturedEnd();
    }
    const QStringView tail = QStringView(normalized).mid(pos);
    literalText += tail;
    regexText += literalToRegex(tail, placeholderBefore, false);
    regexText += QStringLiteral("$");

    // A pattern with (almost) no Georgian literal text would swallow arbitrary speech.
    pattern.literalLength = literalText.simplified().size();
    if (pattern.literalLength < kMinPatternLiteral || !containsGeorgian(literalText)) {
        return;
    }

    pattern.regex = QRegularExpression(regexText,
                                       QRegularExpression::CaseInsensitiveOption |
                                       QRegularExpression::DotMatchesEverythingOption);
    if (!pattern.regex.isValid()) {
        return;
    }
    pattern.regex.optimize();
    _patterns.append(std::move(pattern));
}

QString SpeechEnglishFallback::toEnglish(const QString& text) const
{
    return _toEnglish(text, 0);
}

QString SpeechEnglishFallback::_toEnglish(const QString& text, int depth) const
{
    if (!containsGeorgian(text)) {
        return text;
    }

    const QString normalized = text.simplified();
    const QStringList words = normalized.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    const bool allowPatterns = words.size() <= kMaxPatternWords;

    QString whole;
    if (_matchWhole(normalized, depth, allowPatterns, whole)) {
        return whole;
    }

    // Sentences assembled from several tr() pieces (e.g. breach type + "fence breached", or
    // "Vehicle 1 " + "armed") match no single catalog entry: map the longest known word spans.
    QStringList out;
    out.reserve(words.size());
    qsizetype i = 0;
    while (i < words.size()) {
        if (!containsGeorgian(words.at(i))) {
            out.append(words.at(i));
            ++i;
            continue;
        }
        bool matched = false;
        const qsizetype maxEnd = std::min<qsizetype>(words.size(), i + kMaxSpanWords);
        for (qsizetype end = maxEnd; end > i; --end) {
            QString mapped;
            const QString span = words.mid(i, end - i).join(QLatin1Char(' '));
            if (_matchWhole(span, depth, allowPatterns, mapped)) {
                out.append(mapped);
                i = end;
                matched = true;
                break;
            }
        }
        if (!matched) {
            out.append(words.at(i));   // unknown word: left as is
            ++i;
        }
    }
    return out.join(QLatin1Char(' ')).simplified();
}

bool SpeechEnglishFallback::_matchWhole(const QString& normalized, int depth, bool allowPatterns, QString& result) const
{
    const auto exact = _exact.constFind(normalized.toLower());
    if (exact != _exact.constEnd()) {
        result = exact.value();
        return true;
    }
    if (!allowPatterns) {
        return false;
    }

    for (const Pattern& pattern : _patterns) {
        const QRegularExpressionMatch m = pattern.regex.match(normalized);
        if (!m.hasMatch()) {
            continue;
        }

        // Placeholder number -> captured (and recursively mapped) argument.
        QHash<int, QString> args;
        for (qsizetype group = 0; group < pattern.argNumbers.size(); ++group) {
            const int number = pattern.argNumbers.at(group);
            if (args.contains(number)) {
                continue;
            }
            // Keep the argument's own edge whitespace: "Vehicle %1 " feeds "%1Communication lost".
            const QString captured = m.captured(static_cast<int>(group) + 1);
            if (depth >= kMaxArgDepth || !containsGeorgian(captured)) {
                args.insert(number, captured);
                continue;
            }
            const qsizetype lead = std::distance(captured.cbegin(),
                std::find_if_not(captured.cbegin(), captured.cend(), [](QChar c) { return c.isSpace(); }));
            const qsizetype trail = std::distance(captured.crbegin(),
                std::find_if_not(captured.crbegin(), captured.crend(), [](QChar c) { return c.isSpace(); }));
            args.insert(number, captured.left(lead) + _toEnglish(captured, depth + 1) + captured.right(trail));
        }

        // Substitute into the source in one pass so argument text is never re-scanned.
        QString substituted;
        substituted.reserve(pattern.source.size() + 32);
        qsizetype pos = 0;
        QRegularExpressionMatchIterator it = placeholderRegex().globalMatch(pattern.source);
        while (it.hasNext()) {
            const QRegularExpressionMatch p = it.next();
            substituted += QStringView(pattern.source).mid(pos, p.capturedStart() - pos);
            const auto arg = args.constFind(placeholderNumber(p.capturedView(1)));
            substituted += (arg != args.constEnd()) ? arg.value() : p.captured(0);
            pos = p.capturedEnd();
        }
        substituted += QStringView(pattern.source).mid(pos);
        result = substituted.simplified();
        return true;
    }
    return false;
}

} // namespace DroneHub
