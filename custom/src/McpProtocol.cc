#include "McpProtocol.h"

#include <QtCore/QJsonDocument>
#include <QtCore/QJsonParseError>

namespace {
/// Newest first. A client that asks for another version gets the newest one and decides itself.
const QStringList kVersions = {
    QStringLiteral("2025-06-18"),
    QStringLiteral("2025-03-26"),
    QStringLiteral("2024-11-05"),
};
}

McpProtocol::McpProtocol(const QString &serverVersion, const QString &instructions)
    : _version(serverVersion)
    , _instructions(instructions)
{
}

QString McpProtocol::loadTools(const QByteArray &json)
{
    QJsonParseError parse;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parse);
    if (parse.error != QJsonParseError::NoError) {
        return parse.errorString();
    }
    const QJsonArray tools = document.object().value(QLatin1String("tools")).toArray();
    if (tools.isEmpty()) {
        return QStringLiteral("no tools");
    }
    for (const QJsonValue &tool : tools) {
        const QJsonObject object = tool.toObject();
        if (object.value(QLatin1String("name")).toString().isEmpty()
                || object.value(QLatin1String("description")).toString().isEmpty()
                || object.value(QLatin1String("inputSchema")).toObject().value(QLatin1String("type")).toString() != QLatin1String("object")) {
            return QStringLiteral("incomplete tool \"%1\"").arg(object.value(QLatin1String("name")).toString());
        }
    }
    _tools = tools;
    return QString();
}

bool McpProtocol::setHandler(const QString &tool, Handler handler)
{
    for (const QJsonValue &entry : std::as_const(_tools)) {
        if (entry.toObject().value(QLatin1String("name")).toString() == tool) {
            _handlers.insert(tool, std::move(handler));
            return true;
        }
    }
    return false;
}

QStringList McpProtocol::unhandledTools() const
{
    QStringList names;
    for (const QJsonValue &entry : _tools) {
        const QString name = entry.toObject().value(QLatin1String("name")).toString();
        if (!_handlers.contains(name)) {
            names.append(name);
        }
    }
    return names;
}

QByteArray McpProtocol::handle(const QByteArray &message, Call *call)
{
    QJsonParseError parse;
    const QJsonDocument document = QJsonDocument::fromJson(message, &parse);
    if (parse.error != QJsonParseError::NoError) {
        return _error(QJsonValue::Null, kParseError, parse.errorString());
    }
    const QJsonObject request = document.object();
    const QJsonValue id = request.value(QLatin1String("id"));
    const QString method = request.value(QLatin1String("method")).toString();
    if (!document.isObject() || request.value(QLatin1String("jsonrpc")).toString() != QLatin1String("2.0") || method.isEmpty()) {
        return _error(id.isUndefined() ? QJsonValue(QJsonValue::Null) : id, kInvalidRequest, QStringLiteral("Not a JSON-RPC 2.0 request"));
    }
    if (id.isUndefined()) {
        return QByteArray();    // notification: never answered, whatever it is
    }

    const QJsonObject params = request.value(QLatin1String("params")).toObject();
    if (method == QLatin1String("initialize")) {
        return _answer(id, _initialize(params));
    }
    if (method == QLatin1String("ping")) {
        return _answer(id, QJsonObject());
    }
    if (method == QLatin1String("tools/list")) {
        return _answer(id, _listTools());
    }
    if (method != QLatin1String("tools/call")) {
        return _error(id, kMethodNotFound, QStringLiteral("Unknown method: %1").arg(method));
    }

    const QString tool = params.value(QLatin1String("name")).toString();
    const auto handler = _handlers.constFind(tool);
    if (handler == _handlers.constEnd()) {
        return _error(id, kInvalidParams, QStringLiteral("Unknown tool: %1").arg(tool));
    }
    const Result result = handler.value()(params.value(QLatin1String("arguments")).toObject());
    if (call) {
        call->tool = tool;
        call->error = result.error;
    }
    const bool failed = !result.error.isEmpty();
    const QString text = failed ? result.error : QString::fromUtf8(QJsonDocument(result.content).toJson(QJsonDocument::Compact));
    return _answer(id, QJsonObject{
        { QStringLiteral("content"), QJsonArray{ QJsonObject{ { QStringLiteral("type"), QStringLiteral("text") },
                                                              { QStringLiteral("text"), text } } } },
        { QStringLiteral("isError"), failed },
    });
}

QJsonObject McpProtocol::_initialize(const QJsonObject &params) const
{
    const QString wanted = params.value(QLatin1String("protocolVersion")).toString();
    return QJsonObject{
        { QStringLiteral("protocolVersion"), kVersions.contains(wanted) ? wanted : kVersions.first() },
        { QStringLiteral("capabilities"), QJsonObject{ { QStringLiteral("tools"), QJsonObject() } } },
        { QStringLiteral("serverInfo"), QJsonObject{ { QStringLiteral("name"), QStringLiteral("dronehub-gcs") },
                                                     { QStringLiteral("title"), QStringLiteral("DroneHub GCS") },
                                                     { QStringLiteral("version"), _version } } },
        { QStringLiteral("instructions"), _instructions },
    };
}

QJsonObject McpProtocol::_listTools() const
{
    QJsonArray offered;
    for (const QJsonValue &tool : _tools) {
        if (_handlers.contains(tool.toObject().value(QLatin1String("name")).toString())) {
            offered.append(tool);
        }
    }
    return QJsonObject{ { QStringLiteral("tools"), offered } };
}

QByteArray McpProtocol::_answer(const QJsonValue &id, const QJsonObject &result)
{
    return QJsonDocument(QJsonObject{ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                                      { QStringLiteral("id"), id },
                                      { QStringLiteral("result"), result } }).toJson(QJsonDocument::Compact);
}

QByteArray McpProtocol::_error(const QJsonValue &id, int code, const QString &text)
{
    return QJsonDocument(QJsonObject{ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                                      { QStringLiteral("id"), id },
                                      { QStringLiteral("error"), QJsonObject{ { QStringLiteral("code"), code },
                                                                              { QStringLiteral("message"), text } } } }).toJson(QJsonDocument::Compact);
}
