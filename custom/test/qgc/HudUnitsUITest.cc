#include "HudUnitsUITest.h"

#include <QtCore/QRegularExpression>
#include <QtCore/QScopeGuard>
#include <QtQuick/QQuickItem>
#include <QtTest/QTest>

#include "Fact.h"
#include "MockLink.h"
#include "SettingsManager.h"
#include "UnitsSettings.h"
#include "Vehicle.h"

UT_REGISTER_TEST(HudUnitsUITest, TestLabel::Integration)

namespace {

/// FlyViewCustomLayer has no name: it is known by its function
QQuickItem *hudIn(QQuickItem *item)
{
    if (item->metaObject()->indexOfMethod("_metricValue(QVariant)") >= 0) {
        return item;
    }
    const auto children = item->childItems();
    for (QQuickItem *const child : children) {
        if (QQuickItem *const hud = hudIn(child)) {
            return hud;
        }
    }
    return nullptr;
}

}  // namespace

void HudUnitsUITest::_unitsOfTheSettings_data()
{
    QTest::addColumn<bool>("metric");
    QTest::newRow("metric") << true;
    QTest::newRow("feet, miles, Fahrenheit") << false;
}

void HudUnitsUITest::_unitsOfTheSettings()
{
    QFETCH(bool, metric);

    // The app says that a connected vehicle keeps its units until the next start
    ignoreLogMessage("API.QGCApplication.AppMessage", QtDebugMsg, QRegularExpression(QStringLiteral("new unit now")));

    // Before the vehicle: its facts take their units when they are made
    UnitsSettings *const units = SettingsManager::instance()->unitsSettings();
    Fact *const facts[] = {units->verticalDistanceUnits(), units->horizontalDistanceUnits(), units->speedUnits(), units->temperatureUnits()};
    const int values[] = {
        metric ? UnitsSettings::VerticalDistanceUnitsMeters : UnitsSettings::VerticalDistanceUnitsFeet,
        metric ? UnitsSettings::HorizontalDistanceUnitsMeters : UnitsSettings::HorizontalDistanceUnitsFeet,
        metric ? UnitsSettings::SpeedUnitsMetersPerSecond : UnitsSettings::SpeedUnitsMilesPerHour,
        metric ? UnitsSettings::TemperatureUnitsCelsius : UnitsSettings::TemperatureUnitsFarenheit,
    };
    const QVariantList saved = {facts[0]->rawValue(), facts[1]->rawValue(), facts[2]->rawValue(), facts[3]->rawValue()};
    const auto restore = qScopeGuard([&facts, &saved] {
        for (int i = 0; i < 4; i++) {
            facts[i]->setRawValue(saved[i]);
        }
    });
    for (int i = 0; i < 4; i++) {
        facts[i]->setRawValue(values[i]);
    }

    runWithMockLink(
        [] { return MockLink::startPX4MockLink(); },
        [this, metric](QPointer<MockLink>, Vehicle *vehicle) {
            QQuickItem *const hud = hudIn(_rootItem);
            QVERIFY(hud);
            const auto shown = [hud](const QString &metricName) {
                QVariant text;
                (void) QMetaObject::invokeMethod(hud, "_metricValue", Q_RETURN_ARG(QVariant, text), Q_ARG(QVariant, metricName));
                return text.toString();
            };
            const QString length = metric ? QStringLiteral(" m") : QStringLiteral(" ft");
            const QString speed = metric ? QStringLiteral(" m/s") : QStringLiteral(" mph");
            QTRY_VERIFY_WITH_TIMEOUT(!qIsNaN(vehicle->altitudeAMSL()->rawValue().toDouble()), TestTimeout::mediumMs());
            for (const auto &[name, unit] : {std::pair("altitude", length), std::pair("amsl", length), std::pair("distanceToHome", length),
                                             std::pair("groundSpeed", speed), std::pair("airSpeed", speed), std::pair("climbRate", speed)}) {
                const QString text = shown(QString::fromLatin1(name));
                QVERIFY2(text.endsWith(unit), qPrintable(QStringLiteral("%1: '%2', not in%3").arg(QString::fromLatin1(name), text, unit)));
            }
            // The number itself is in that unit
            const double meters = vehicle->altitudeAMSL()->rawValue().toDouble();
            QVERIFY(qAbs(shown(QStringLiteral("amsl")).section(u' ', 0, 0).toDouble() - (metric ? meters : meters / 0.3048)) < 5);

            const QString temperature = shown(QStringLiteral("temperature"));
            const bool hasReading = temperature.contains(QRegularExpression(QStringLiteral("[0-9]")));
            QVERIFY2(!hasReading || temperature.endsWith(metric ? QStringLiteral("°C") : QStringLiteral("°F")), qPrintable(temperature));
        });
}
