#include "PlanDraft.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>

#include "AppSettings.h"
#include "PlanMasterController.h"
#include "SettingsManager.h"
#include "Vehicle.h"

QString PlanDraft::finish() const
{
    switch (_draft.finish()) {
    case MissionDraft::Finish::Return:
        return QStringLiteral("return");
    case MissionDraft::Finish::Land:
        return QStringLiteral("land");
    case MissionDraft::Finish::Hold:
        return QStringLiteral("hold");
    }
    return QString();
}

void PlanDraft::set(const MissionDraft &draft)
{
    _draft = draft;
    _setState(QStringLiteral("waiting for the user"));
}

void PlanDraft::discard()
{
    if (available()) {
        _setState(QStringLiteral("the user discarded it"));
    }
}

QString PlanDraft::open(QObject *planMasterController)
{
    PlanMasterController *const controller = qobject_cast<PlanMasterController*>(planMasterController);
    if (!available() || !controller) {
        return tr("There is no draft to open.");
    }
    if (controller->syncInProgress()) {
        return tr("Plan View is exchanging a plan with the vehicle. Try again when it is done.");
    }

    // Start from the open plan: firmware, vehicle type and speeds are set up there, and fence and rally points stay
    QJsonObject plan = controller->saveToJson().object();
    QJsonObject mission = plan.value(QLatin1String("mission")).toObject();
    const MissionDraft::Position home = _draft.home();
    const QJsonArray oldHome = mission.value(QLatin1String("plannedHomePosition")).toArray();
    const QGeoCoordinate vehicleHome = controller->managerVehicle()->homePosition();
    const double homeAltitude = vehicleHome.isValid() ? vehicleHome.altitude() : oldHome.at(2).toDouble();
    mission.insert(QStringLiteral("plannedHomePosition"), QJsonArray{ home.latitude, home.longitude, qIsFinite(homeAltitude) ? homeAltitude : 0. });
    mission.insert(QStringLiteral("items"), _draft.planItems());
    mission.insert(QStringLiteral("globalPlanAltitudeMode"), 1);
    plan.insert(QStringLiteral("mission"), mission);

    const QString folder = SettingsManager::instance()->appSettings()->missionSavePath();
    static const QRegularExpression forbidden(QStringLiteral("[\\\\/:*?\"<>|.\\x00-\\x1f]"));
    const QString name = QStringLiteral("Claude - ") + _draft.title().replace(forbidden, QStringLiteral("_"));
    const QString ending = QLatin1Char('.') + controller->fileExtension();
    QString path = folder + QLatin1Char('/') + name + ending;
    for (int i = 2; QFileInfo::exists(path); i++) {
        path = QStringLiteral("%1/%2 %3%4").arg(folder, name).arg(i).arg(ending);
    }

    QFile file(path);
    const QByteArray bytes = QJsonDocument(plan).toJson();
    if (folder.isEmpty() || !QDir().mkpath(folder) || !file.open(QIODevice::WriteOnly | QIODevice::NewOnly) || file.write(bytes) != bytes.size()) {
        return tr("The draft could not be saved: %1").arg(file.errorString());
    }
    file.close();

    controller->loadFromFile(path);
    if (QFileInfo(controller->currentPlanFile()) != QFileInfo(path)) {
        // loadFromFile has shown the reason
        (void) file.remove();
        return tr("Plan View could not load the draft.");
    }
    _setState(QStringLiteral("the user opened it in Plan View"));
    return QString();
}

void PlanDraft::_setState(const QString &state)
{
    _state = state;
    emit changed();
}
