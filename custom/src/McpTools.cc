#include "McpTools.h"

#include <algorithm>
#include <cmath>

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QRegularExpression>
#include <QtPositioning/QGeoCoordinate>

#include "AppSettings.h"
#include "Fact.h"
#include "FactGroup.h"
#include "HealthAndArmingCheckReport.h"
#include "LinkLossMonitor.h"
#include "MissionCommandTree.h"
#include "MissionItem.h"
#include "MissionManager.h"
#include "MultiVehicleManager.h"
#include "ParameterManager.h"
#include "QmlObjectListModel.h"
#include "SearchMatch.h"
#include "PlanDraft.h"
#include "SettingsManager.h"
#include "StagedParameters.h"
#include "Vehicle.h"
#include "VehicleLinkManager.h"

namespace {
const QStringList kSeverities = {
    QStringLiteral("emergency"), QStringLiteral("alert"), QStringLiteral("critical"), QStringLiteral("error"),
    QStringLiteral("warning"), QStringLiteral("notice"), QStringLiteral("info"), QStringLiteral("debug"),
};

Vehicle *activeVehicle()
{
    return MultiVehicleManager::instance()->activeVehicle();
}

int boundedInt(const QJsonObject &arguments, const char *name, int fallback, int max)
{
    return std::clamp(arguments.value(QLatin1String(name)).toInt(fallback), 1, max);
}

QJsonValue position(const QGeoCoordinate &coordinate)
{
    if (!coordinate.isValid()) {
        return QJsonValue::Null;
    }
    QJsonObject object{ { QStringLiteral("latitude"), coordinate.latitude() }, { QStringLiteral("longitude"), coordinate.longitude() } };
    if (!std::isnan(coordinate.altitude())) {
        object.insert(QStringLiteral("altitude_amsl_m"), coordinate.altitude());
    }
    return object;
}

/// PX4 describes problems in HTML (links to parameters, line breaks)
QString plainText(QString html)
{
    static const QRegularExpression tag(QStringLiteral("<[^>]*>"));
    return html.replace(tag, QString()).simplified();
}

QJsonValue number(double value)
{
    return std::isfinite(value) ? QJsonValue(value) : QJsonValue(QJsonValue::Null);
}
}

McpTools::McpTools(StagedParameters *staged, PlanDraft *planDraft, const LinkLossMonitor *linkLoss, QObject *parent)
    : QObject(parent)
    , _staged(staged)
    , _planDraft(planDraft)
    , _linkLoss(linkLoss)
{
}

void McpTools::init(McpProtocol &protocol)
{
    protocol.setHandler(QStringLiteral("get_vehicle_status"), [this](const QJsonObject &a) { return _status(a); });
    protocol.setHandler(QStringLiteral("get_parameters"), [this](const QJsonObject &a) { return _parameters(a); });
    protocol.setHandler(QStringLiteral("get_telemetry"), [this](const QJsonObject &a) { return _telemetry(a); });
    protocol.setHandler(QStringLiteral("get_messages"), [this](const QJsonObject &a) { return _messagesOf(a); });
    protocol.setHandler(QStringLiteral("get_mission"), [this](const QJsonObject &a) { return _mission(a); });
    protocol.setHandler(QStringLiteral("list_logs"), [this](const QJsonObject &a) { return _logs(a); });
    protocol.setHandler(QStringLiteral("suggest_parameters"), [this](const QJsonObject &a) { return _suggest(a); });
    protocol.setHandler(QStringLiteral("get_suggestions"), [this](const QJsonObject &a) { return _suggestions(a); });
    protocol.setHandler(QStringLiteral("withdraw_suggestions"), [this](const QJsonObject &a) { return _withdraw(a); });
    protocol.setHandler(QStringLiteral("draft_mission"), [this](const QJsonObject &a) { return _draftMission(a); });

    MultiVehicleManager *const manager = MultiVehicleManager::instance();
    connect(manager, &MultiVehicleManager::vehicleAdded, this, &McpTools::_watch);
    for (int i = 0; i < manager->vehicles()->count(); i++) {
        _watch(manager->vehicles()->value<Vehicle*>(i));
    }
}

void McpTools::_watch(Vehicle *vehicle)
{
    if (!vehicle) {
        return;
    }
    connect(vehicle, &Vehicle::textMessageReceived, this,
            [this](int sysid, int, int severity, const QString &text, const QString &description) {
        _messages.append({ sysid, severity, QDateTime::currentDateTime().toString(Qt::ISODate), text, description });
        if (_messages.count() > kMaxMessages) {
            _messages.removeFirst();
        }
    });
}

McpTools::Result McpTools::_noVehicle()
{
    return { {}, QStringLiteral("No vehicle is connected to DroneHub GCS. Ask the user to connect one.") };
}

QJsonValue McpTools::_value(const Fact *fact)
{
    return _value(fact, fact->cookedValue());
}

QString McpTools::_choice(const Fact *fact)
{
    const QVariantList values = fact->enumValues();
    for (qsizetype i = 0; i < values.count(); i++) {
        if (values.at(i).toDouble() == fact->rawValue().toDouble()) {
            return fact->enumStrings().value(i);
        }
    }
    return QString();
}

QJsonValue McpTools::_value(const Fact *fact, const QVariant &value)
{
    if (fact->typeIsBool()) {
        return value.toBool();
    }
    bool isNumber = false;
    const double real = value.toDouble(&isNumber);
    if (!fact->typeIsString() && isNumber) {
        if (!std::isfinite(real)) {
            return QJsonValue::Null;
        }
        // 0.15 is stored as a float: 0.15000000596. Seven digits are all it has.
        return fact->type() == FactMetaData::valueTypeFloat ? QString::number(real, 'g', 7).toDouble() : real;
    }
    return value.toString();
}

QJsonObject McpTools::_parameter(const Fact *fact, bool details)
{
    QJsonObject object{
        { QStringLiteral("name"), fact->name() },
        { QStringLiteral("value"), _value(fact) },
        { QStringLiteral("description"), fact->shortDescription() },
    };
    if (!fact->cookedUnits().isEmpty()) {
        object.insert(QStringLiteral("units"), fact->cookedUnits());
    }
    const bool choices = !fact->enumStrings().isEmpty();
    const bool flags = !fact->bitmaskStrings().isEmpty();
    if (choices || flags) {
        object.insert(QStringLiteral("value_text"), flags ? fact->selectedBitmaskStrings().join(QStringLiteral(", ")) : _choice(fact));
    }
    if (fact->defaultValueAvailable()) {
        object.insert(QStringLiteral("default"), _value(fact, fact->cookedDefaultValue()));
        object.insert(QStringLiteral("is_default"), fact->valueEqualsDefault());
    }
    if (!details) {
        return object;
    }
    object.insert(QStringLiteral("group"), fact->group());
    if (!fact->longDescription().isEmpty() && fact->longDescription() != fact->shortDescription()) {
        object.insert(QStringLiteral("details"), fact->longDescription());
    }
    if (!fact->minIsDefaultForType()) {
        object.insert(QStringLiteral("min"), _value(fact, fact->cookedMin()));
    }
    if (!fact->maxIsDefaultForType()) {
        object.insert(QStringLiteral("max"), _value(fact, fact->cookedMax()));
    }
    const QStringList strings = flags ? fact->bitmaskStrings() : fact->enumStrings();
    const QVariantList values = flags ? fact->bitmaskValues() : fact->enumValues();
    if (choices || flags) {
        QJsonArray options;
        for (qsizetype i = 0; i < std::min(strings.count(), values.count()); i++) {
            options.append(QJsonObject{ { QStringLiteral("value"), values.at(i).toDouble() }, { QStringLiteral("text"), strings.at(i) } });
        }
        object.insert(flags ? QStringLiteral("flags") : QStringLiteral("options"), options);
    }
    if (fact->vehicleRebootRequired()) {
        object.insert(QStringLiteral("needs_reboot"), true);
    }
    if (fact->readOnly()) {
        object.insert(QStringLiteral("read_only"), true);
    }
    return object;
}

QJsonObject McpTools::_facts(const FactGroup *group)
{
    QJsonObject object;
    const QStringList names = group->factNames();
    for (const QString &name : names) {
        const Fact *const fact = group->getFact(name);
        if (!fact) {
            continue;
        }
        const QJsonValue value = _value(fact);
        const QString units = fact->cookedUnits();
        const QString choice = _choice(fact);
        const bool named = !choice.isEmpty();
        if (value.isNull()) {
            continue;   // never reported by this vehicle
        }
        if (units.isEmpty() && !named) {
            object.insert(name, value);
        } else {
            object.insert(name, QJsonObject{ { QStringLiteral("value"), value },
                                             { named ? QStringLiteral("text") : QStringLiteral("units"), named ? choice : units } });
        }
    }
    return object;
}

McpTools::Result McpTools::_status(const QJsonObject &) const
{
    MultiVehicleManager *const manager = MultiVehicleManager::instance();
    Vehicle *const vehicle = activeVehicle();
    if (!vehicle) {
        return { QJsonObject{ { QStringLiteral("connected"), false } }, QString() };
    }

    QJsonObject object{
        { QStringLiteral("connected"), true },
        { QStringLiteral("vehicle_id"), vehicle->id() },
        { QStringLiteral("connected_vehicles"), manager->vehicles()->count() },
        { QStringLiteral("firmware"), vehicle->firmwareTypeString() },
        { QStringLiteral("type"), vehicle->vehicleTypeString() },
        { QStringLiteral("link_lost"), vehicle->vehicleLinkManager()->communicationLost() },
        { QStringLiteral("armed"), vehicle->armed() },
        { QStringLiteral("flying"), vehicle->flying() },
        { QStringLiteral("flight_mode"), vehicle->flightMode() },
        { QStringLiteral("position"), position(vehicle->coordinate()) },
        { QStringLiteral("home"), position(vehicle->homePosition()) },
        { QStringLiteral("link_loss_percent"), number(_linkLoss->lossPercent()) },
    };
    const QJsonObject parameters = parametersState(vehicle->parameterManager());
    for (auto one = parameters.begin(); one != parameters.end(); ++one) {
        object.insert(one.key(), one.value());
    }
    if (vehicle->firmwareMajorVersion() >= 0) {
        object.insert(QStringLiteral("firmware_version"), QStringLiteral("%1.%2.%3").arg(vehicle->firmwareMajorVersion())
                                                              .arg(vehicle->firmwareMinorVersion()).arg(vehicle->firmwarePatchVersion()));
    }

    static const QStringList flightFacts = {
        QStringLiteral("altitudeRelative"), QStringLiteral("groundSpeed"), QStringLiteral("climbRate"), QStringLiteral("heading"),
        QStringLiteral("roll"), QStringLiteral("pitch"), QStringLiteral("throttlePct"), QStringLiteral("distanceToHome"), QStringLiteral("flightTime"),
    };
    QJsonObject flight;
    const QJsonObject all = _facts(vehicle->vehicleFactGroup());
    for (const QString &name : flightFacts) {
        if (all.contains(name)) {
            flight.insert(name, all.value(name));
        }
    }
    object.insert(QStringLiteral("flight"), flight);
    object.insert(QStringLiteral("gps"), _facts(vehicle->gpsFactGroup()));

    QJsonArray batteries;
    for (int i = 0; i < vehicle->batteries()->count(); i++) {
        if (const FactGroup *const battery = vehicle->batteries()->value<FactGroup*>(i)) {
            batteries.append(_facts(battery));
        }
    }
    object.insert(QStringLiteral("batteries"), batteries);

    QJsonObject arming;
    HealthAndArmingCheckReport *const report = vehicle->healthAndArmingCheckReport();
    if (report->supported()) {
        arming.insert(QStringLiteral("can_arm"), report->canArm());
        arming.insert(QStringLiteral("can_take_off"), report->canTakeoff());
        arming.insert(QStringLiteral("can_start_mission"), report->canStartMission());
        QJsonArray problems;
        for (int i = 0; i < report->problemsForCurrentMode()->count(); i++) {
            const auto *const problem = report->problemsForCurrentMode()->value<HealthAndArmingCheckProblem*>(i);
            problems.append(QJsonObject{ { QStringLiteral("severity"), problem->severity() },
                                         { QStringLiteral("message"), plainText(problem->message()) },
                                         { QStringLiteral("description"), plainText(problem->description()) } });
        }
        arming.insert(QStringLiteral("problems"), problems);
    } else {
        // ArduPilot: a flag, and PreArm texts in get_messages
        if (vehicle->readyToFlyAvailable()) {
            arming.insert(QStringLiteral("ready_to_fly"), vehicle->readyToFly());
        }
        if (!vehicle->prearmError().isEmpty()) {
            arming.insert(QStringLiteral("last_prearm_message"), vehicle->prearmError());
        }
    }
    object.insert(QStringLiteral("arming"), arming);

    QJsonObject sensors;
    if (const QObject *const info = vehicle->sysStatusSensorInfo()) {
        const QStringList names = info->property("sensorNames").toStringList();
        const QStringList states = info->property("sensorStatus").toStringList();
        for (qsizetype i = 0; i < std::min(names.count(), states.count()); i++) {
            sensors.insert(names.at(i), states.at(i));
        }
    }
    object.insert(QStringLiteral("sensors"), sensors);
    return { object, QString() };
}

QJsonObject McpTools::parametersState(const ParameterManager *manager)
{
    QJsonObject state{
        { QStringLiteral("parameters_loaded"), manager->parametersReady() },
        { QStringLiteral("parameters_current"), manager->parametersCurrent() && !manager->missingParameters() },
    };
    if (const QString warning = manager->loadWarning(); !warning.isEmpty()) {
        state.insert(QStringLiteral("parameters_warning"), warning);
    }
    return state;
}

McpTools::Result McpTools::_parameters(const QJsonObject &arguments) const
{
    Vehicle *const vehicle = activeVehicle();
    if (!vehicle) {
        return _noVehicle();
    }
    ParameterManager *const manager = vehicle->parameterManager();
    if (!manager->parametersReady()) {
        return { {}, QStringLiteral("The parameters are still being loaded from the vehicle. Try again in a few seconds.") };
    }

    const QStringList all = manager->parameterNames(ParameterManager::defaultComponentId);
    const QJsonArray wanted = arguments.value(QLatin1String("names")).toArray();
    if (!wanted.isEmpty()) {
        QJsonArray found;
        QJsonArray missing;
        for (const QJsonValue &entry : wanted) {
            const QString name = entry.toString().trimmed().toUpper();
            if (all.contains(name)) {
                found.append(_parameter(manager->getParameter(ParameterManager::defaultComponentId, name), true));
            } else {
                missing.append(name);
            }
            if (found.count() >= 100) {
                break;
            }
        }
        QJsonObject answer = parametersState(manager);
        answer.insert(QStringLiteral("parameters"), found);
        answer.insert(QStringLiteral("not_on_this_vehicle"), missing);
        return { answer, QString() };
    }

    const QString search = arguments.value(QLatin1String("search")).toString().trimmed();
    const QString prefix = arguments.value(QLatin1String("prefix")).toString().trimmed().toUpper();
    const bool changedOnly = arguments.value(QLatin1String("changed_only")).toBool(false);
    if (search.isEmpty() && prefix.isEmpty() && !changedOnly) {
        return { {}, QStringLiteral("Give names, search, prefix or changed_only. This vehicle has %1 parameters.").arg(all.count()) };
    }
    const int limit = boundedInt(arguments, "limit", 40, 200);
    const auto query = DroneHub::SearchMatch::parse(search);

    struct Hit { int score; const Fact *fact; };
    QList<Hit> hits;
    for (const QString &name : all) {
        if (!prefix.isEmpty() && !name.startsWith(prefix)) {
            continue;
        }
        const Fact *const fact = manager->getParameter(ParameterManager::defaultComponentId, name);
        if (changedOnly && (!fact->defaultValueAvailable() || fact->valueEqualsDefault())) {
            continue;
        }
        const int score = search.isEmpty() ? 1 : DroneHub::SearchMatch::score(query, name, fact->shortDescription());
        if (score > 0) {
            hits.append({ score, fact });
        }
    }
    std::stable_sort(hits.begin(), hits.end(), [](const Hit &a, const Hit &b) { return a.score > b.score; });

    QJsonArray list;
    for (qsizetype i = 0; i < std::min<qsizetype>(hits.count(), limit); i++) {
        list.append(_parameter(hits.at(i).fact, false));
    }
    QJsonObject answer = parametersState(manager);
    answer.insert(QStringLiteral("parameters"), list);
    answer.insert(QStringLiteral("matches"), hits.count());
    return { answer, QString() };
}

McpTools::Result McpTools::_telemetry(const QJsonObject &arguments) const
{
    Vehicle *const vehicle = activeVehicle();
    if (!vehicle) {
        return _noVehicle();
    }
    const QString name = arguments.value(QLatin1String("group")).toString().trimmed();
    const QStringList groups = vehicle->factGroupNames();
    if (name.isEmpty()) {
        QJsonArray names;
        for (const QString &group : groups) {
            if (vehicle->getFactGroup(group)->telemetryAvailable()) {
                names.append(group);
            }
        }
        return { QJsonObject{ { QStringLiteral("groups"), names } }, QString() };
    }
    if (!groups.contains(name)) {
        return { {}, QStringLiteral("No telemetry group \"%1\". Call without a group to list them.").arg(name) };
    }
    const FactGroup *const group = vehicle->getFactGroup(name);
    return { QJsonObject{ { QStringLiteral("group"), name },
                          { QStringLiteral("received"), group->telemetryAvailable() },
                          { QStringLiteral("values"), _facts(group) } }, QString() };
}

McpTools::Result McpTools::_messagesOf(const QJsonObject &arguments) const
{
    const Vehicle *const vehicle = activeVehicle();
    if (!vehicle) {
        return _noVehicle();
    }
    const int limit = boundedInt(arguments, "limit", 50, kMaxMessages);
    const qsizetype asked = kSeverities.indexOf(arguments.value(QLatin1String("min_severity")).toString().toLower());
    const qsizetype lowest = asked < 0 ? kSeverities.count() - 1 : asked;

    QJsonArray list;
    for (auto message = _messages.crbegin(); message != _messages.crend() && list.count() < limit; ++message) {
        if (message->vehicle != vehicle->id() || message->severity > lowest) {
            continue;
        }
        QJsonObject object{
            { QStringLiteral("time"), message->time },
            { QStringLiteral("severity"), kSeverities.value(message->severity, QStringLiteral("unknown")) },
            { QStringLiteral("text"), message->text },
        };
        if (!message->description.isEmpty()) {
            object.insert(QStringLiteral("description"), plainText(message->description));
        }
        list.append(object);
    }
    return { QJsonObject{ { QStringLiteral("messages_newest_first"), list } }, QString() };
}

McpTools::Result McpTools::_mission(const QJsonObject &) const
{
    Vehicle *const vehicle = activeVehicle();
    if (!vehicle) {
        return _noVehicle();
    }
    MissionManager *const manager = vehicle->missionManager();
    QJsonArray items;
    const QList<MissionItem*> &mission = manager->missionItems();
    for (const MissionItem *item : mission) {
        QJsonObject object{
            { QStringLiteral("sequence"), item->sequenceNumber() },
            { QStringLiteral("command"), MissionCommandTree::instance()->rawName(item->command()) },
            { QStringLiteral("frame"), static_cast<int>(item->frame()) },
            { QStringLiteral("params"), QJsonArray{ number(item->param1()), number(item->param2()), number(item->param3()), number(item->param4()) } },
        };
        if (item->param5() != 0. || item->param6() != 0.) {
            object.insert(QStringLiteral("latitude"), number(item->param5()));
            object.insert(QStringLiteral("longitude"), number(item->param6()));
        }
        object.insert(QStringLiteral("altitude_m"), number(item->param7()));
        items.append(object);
    }
    return { QJsonObject{ { QStringLiteral("items_on_vehicle"), items },
                          { QStringLiteral("current_sequence"), manager->currentIndex() } }, QString() };
}

McpTools::Result McpTools::_logs(const QJsonObject &arguments) const
{
    const int limit = boundedInt(arguments, "limit", 30, 200);
    AppSettings *const settings = SettingsManager::instance()->appSettings();
    static const QStringList kinds = { QStringLiteral("*.tlog"), QStringLiteral("*.ulg"), QStringLiteral("*.bin"), QStringLiteral("*.log") };

    QFileInfoList files;
    const QStringList folders = { settings->telemetrySavePath(), settings->logSavePath() };
    for (const QString &folder : folders) {
        if (!folder.isEmpty()) {
            files += QDir(folder).entryInfoList(kinds, QDir::Files | QDir::Readable);
        }
    }
    std::sort(files.begin(), files.end(), [](const QFileInfo &a, const QFileInfo &b) { return a.lastModified() > b.lastModified(); });

    QJsonArray list;
    for (qsizetype i = 0; i < std::min<qsizetype>(files.count(), limit); i++) {
        list.append(QJsonObject{ { QStringLiteral("path"), files.at(i).absoluteFilePath() },
                                 { QStringLiteral("size_bytes"), files.at(i).size() },
                                 { QStringLiteral("modified"), files.at(i).lastModified().toString(Qt::ISODate) } });
    }
    return { QJsonObject{ { QStringLiteral("logs_newest_first"), list }, { QStringLiteral("total"), files.count() } }, QString() };
}

McpTools::Result McpTools::_suggest(const QJsonObject &arguments)
{
    Vehicle *const vehicle = activeVehicle();
    if (!vehicle) {
        return _noVehicle();
    }
    ParameterManager *const manager = vehicle->parameterManager();
    if (!manager->parametersReady()) {
        return { {}, QStringLiteral("The parameters are still being loaded from the vehicle. Try again in a few seconds.") };
    }
    const QJsonArray changes = arguments.value(QLatin1String("changes")).toArray();
    const QString reason = arguments.value(QLatin1String("reason")).toString().simplified();
    if (changes.isEmpty() || changes.count() > kMaxSuggestions) {
        return { {}, QStringLiteral("Give 1 to %1 changes.").arg(kMaxSuggestions) };
    }
    if (reason.isEmpty() || reason.length() > kMaxReason) {
        return { {}, QStringLiteral("Give a reason of at most %1 characters: the user reads it before deciding.").arg(kMaxReason) };
    }

    const QStringList names = manager->parameterNames(ParameterManager::defaultComponentId);
    QJsonArray accepted;
    QJsonArray refused;
    for (const QJsonValue &entry : changes) {
        const QJsonObject change = entry.toObject();
        const QString name = change.value(QLatin1String("name")).toString().trimmed().toUpper();
        Fact *const fact = names.contains(name) ? manager->getParameter(ParameterManager::defaultComponentId, name) : nullptr;
        const QString problem = _staged->suggest(fact, change.value(QLatin1String("value")).toVariant());
        if (problem.isEmpty()) {
            accepted.append(name);
        } else {
            refused.append(QJsonObject{ { QStringLiteral("name"), name }, { QStringLiteral("why"), problem } });
        }
    }
    if (!accepted.isEmpty()) {
        _staged->setSuggestionReason(reason);
    }
    QString note = QStringLiteral("Nothing is written yet. The user sees the list in DroneHub GCS and decides there.");
    if (!manager->parametersCurrent()) {
        note += QStringLiteral(" The parameters of the app may be old: read them again before you rely on them.");
    }
    if (vehicle->armed()) {
        note += QStringLiteral(" The vehicle is armed: the app writes parameters only after it is disarmed.");
    }
    return { QJsonObject{ { QStringLiteral("waiting_for_the_user"), accepted }, { QStringLiteral("refused"), refused },
                          { QStringLiteral("note"), note } }, QString() };
}

McpTools::Result McpTools::_suggestions(const QJsonObject &) const
{
    QJsonArray list;
    const QVariantList changes = _staged->changes();
    for (const QVariant &entry : changes) {
        const QVariantMap change = entry.toMap();
        list.append(QJsonObject{
            { QStringLiteral("name"), change.value(QStringLiteral("name")).toString() },
            { QStringLiteral("in_vehicle"), change.value(QStringLiteral("from")).toString() },
            { QStringLiteral("suggested"), change.value(QStringLiteral("to")).toString() },
            { QStringLiteral("by"), change.value(QStringLiteral("suggested")).toBool() ? QStringLiteral("Claude") : QStringLiteral("user") },
            { QStringLiteral("problem"), change.value(QStringLiteral("error")).toString() },
        });
    }
    return { QJsonObject{ { QStringLiteral("not_written_yet"), list },
                          { QStringLiteral("writing_now"), _staged->writing() },
                          { QStringLiteral("last_result"), _staged->message() },
                          { QStringLiteral("restart_needed"), _staged->rebootRequired() },
                          { QStringLiteral("mission_draft"), _planDraft->state() } }, QString() };
}

McpTools::Result McpTools::_withdraw(const QJsonObject &arguments)
{
    QStringList names;
    const QJsonArray wanted = arguments.value(QLatin1String("names")).toArray();
    for (const QJsonValue &name : wanted) {
        names.append(name.toString().trimmed().toUpper());
    }
    return { QJsonObject{ { QStringLiteral("withdrawn"), QJsonArray::fromStringList(_staged->withdrawSuggestions(names)) } }, QString() };
}

McpTools::Result McpTools::_draftMission(const QJsonObject &arguments)
{
    Vehicle *const vehicle = activeVehicle();
    std::optional<MissionDraft::Position> home;
    if (vehicle) {
        if (!vehicle->multiRotor()) {
            return { {}, QStringLiteral("Only multirotor missions can be drafted. Plan this vehicle's mission in Plan View.") };
        }
        const QGeoCoordinate position = vehicle->homePosition().isValid() ? vehicle->homePosition() : vehicle->coordinate();
        if (position.isValid()) {
            home = MissionDraft::Position{ position.latitude(), position.longitude() };
        }
    }

    MissionDraft draft;
    const QString problem = draft.parse(arguments, home);
    if (!problem.isEmpty()) {
        return { {}, problem };
    }
    _planDraft->set(draft);

    QString note = QStringLiteral("The draft waits in DroneHub GCS: the user opens it in Plan View, checks it and uploads it. "
                                  "Terrain, obstacles, airspace and battery were not checked; tell the user.");
    if (!home) {
        note += QStringLiteral(" No vehicle position is known, so the first waypoint counts as home.");
    }
    return { QJsonObject{ { QStringLiteral("waypoints"), draft.waypointCount() },
                          { QStringLiteral("route_m"), std::round(draft.distance()) },
                          { QStringLiteral("farthest_from_home_m"), std::round(draft.farthest()) },
                          { QStringLiteral("highest_above_home_m"), draft.highest() },
                          { QStringLiteral("note"), note } }, QString() };
}
