#pragma once

#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QObject>

#include "McpProtocol.h"

class Fact;
class FactGroup;
class ParameterManager;
class LinkLossMonitor;
class PlanDraft;
class StagedParameters;
class Vehicle;

/// What Claude can ask the app (res/claude/tools.json).
///
/// Nothing here sends a command, writes a parameter or asks the vehicle for data; the answers come from
/// what the app already holds. Suggested parameter values go to StagedParameters, where only the user
/// can write them to the vehicle; a drafted mission waits in PlanDraft until the user opens it. Text from the vehicle (status messages) is passed on as data.
class McpTools : public QObject
{
    Q_OBJECT
public:
    McpTools(StagedParameters *staged, PlanDraft *planDraft, const LinkLossMonitor *linkLoss, QObject *parent = nullptr);

    /// Attaches a handler to every tool. Call once, after QGC has created the vehicle list.
    void init(McpProtocol &protocol);

    /// Whether the parameters of the app are surely those of the vehicle, and why not
    static QJsonObject parametersState(const ParameterManager *manager);

private:
    using Result = McpProtocol::Result;

    Result _status(const QJsonObject &arguments) const;
    Result _parameters(const QJsonObject &arguments) const;
    Result _telemetry(const QJsonObject &arguments) const;
    Result _messagesOf(const QJsonObject &arguments) const;
    Result _mission(const QJsonObject &arguments) const;
    Result _logs(const QJsonObject &arguments) const;
    Result _suggest(const QJsonObject &arguments);
    Result _suggestions(const QJsonObject &arguments) const;
    Result _withdraw(const QJsonObject &arguments);
    Result _draftMission(const QJsonObject &arguments);

    void _watch(Vehicle *vehicle);

    static Result _noVehicle();
    static QJsonValue _value(const Fact *fact);
    /// A value of this fact (default, limit, current) as a number, a bool or text
    static QJsonValue _value(const Fact *fact, const QVariant &cookedValue);
    /// Name of the current choice; empty when the fact has no list, or the value is not in it
    static QString _choice(const Fact *fact);
    static QJsonObject _parameter(const Fact *fact, bool details);
    static QJsonObject _facts(const FactGroup *group);

    struct Message {
        int     vehicle;
        int     severity;
        QString time;
        QString text;
        QString description;
    };
    QList<Message> _messages;   ///< Oldest first, of all vehicles
    StagedParameters *_staged;
    PlanDraft *_planDraft;
    const LinkLossMonitor *_linkLoss;

    static constexpr int kMaxMessages = 300;
    static constexpr int kMaxSuggestions = 20;
    static constexpr int kMaxReason = 300;
};
