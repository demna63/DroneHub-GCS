#include "SpeechEnglishFallback.h"

#include <QtCore/QBuffer>
#include <QtCore/QFile>
#include <QtTest/QTest>

using DroneHub::SpeechEnglishFallback;

namespace {

QByteArray tsDocument(const QString& messages)
{
    return QStringLiteral(
               "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!DOCTYPE TS>\n"
               "<TS version=\"2.1\" language=\"ka_GE\"><context><name>Vehicle</name>%1</context></TS>\n")
        .arg(messages)
        .toUtf8();
}

QString message(const QString& source, const QString& translation, const QString& type = QString())
{
    const QString typeAttr = type.isEmpty() ? QString() : QStringLiteral(" type=\"%1\"").arg(type);
    return QStringLiteral("<message><source>%1</source><translation%2>%3</translation></message>")
        .arg(source, typeAttr, translation);
}

SpeechEnglishFallback loaded(const QString& messages)
{
    SpeechEnglishFallback fallback;
    QByteArray data = tsDocument(messages);
    QBuffer buffer(&data);
    buffer.open(QIODevice::ReadOnly);
    if (!fallback.load(buffer)) {
        qFatal("synthetic .ts failed to parse");
    }
    return fallback;
}

} // namespace

class tst_SpeechEnglishFallback : public QObject
{
    Q_OBJECT

private slots:
    void englishTextIsUntouched();
    void exactMatchIsCaseAndWhitespaceInsensitive();
    void unfinishedAndVanishedEntriesAreIgnored();
    void firstSourceWinsOnDuplicateTranslation();
    void placeholderPatternSubstitutesArguments();
    void emptyArgumentStillMatches();
    void argumentsAreMappedRecursively();
    void reorderedPlaceholders();
    void numerusFormsAreLoaded();
    void placeholderOnlyTranslationIsNotAPattern();
    void concatenatedPiecesAreSegmented();
    void unknownGeorgianIsLeftAsIs();
    void malformedXmlFails();
    void realCatalogMapsSpokenAlerts();
};

void tst_SpeechEnglishFallback::englishTextIsUntouched()
{
    const SpeechEnglishFallback fb = loaded(message(QStringLiteral("armed"), QStringLiteral("დაქოქილი")));
    QCOMPARE(fb.toEnglish(QStringLiteral("vehicle 1 armed")), QStringLiteral("vehicle 1 armed"));
    QCOMPARE(fb.toEnglish(QString()), QString());
}

void tst_SpeechEnglishFallback::exactMatchIsCaseAndWhitespaceInsensitive()
{
    const SpeechEnglishFallback fb = loaded(message(QStringLiteral("Low Battery Failsafe"),
                                                    QStringLiteral("დაბალი ბატარეა Failsafe")));
    QCOMPARE(fb.exactCount(), 1);
    QCOMPARE(fb.toEnglish(QStringLiteral("  დაბალი   ბატარეა failsafe ")), QStringLiteral("Low Battery Failsafe"));
}

void tst_SpeechEnglishFallback::unfinishedAndVanishedEntriesAreIgnored()
{
    const SpeechEnglishFallback fb = loaded(
        message(QStringLiteral("armed"), QStringLiteral("დაქოქილი"), QStringLiteral("unfinished")) +
        message(QStringLiteral("disarmed"), QStringLiteral("გამორთული"), QStringLiteral("vanished")) +
        message(QStringLiteral("same"), QStringLiteral("same")));
    QCOMPARE(fb.exactCount(), 0);
    QCOMPARE(fb.toEnglish(QStringLiteral("დაქოქილი")), QStringLiteral("დაქოქილი"));
}

void tst_SpeechEnglishFallback::firstSourceWinsOnDuplicateTranslation()
{
    const SpeechEnglishFallback fb = loaded(message(QStringLiteral("Armed"), QStringLiteral("დაქოქილი")) +
                                            message(QStringLiteral("ARMED state"), QStringLiteral("დაქოქილი")));
    QCOMPARE(fb.toEnglish(QStringLiteral("დაქოქილი")), QStringLiteral("Armed"));
}

void tst_SpeechEnglishFallback::placeholderPatternSubstitutesArguments()
{
    const SpeechEnglishFallback fb = loaded(message(QStringLiteral("%1Communication lost on %2 link."),
                                                    QStringLiteral("%1კომუნიკაცია დაიკარგა %2 ბმულზე.")));
    QCOMPARE(fb.patternCount(), 1);
    QCOMPARE(fb.toEnglish(QStringLiteral("vehicle 2 კომუნიკაცია დაიკარგა udp ბმულზე.")),
             QStringLiteral("vehicle 2 Communication lost on udp link."));
}

void tst_SpeechEnglishFallback::emptyArgumentStillMatches()
{
    // QGC passes "" for the battery id when there is a single battery.
    const SpeechEnglishFallback fb = loaded(message(QStringLiteral("battery %1 level low"),
                                                    QStringLiteral("ბატარეა %1 დონე დაბალია")));
    QCOMPARE(fb.toEnglish(QStringLiteral(" ბატარეა  დონე დაბალია ")), QStringLiteral("battery level low"));
    QCOMPARE(fb.toEnglish(QStringLiteral("ბატარეა 2 დონე დაბალია")), QStringLiteral("battery 2 level low"));
}

void tst_SpeechEnglishFallback::argumentsAreMappedRecursively()
{
    const SpeechEnglishFallback fb = loaded(
        message(QStringLiteral("%1Communication lost on %2 link."), QStringLiteral("%1კომუნიკაცია დაიკარგა %2 ბმულზე.")) +
        message(QStringLiteral("primary"), QStringLiteral("ძირითად")));
    QCOMPARE(fb.toEnglish(QStringLiteral("კომუნიკაცია დაიკარგა ძირითად ბმულზე.")),
             QStringLiteral("Communication lost on primary link."));
}

void tst_SpeechEnglishFallback::reorderedPlaceholders()
{
    const SpeechEnglishFallback fb = loaded(message(QStringLiteral("%1 of %2 done"),
                                                    QStringLiteral("%2-დან %1 დასრულდა")));
    QCOMPARE(fb.toEnglish(QStringLiteral("10-დან 3 დასრულდა")), QStringLiteral("3 of 10 done"));
}

void tst_SpeechEnglishFallback::numerusFormsAreLoaded()
{
    const SpeechEnglishFallback fb = loaded(QStringLiteral(
        "<message numerus=\"yes\"><source>%n satellites</source>"
        "<translation><numerusform>%n თანამგზავრი</numerusform></translation></message>"));
    QCOMPARE(fb.toEnglish(QStringLiteral("7 თანამგზავრი")), QStringLiteral("7 satellites"));
}

void tst_SpeechEnglishFallback::placeholderOnlyTranslationIsNotAPattern()
{
    const SpeechEnglishFallback fb = loaded(message(QStringLiteral("%1 %2"), QStringLiteral("%2 %1")) +
                                            message(QStringLiteral("%1 ok"), QStringLiteral("%1 კი")));
    QCOMPARE(fb.patternCount(), 0);   // "%2 %1" has no literal text, "კი" is under the minimum
    QCOMPARE(fb.toEnglish(QStringLiteral("abc კი")), QStringLiteral("abc კი"));
}

void tst_SpeechEnglishFallback::concatenatedPiecesAreSegmented()
{
    // Vehicle.cc: _say(breachTypeStr + " " + tr("fence breached")) and "%1 %2".arg(vehicleId, tr("armed")).
    const SpeechEnglishFallback fb = loaded(
        message(QStringLiteral("maximum altitude"), QStringLiteral("მაქსიმალური სიმაღლე")) +
        message(QStringLiteral("fence breached"), QStringLiteral("ღობე დაირღვა")) +
        message(QStringLiteral("Vehicle %1 "), QStringLiteral("აპარატი %1 ")) +
        message(QStringLiteral("armed"), QStringLiteral("დაქოქილი")));
    QCOMPARE(fb.toEnglish(QStringLiteral("მაქსიმალური სიმაღლე ღობე დაირღვა")),
             QStringLiteral("maximum altitude fence breached"));
    QCOMPARE(fb.toEnglish(QStringLiteral("აპარატი 1 დაქოქილი")), QStringLiteral("Vehicle 1 armed"));
}

void tst_SpeechEnglishFallback::unknownGeorgianIsLeftAsIs()
{
    const SpeechEnglishFallback fb = loaded(message(QStringLiteral("armed"), QStringLiteral("დაქოქილი")));
    QCOMPARE(fb.toEnglish(QStringLiteral("უცნობი დაქოქილი")), QStringLiteral("უცნობი armed"));
}

void tst_SpeechEnglishFallback::malformedXmlFails()
{
    SpeechEnglishFallback fb;
    QByteArray data("<TS><context><message><source>a</source><translation>ა</translation>");
    QBuffer buffer(&data);
    buffer.open(QIODevice::ReadOnly);
    QVERIFY(!fb.load(buffer));
    QCOMPARE(fb.exactCount(), 0);
}

void tst_SpeechEnglishFallback::realCatalogMapsSpokenAlerts()
{
    QFile ts(QStringLiteral(DRONEHUB_KA_TS));
    QVERIFY2(ts.open(QIODevice::ReadOnly), qPrintable(ts.fileName()));
    SpeechEnglishFallback fb;
    QVERIFY(fb.load(ts));
    QVERIFY(fb.exactCount() > 1000);
    QVERIFY(fb.patternCount() > 50);

    // Every user-facing translation that the vehicle speaks must come back as English.
    const QString armedKa = QStringLiteral("დაქოქილი");
    QCOMPARE(fb.toEnglish(armedKa).toLower(), QStringLiteral("armed"));
    const QString commLost = QStringLiteral("%1კომუნიკაცია დაიკარგა %2 ბმულზე.");
    const QString spoken = commLost.arg(QString(), QStringLiteral("udp")).toLower();
    QVERIFY2(!SpeechEnglishFallback::containsGeorgian(fb.toEnglish(spoken)), qPrintable(fb.toEnglish(spoken)));
}

QTEST_GUILESS_MAIN(tst_SpeechEnglishFallback)
#include "tst_SpeechEnglishFallback.moc"
