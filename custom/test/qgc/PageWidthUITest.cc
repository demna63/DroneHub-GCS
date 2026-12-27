#include "PageWidthUITest.h"

#include <QtCore/QScopeGuard>
#include <QtQuick/QQuickItem>
#include <QtQuick/QQuickWindow>
#include <QtTest/QTest>

#include "AppSettings.h"
#include "Fact.h"
#include "MockLink.h"
#include "QGCApplication.h"
#include "SettingsManager.h"

UT_REGISTER_TEST(PageWidthUITest, TestLabel::Integration)

namespace {

/// Texts and controls whose right edge is past the page. What scrolls by itself is not looked into.
void collectCutOff(const QQuickItem *item, const QQuickItem *page, QStringList &cutOff)
{
    const auto children = item->childItems();
    for (const QQuickItem *const child : children) {
        if (!child->isVisible() || child->inherits("QQuickFlickable")) {
            continue;
        }
        const QString text = child->property("text").toString();
        if (!text.isEmpty() || child->inherits("QQuickAbstractButton")) {
            const qreal right = child->mapToItem(page, QPointF(child->width(), 0)).x();
            if (right > page->width() + 1) {
                cutOff << QStringLiteral("'%1' ends at %2 px of %3").arg(text.left(40)).arg(right).arg(page->width());
                continue;
            }
        }
        collectCutOff(child, page, cutOff);
    }
}

}  // namespace

void PageWidthUITest::_settingsPagesFit_data()
{
    QTest::addColumn<int>("language");
    QTest::newRow("English") << static_cast<int>(QLocale::English);
    QTest::newRow("Georgian") << static_cast<int>(QLocale::Georgian);
}

void PageWidthUITest::_settingsPagesFit()
{
    QFETCH(int, language);

    ignoreLogMessage("API.QGCApplication", QtWarningMsg, QRegularExpression(QStringLiteral("localization")));
    ignoreLogMessage("API.QGCApplication.AppMessage", QtDebugMsg, QRegularExpression(QStringLiteral("showAppMessage")));

    // Before the window opens: the message about the restart then has no window to appear in
    Fact *const languageFact = SettingsManager::instance()->appSettings()->qLocaleLanguage();
    const QVariant savedLanguage = languageFact->rawValue();
    const auto restoreLanguage = qScopeGuard([languageFact, savedLanguage] { languageFact->setRawValue(savedLanguage); });
    languageFact->setRawValue(language);

    startUI();
    if (QTest::currentTestFailed()) {
        return;
    }
    while (acceptDialog(500)) {
        QTest::qWait(100);
    }
    QVERIFY(clickToolSelectDropdownButton(QStringLiteral("toolbar_viewSettings")));

    static const QStringList kPages = {
        QStringLiteral("General"),    QStringLiteral("3D View"),          QStringLiteral("Help"),
        QStringLiteral("Fly View"),   QStringLiteral("Plan View"),        QStringLiteral("Maps"),
        QStringLiteral("Video"),      QStringLiteral("Comm Links"),       QStringLiteral("Telemetry"),
        QStringLiteral("NTRIP/RTK"),  QStringLiteral("ADSB Server"),      QStringLiteral("Remote ID"),
        QStringLiteral("Claude"),     QStringLiteral("PX4 Log Transfer"),
    };
    QStringList tooWide;
    for (const QString &page : kPages) {
        const QString button = QStringLiteral("settingsButton_") + page;
        QVERIFY2(clickButtonScrolled(button, QStringLiteral("settings_buttonList")), qPrintable(page));
        QTest::qWait(150);
        const QQuickItem *const flickable = findVisibleItem(_rootItem, QStringLiteral("settingsPageFlickable"), 200);
        if (!flickable) {
            continue;   // The page lays itself out (Help, Maps)
        }
        QStringList cutOff;
        collectCutOff(flickable, flickable, cutOff);
        if (!cutOff.isEmpty()) {
            tooWide << page + QStringLiteral(": ") + cutOff.join(QStringLiteral(", "));
        }
        const qreal over = flickable->property("contentWidth").toReal() - flickable->width();
        if (over > 1) {
            tooWide << QStringLiteral("%1: %2 of %3 px").arg(page).arg(flickable->property("contentWidth").toReal()).arg(flickable->width());
        }
    }
    QVERIFY2(tooWide.isEmpty(), qPrintable(tooWide.join(QStringLiteral("; "))));
    stopUI();
}
