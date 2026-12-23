#pragma once

#include <functional>

#include <QtCore/QByteArray>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QString>
#include <QtCore/QStringList>

/// Model Context Protocol, server side, tools only: one JSON-RPC message in, one answer out.
///
/// No QGC and no socket in here, so it is covered by custom/test. The tool list (names, descriptions,
/// input schemas) comes from res/claude/tools.json, which the Claude Desktop extension ships too; the
/// app only attaches a handler to each name. A tool without a handler is not offered.
class McpProtocol
{
public:
    struct Result {
        QJsonObject content;    ///< Answer of the tool, sent as JSON text
        QString     error;      ///< Not empty: the call failed, and Claude reads this text
    };
    using Handler = std::function<Result(const QJsonObject &arguments)>;

    /// What handle() did, for the activity log
    struct Call {
        QString tool;           ///< Empty when the message was not a tool call
        QString error;
    };

    McpProtocol(const QString &serverVersion, const QString &instructions);

    /// Reads the tool list. Returns an error text, empty on success.
    QString loadTools(const QByteArray &json);
    /// False when the list has no tool with this name
    bool setHandler(const QString &tool, Handler handler);
    /// Tools of the list that nobody handles yet
    QStringList unhandledTools() const;

    /// Returns the answer without a line end, or nothing for a notification.
    QByteArray handle(const QByteArray &message, Call *call = nullptr);

    static constexpr int kParseError = -32700;
    static constexpr int kInvalidRequest = -32600;
    static constexpr int kMethodNotFound = -32601;
    static constexpr int kInvalidParams = -32602;

private:
    QJsonObject _initialize(const QJsonObject &params) const;
    QJsonObject _listTools() const;
    static QByteArray _answer(const QJsonValue &id, const QJsonObject &result);
    static QByteArray _error(const QJsonValue &id, int code, const QString &text);

    QString                     _version;
    QString                     _instructions;
    QJsonArray                  _tools;
    QHash<QString, Handler>     _handlers;
};
