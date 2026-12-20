#pragma once

#include <QtCore/QString>

/// One-time migration of a DroneHub "Daily" settings space into the stable one.
/// See DailySettingsMigration.cc for the rationale and the exact rules.
namespace DroneHub::DailySettingsMigration {

enum class Result {
    NothingToDo,  ///< stable settings already exist, or there is no daily settings file
    Migrated,     ///< daily settings copied; parameter cache copied; cache dir moved when possible
    Failed,       ///< settings copy failed — no stable file left behind, retried on next start
};

/// Copies the "<appName> Daily" settings space to "<appName>".
///
/// Sets the QCoreApplication organization name/domain, the default QSettings
/// format (IniFormat) and — temporarily — the application name, i.e. exactly what
/// QGCApplication does next, so QSettings/QStandardPaths resolve the same paths.
/// The application name is restored before returning. Requires a QCoreApplication.
Result run(const QString& appName, const QString& orgName, const QString& orgDomain);

}  // namespace DroneHub::DailySettingsMigration
