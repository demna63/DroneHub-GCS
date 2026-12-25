#include "SearchMatch.h"

#include <algorithm>
#include <array>

namespace {

struct Synonym
{
    QStringView stem;       ///< start of the typed word, so Georgian case endings match too
    const char *words;      ///< space separated
};

constexpr std::array kSynonyms = {
    // PX4 and ArduPilot shorten the same word differently (BAT1_ / BATT_)
    Synonym{ u"batt",           "bat" },
    Synonym{ u"altitude",       "alt" },
    Synonym{ u"compass",        "mag" },
    Synonym{ u"speed",          "vel" },
    Synonym{ u"motor",          "mot" },
    Synonym{ u"ბატარე",         "bat batt battery" },
    Synonym{ u"ძაბვ",           "volt voltage" },
    Synonym{ u"დენ",            "current amp" },
    Synonym{ u"უჯრედ",          "cell" },
    Synonym{ u"ტევადობ",        "capacity" },
    Synonym{ u"კვებ",           "power batt" },
    Synonym{ u"ძრავ",           "motor mot" },
    Synonym{ u"პროპელერ",       "propeller rotor" },
    Synonym{ u"კომპას",         "compass mag" },
    Synonym{ u"აქსელერომეტრ",   "accelerometer accel acc" },
    Synonym{ u"გიროსკოპ",       "gyro" },
    Synonym{ u"ბარომეტრ",       "barometer baro" },
    Synonym{ u"სენსორ",         "sensor" },
    Synonym{ u"სიმაღლ",         "altitude alt height" },
    Synonym{ u"სიჩქარ",         "speed velocity vel" },
    Synonym{ u"კურს",           "heading yaw" },
    Synonym{ u"დაშვებ",         "land" },
    Synonym{ u"აფრენ",          "takeoff" },
    Synonym{ u"დაბრუნებ",       "return rtl" },
    Synonym{ u"სახლ",           "home" },
    Synonym{ u"რადიო",          "radio rc" },
    Synonym{ u"ფილტრ",          "filter notch" },
    Synonym{ u"ვიბრაცი",        "vibration vibe" },
    Synonym{ u"წერტილ",         "waypoint wp" },
    Synonym{ u"გეოზონ",         "fence geofence" },
    Synonym{ u"კამერ",          "camera cam" },
    Synonym{ u"ვიდეო",          "video" },
    Synonym{ u"რუკ",            "map" },
    Synonym{ u"ლოგ",            "log logging" },
    Synonym{ u"კალიბრ",         "calibration cal" },
    Synonym{ u"დაკალიბრ",       "calibration cal" },
    Synonym{ u"ტიუნინგ",        "tuning tune pid" },
    Synonym{ u"ფრენ",           "flight fly" },
    Synonym{ u"რეჟიმ",          "mode" },
    Synonym{ u"ჩართვ",          "arm arming enable" },
    Synonym{ u"უსაფრთხო",       "safety failsafe" },
    Synonym{ u"ქარ",            "wind" },
    Synonym{ u"ერთეულ",         "unit units" },
    Synonym{ u"ხმა",            "audio volume" },
    Synonym{ u"ენა",            "language" },
    Synonym{ u"დაბალ",          "low" },
    Synonym{ u"კრიტიკულ",       "critical crit crt" },
    Synonym{ u"მაქსიმ",         "maximum max" },
    Synonym{ u"მინიმ",          "minimum min" },
    Synonym{ u"რადიუს",         "radius rad" },
    Synonym{ u"კუთხ",           "angle ang" },
    Synonym{ u"დაყოვნებ",       "delay timer" },
    Synonym{ u"ზღვარ",          "threshold thr limit" },
    Synonym{ u"ზღვრ",           "threshold thr limit" },
};

/// A shorter word matches too much to stand for another one
constexpr qsizetype kMinSynonymLength = 3;

bool isBreak(QChar c)
{
    return c.isSpace() || c == u'_' || c == u'-' || c == u'/' || c == u'.' || c == u',' || c == u'(' || c == u')';
}

/// True when `word` stands at the start of a word of `text`. A digit before it counts ("bat1volt").
bool atWordStart(const QString &text, const QString &word)
{
    for (qsizetype i = text.indexOf(word); i >= 0; i = text.indexOf(word, i + 1)) {
        if (i == 0 || isBreak(text.at(i - 1)) || text.at(i - 1).isDigit()) {
            return true;
        }
    }
    return false;
}

int wordScore(const QString &word, const QString &name, const QString &text)
{
    if (name == word) {
        return 100;
    }
    if (name.startsWith(word)) {
        return 80;
    }
    if (atWordStart(name, word)) {
        return 70;
    }
    if (name.contains(word)) {
        return 40;
    }
    // Inside a word of a description only word starts count: "low" must not find "allow"
    return atWordStart(text, word) ? 25 : 0;
}

/// Small corrections among equals: the main switch of a function first (BATT_MONITOR), the second and later copies
/// of it last (BATT2_MONITOR)
int rank(const QString &name)
{
    int value = 0;
    for (const QStringView ending : { u"_monitor", u"_type", u"_enable" }) {
        if (name.endsWith(ending)) {
            value += 3;
        }
    }
    const qsizetype group = name.indexOf(u'_');
    if ((group > 1) && (name.at(group - 1) >= u'2') && (name.at(group - 1) <= u'9')) {
        value -= 3;
    }
    return value;
}

/// The words joined with single spaces, for comparing a phrase whatever its separators are
QString flatten(const QString &text)
{
    QString flat;
    flat.reserve(text.size());
    for (const QChar c : text) {
        if (!isBreak(c)) {
            flat.append(c);
        } else if (!flat.isEmpty() && !flat.endsWith(u' ')) {
            flat.append(u' ');
        }
    }
    return flat.trimmed();
}

} // namespace

namespace DroneHub::SearchMatch {

QList<Term> parse(const QString &query)
{
    QList<Term> terms;
    QString word;
    const auto flush = [&terms, &word]() {
        if (word.isEmpty()) {
            return;
        }
        Term term{ word, {} };
        if (word.size() >= kMinSynonymLength) {
            for (const Synonym &synonym : kSynonyms) {
                if (word.startsWith(synonym.stem) || synonym.stem.startsWith(word)) {
                    term.synonyms += QString::fromLatin1(synonym.words).split(u' ');
                }
            }
        }
        terms.append(term);
        word.clear();
    };
    for (const QChar c : query.toLower()) {
        if (isBreak(c)) {
            flush();
        } else {
            word.append(c);
        }
    }
    flush();
    return terms;
}

int score(const QList<Term> &terms, const QString &name, const QString &text)
{
    if (terms.isEmpty()) {
        return 0;
    }
    const QString lowerName = name.toLower();
    const QString lowerText = text.toLower();
    int sum = 0;
    for (const Term &term : terms) {
        int best = wordScore(term.text, lowerName, lowerText);
        for (const QString &synonym : term.synonyms) {
            // Only whole word starts: "cal" must not find "vertical"
            const int found = atWordStart(lowerName, synonym) ? 60 : atWordStart(lowerText, synonym) ? 20 : 0;
            best = std::max(best, found);
        }
        if (best == 0) {
            return 0;
        }
        sum += best;
    }
    // Several words typed as they stand in the name ("com_low" for COM_LOW_BAT_ACT) beat the same
    // words spread over it
    int phrase = 0;
    if (terms.size() > 1) {
        QStringList words;
        for (const Term &term : terms) {
            words.append(term.text);
        }
        phrase = atWordStart(flatten(lowerName), words.join(u' ')) ? 300 : 0;
    }
    // 10 × average, then the shorter of two equal names first
    return phrase + sum * 10 / static_cast<int>(terms.size()) + std::max(0, 9 - static_cast<int>(name.size()) / 5) + rank(lowerName);
}

} // namespace DroneHub::SearchMatch
