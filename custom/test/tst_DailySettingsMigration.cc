#include "DailySettingsMigration.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QSettings>
#include <QtCore/QStandardPaths>
#include <QtCore/QTemporaryDir>
#include <QtTest/QTest>

#include <utility>

using DroneHub::DailySettingsMigration::Result;
using DroneHub::DailySettingsMigration::run;

namespace {

const QString kOrgName = QStringLiteral("DroneHub Test Org");
const QString kOrgDomain = QStringLiteral("migration.test.dronehub.invalid");

struct Paths
{
    QString ini;
    QString paramCacheFile;
    QString cacheDir;
};

/// Same resolution rules as the production code, used to arrange and assert.
Paths pathsFor(const QString& appName)
{
    const QString previous = QCoreApplication::applicationName();
    QCoreApplication::setOrganizationName(kOrgName);
    QCoreApplication::setOrganizationDomain(kOrgDomain);
    QCoreApplication::setApplicationName(appName);

    Paths p;
    p.ini = QSettings().fileName();
    const QFileInfo info(p.ini);
    p.paramCacheFile = info.dir().absoluteFilePath(info.completeBaseName() + QStringLiteral("/ParamCache/1_1.v2"));
    p.cacheDir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);

    QCoreApplication::setApplicationName(previous);
    return p;
}

bool writeFile(const QString& path, const QByteArray& content)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        return false;
    }
    QFile f(path);
    return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(content) == content.size();
}

QByteArray readFile(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

}  // namespace

class tst_DailySettingsMigration : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanup();

    void noDailySettings_isNoop();
    void migratesSettingsParamCacheAndCache();
    void secondRun_isNoop();
    void existingStableSettings_areNotOverwritten();

private:
    void removeAppDirs(const QString& appName);

    QTemporaryDir _configRoot;
    QStringList _usedApps;
};

void tst_DailySettingsMigration::initTestCase()
{
    QVERIFY(_configRoot.isValid());
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, _configRoot.path());
}

void tst_DailySettingsMigration::removeAppDirs(const QString& appName)
{
    for (const QString& name : {appName, appName + QStringLiteral(" Daily")}) {
        const Paths p = pathsFor(name);
        QDir(p.cacheDir).removeRecursively();
    }
}

void tst_DailySettingsMigration::cleanup()
{
    for (const QString& app : std::as_const(_usedApps)) {
        removeAppDirs(app);
    }
    _usedApps.clear();
}

void tst_DailySettingsMigration::noDailySettings_isNoop()
{
    const QString app = QStringLiteral("NoDailyApp");
    _usedApps << app;

    QCOMPARE(run(app, kOrgName, kOrgDomain), Result::NothingToDo);
    QVERIFY(!QFileInfo::exists(pathsFor(app).ini));
}

void tst_DailySettingsMigration::migratesSettingsParamCacheAndCache()
{
    const QString app = QStringLiteral("MigrateApp");
    _usedApps << app;
    const Paths daily = pathsFor(app + QStringLiteral(" Daily"));
    const Paths stable = pathsFor(app);
    QVERIFY(daily.ini != stable.ini);
    QVERIFY(daily.cacheDir != stable.cacheDir);

    QVERIFY(writeFile(daily.ini, "[General]\nsavePath=/data/DroneHubGCS Daily\nlanguage=73\n"));
    QVERIFY(writeFile(daily.paramCacheFile, "param-cache"));
    QVERIFY(writeFile(daily.cacheDir + QStringLiteral("/QGCMapCache/tiles.db"), "tiles"));

    QCOMPARE(run(app, kOrgName, kOrgDomain), Result::Migrated);

    // Settings copied verbatim — savePath still points at the existing data folder.
    QCOMPARE(readFile(stable.ini), readFile(daily.ini));
    QVERIFY(QFileInfo::exists(daily.ini));
    QCOMPARE(readFile(stable.paramCacheFile), QByteArray("param-cache"));

    // Cache moved, not copied.
    QCOMPARE(readFile(stable.cacheDir + QStringLiteral("/QGCMapCache/tiles.db")), QByteArray("tiles"));
    QVERIFY(!QFileInfo::exists(daily.cacheDir));

    // The application name is restored for QGCApplication.
    QCOMPARE(QCoreApplication::applicationName(), QStringLiteral("tst_DailySettingsMigration"));
}

void tst_DailySettingsMigration::secondRun_isNoop()
{
    const QString app = QStringLiteral("SecondRunApp");
    _usedApps << app;
    const Paths daily = pathsFor(app + QStringLiteral(" Daily"));
    const Paths stable = pathsFor(app);

    QVERIFY(writeFile(daily.ini, "[General]\nkey=daily\n"));
    QCOMPARE(run(app, kOrgName, kOrgDomain), Result::Migrated);

    // The stable app has since changed its settings; the daily file changed too.
    QVERIFY(writeFile(stable.ini, "[General]\nkey=stable-edited\n"));
    QVERIFY(writeFile(daily.ini, "[General]\nkey=daily-newer\n"));

    QCOMPARE(run(app, kOrgName, kOrgDomain), Result::NothingToDo);
    QCOMPARE(readFile(stable.ini), QByteArray("[General]\nkey=stable-edited\n"));
}

void tst_DailySettingsMigration::existingStableSettings_areNotOverwritten()
{
    const QString app = QStringLiteral("FreshStableApp");
    _usedApps << app;
    const Paths daily = pathsFor(app + QStringLiteral(" Daily"));
    const Paths stable = pathsFor(app);

    QVERIFY(writeFile(daily.ini, "[General]\nkey=daily\n"));
    QVERIFY(writeFile(daily.cacheDir + QStringLiteral("/x"), "daily-cache"));
    QVERIFY(writeFile(stable.ini, "[General]\nkey=stable\n"));

    QCOMPARE(run(app, kOrgName, kOrgDomain), Result::NothingToDo);
    QCOMPARE(readFile(stable.ini), QByteArray("[General]\nkey=stable\n"));
    QVERIFY(QFileInfo::exists(daily.cacheDir + QStringLiteral("/x")));  // daily cache untouched
}

QTEST_GUILESS_MAIN(tst_DailySettingsMigration)
#include "tst_DailySettingsMigration.moc"
