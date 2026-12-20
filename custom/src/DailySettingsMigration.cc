/****************************************************************************
 *
 * DroneHub GCS — one-time migration of the "Daily" settings space into the
 * stable one.
 *
 * QGC builds without QGC_STABLE_BUILD append " Daily" to the application name,
 * and that name keys the QSettings file, the parameter cache, the cache
 * directory and the default data folder. Every DroneHub release up to 1.1.3
 * shipped as such a daily build, so the first stable build would otherwise
 * start with empty settings (comm links, language, DHGM/Cloud config, HUD
 * layout) and without its map/parameter caches.
 *
 * In a stable QGC build, run() is registered with Q_COREAPP_STARTUP_FUNCTION:
 * it executes inside the QCoreApplication constructor, i.e. before
 * QGCApplication sets the final names and reads the first setting. A daily
 * build registers nothing.
 *
 * Only when the stable settings file does not exist yet and the daily one does:
 *   - copies "<App> Daily.ini" -> "<App>.ini". The stored savePath keeps
 *     pointing at the existing "<Documents>/<App> Daily" folder, so missions,
 *     logs, telemetry and MavlinkActions stay where they are — no user data moves.
 *   - copies the "<App> Daily/" config folder (ParamCache) -> "<App>/".
 *   - renames the cache directory (map tiles, component info). A rename is
 *     instant even for a large offline-tile cache; if it fails the cache is
 *     simply rebuilt on demand.
 * The daily settings file is left in place. A failed settings copy leaves no
 * stable file behind, so the migration is retried on the next start.
 *
 ****************************************************************************/

#include "DailySettingsMigration.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QLoggingCategory>
#include <QtCore/QSettings>
#include <QtCore/QStandardPaths>

Q_LOGGING_CATEGORY(DroneHubSettingsMigrationLog, "DroneHub.SettingsMigration")

namespace DroneHub::DailySettingsMigration {
namespace {

struct Locations
{
    QString iniFile;    ///< QSettings file (IniFormat, as QGCApplication uses it)
    QString configDir;  ///< "<ini dir>/<ini base name>" — parent of ParameterManager's ParamCache
    QString cacheDir;   ///< QStandardPaths::CacheLocation
};

/// Resolves the per-application locations exactly the way QGCApplication will
/// (default-constructed QSettings after setApplicationName), so the paths match
/// on every platform without hard-coding them.
Locations locationsFor(const QString& applicationName)
{
    QCoreApplication::setApplicationName(applicationName);

    Locations loc;
    loc.iniFile = QSettings().fileName();
    const QFileInfo iniInfo(loc.iniFile);
    loc.configDir = iniInfo.dir().absoluteFilePath(iniInfo.completeBaseName());
    loc.cacheDir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    return loc;
}

/// Recursive copy that never overwrites an existing destination file.
/// Returns false on the first failure; a partial copy is harmless (cache data).
bool copyDirRecursively(const QString& srcPath, const QString& dstPath)
{
    const QDir src(srcPath);
    const QDir dst(dstPath);
    if (!QDir().mkpath(dstPath)) {
        return false;
    }

    QDirIterator it(srcPath, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        const QString target = dst.filePath(src.relativeFilePath(path));
        if (it.fileInfo().isDir()) {
            if (!QDir().mkpath(target)) {
                return false;
            }
        } else if (!QFileInfo::exists(target) && !QFile::copy(path, target)) {
            return false;
        }
    }
    return true;
}

}  // namespace

Result run(const QString& appName, const QString& orgName, const QString& orgDomain)
{
    const QString previousAppName = QCoreApplication::applicationName();
    QCoreApplication::setOrganizationName(orgName);
    QCoreApplication::setOrganizationDomain(orgDomain);
    QSettings::setDefaultFormat(QSettings::IniFormat);

    const Locations daily = locationsFor(QStringLiteral("%1 Daily").arg(appName));
    const Locations stable = locationsFor(appName);
    QCoreApplication::setApplicationName(previousAppName);

    if (QFileInfo::exists(stable.iniFile) || !QFileInfo::exists(daily.iniFile)) {
        return Result::NothingToDo;  // already migrated, fresh install, or never ran a daily build
    }

    if (!QDir().mkpath(QFileInfo(stable.iniFile).absolutePath()) || !QFile::copy(daily.iniFile, stable.iniFile)) {
        qCWarning(DroneHubSettingsMigrationLog) << "Settings copy failed:" << daily.iniFile << "->" << stable.iniFile;
        QFile::remove(stable.iniFile);  // retry next start instead of booting half-migrated
        return Result::Failed;
    }
    qCInfo(DroneHubSettingsMigrationLog) << "Migrated settings" << daily.iniFile << "->" << stable.iniFile;

    if (QFileInfo(daily.configDir).isDir() && !copyDirRecursively(daily.configDir, stable.configDir)) {
        qCWarning(DroneHubSettingsMigrationLog) << "Parameter cache copy incomplete:" << daily.configDir;
    }

    if (!daily.cacheDir.isEmpty() && !stable.cacheDir.isEmpty() && daily.cacheDir != stable.cacheDir &&
        QFileInfo(daily.cacheDir).isDir() && !QFileInfo::exists(stable.cacheDir)) {
        (void) QDir().mkpath(QFileInfo(stable.cacheDir).absolutePath());
        if (!QDir().rename(daily.cacheDir, stable.cacheDir)) {
            qCWarning(DroneHubSettingsMigrationLog) << "Cache move failed (will be rebuilt):" << daily.cacheDir;
        }
    }

    return Result::Migrated;
}

}  // namespace DroneHub::DailySettingsMigration

// Registration: only inside a stable QGC custom build (the standalone unit tests
// define neither macro and call run() directly).
#if defined(QGC_CUSTOM_BUILD) && !defined(QGC_DAILY_BUILD)
#include "qgc_version.h"

namespace {
void migrateDailySettingsAtStartup()
{
    (void) DroneHub::DailySettingsMigration::run(QStringLiteral(QGC_APP_NAME), QStringLiteral(QGC_ORG_NAME),
                                                 QStringLiteral(QGC_ORG_DOMAIN));
}
}  // namespace

Q_COREAPP_STARTUP_FUNCTION(migrateDailySettingsAtStartup)
#endif
