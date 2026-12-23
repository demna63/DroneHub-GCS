#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QTemporaryDir>
#include <QtNetwork/QLocalSocket>
#include <QtTest/QtTest>

#include "McpProtocol.h"
#include "McpServer.h"

class tst_McpProtocol : public QObject
{
    Q_OBJECT

private:
    /// JSON with single quotes, to keep the messages readable (moc loses the class behind raw strings)
    static QByteArray json(QByteArray text)
    {
        return text.replace('\'', '"');
    }
    static QByteArray toolsJson()
    {
        QFile file(QStringLiteral(DRONEHUB_CLAUDE_TOOLS));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }
    static QJsonObject ask(McpProtocol &protocol, const QByteArray &message, McpProtocol::Call *call = nullptr)
    {
        return QJsonDocument::fromJson(protocol.handle(message, call)).object();
    }
    static McpProtocol make()
    {
        McpProtocol protocol(QStringLiteral("1.2.3"), QStringLiteral("hello"));
        if (!protocol.loadTools(toolsJson()).isEmpty()) {
            qFatal("tools.json is broken");
        }
        protocol.setHandler(QStringLiteral("get_messages"), [](const QJsonObject &arguments) {
            if (arguments.value(QLatin1String("limit")).toInt() < 0) {
                return McpProtocol::Result{ {}, QStringLiteral("bad limit") };
            }
            return McpProtocol::Result{ arguments, QString() };
        });
        return protocol;
    }

private slots:
    void shippedToolsAreComplete()
    {
        McpProtocol protocol{ QString(), QString() };
        QCOMPARE(protocol.loadTools(toolsJson()), QString());
        QVERIFY(protocol.unhandledTools().contains(QStringLiteral("get_vehicle_status")));
        const QJsonArray tools = QJsonDocument::fromJson(toolsJson()).object().value(QLatin1String("tools")).toArray();
        for (const QJsonValue &tool : tools) {
            const QJsonObject annotations = tool.toObject().value(QLatin1String("annotations")).toObject();
            QVERIFY(annotations.contains(QLatin1String("readOnlyHint")));
            // Nothing Claude can call may act on the vehicle by itself
            const QString name = tool.toObject().value(QLatin1String("name")).toString();
            static const QStringList changing = { QStringLiteral("suggest_parameters"), QStringLiteral("withdraw_suggestions"),
                                                   QStringLiteral("draft_mission") };
            QCOMPARE(annotations.value(QLatin1String("readOnlyHint")).toBool(), !changing.contains(name));
        }
    }

    void brokenToolListIsRefused()
    {
        McpProtocol protocol{ QString(), QString() };
        QVERIFY(!protocol.loadTools("{").isEmpty());
        QVERIFY(!protocol.loadTools("{}").isEmpty());
        QVERIFY(!protocol.loadTools(json("{'tools':[{'name':'x'}]}")).isEmpty());
    }

    void initialize_data()
    {
        QTest::addColumn<QByteArray>("wanted");
        QTest::addColumn<QString>("expected");
        QTest::newRow("known") << QByteArray("2024-11-05") << QStringLiteral("2024-11-05");
        QTest::newRow("unknown") << QByteArray("1999-01-01") << QStringLiteral("2025-06-18");
    }
    void initialize()
    {
        QFETCH(QByteArray, wanted);
        QFETCH(QString, expected);
        McpProtocol protocol = make();
        const QJsonObject answer = ask(protocol, json("{'jsonrpc':'2.0','id':1,'method':'initialize','params':{'protocolVersion':'" + wanted + "'}}"));
        const QJsonObject result = answer.value(QLatin1String("result")).toObject();
        QCOMPARE(answer.value(QLatin1String("id")).toInt(), 1);
        QCOMPARE(result.value(QLatin1String("protocolVersion")).toString(), expected);
        QVERIFY(result.value(QLatin1String("capabilities")).toObject().contains(QLatin1String("tools")));
    }

    void onlyHandledToolsAreOffered()
    {
        McpProtocol protocol = make();
        const QJsonArray tools = ask(protocol, json("{'jsonrpc':'2.0','id':'a','method':'tools/list'}"))
                .value(QLatin1String("result")).toObject().value(QLatin1String("tools")).toArray();
        QCOMPARE(tools.count(), 1);
        QVERIFY(!protocol.setHandler(QStringLiteral("arm_vehicle"), [](const QJsonObject &) { return McpProtocol::Result(); }));
    }

    void callAnswersWithText()
    {
        McpProtocol protocol = make();
        McpProtocol::Call call;
        const QJsonObject result = ask(protocol, json("{'jsonrpc':'2.0','id':5,'method':'tools/call','params':{'name':'get_messages','arguments':{'limit':3}}}"), &call)
                .value(QLatin1String("result")).toObject();
        QCOMPARE(result.value(QLatin1String("isError")).toBool(), false);
        QCOMPARE(result.value(QLatin1String("content")).toArray().first().toObject().value(QLatin1String("text")).toString(), QStringLiteral("{\"limit\":3}"));
        QCOMPARE(call.tool, QStringLiteral("get_messages"));
        QVERIFY(call.error.isEmpty());
    }

    void failedCallIsMarked()
    {
        McpProtocol protocol = make();
        McpProtocol::Call call;
        const QJsonObject result = ask(protocol, json("{'jsonrpc':'2.0','id':5,'method':'tools/call','params':{'name':'get_messages','arguments':{'limit':-1}}}"), &call)
                .value(QLatin1String("result")).toObject();
        QCOMPARE(result.value(QLatin1String("isError")).toBool(), true);
        QCOMPARE(call.error, QStringLiteral("bad limit"));
    }

    void errors_data()
    {
        QTest::addColumn<QByteArray>("message");
        QTest::addColumn<int>("code");
        QTest::newRow("no json") << QByteArray("hello") << McpProtocol::kParseError;
        QTest::newRow("array") << QByteArray("[]") << McpProtocol::kInvalidRequest;
        QTest::newRow("no version") << QByteArray(json("{'id':1,'method':'ping'}")) << McpProtocol::kInvalidRequest;
        QTest::newRow("method") << QByteArray(json("{'jsonrpc':'2.0','id':1,'method':'resources/list'}")) << McpProtocol::kMethodNotFound;
        QTest::newRow("tool") << QByteArray(json("{'jsonrpc':'2.0','id':1,'method':'tools/call','params':{'name':'arm'}}")) << McpProtocol::kInvalidParams;
        QTest::newRow("tool without handler") << QByteArray(json("{'jsonrpc':'2.0','id':1,'method':'tools/call','params':{'name':'list_logs'}}")) << McpProtocol::kInvalidParams;
    }
    void errors()
    {
        QFETCH(QByteArray, message);
        QFETCH(int, code);
        McpProtocol protocol = make();
        QCOMPARE(ask(protocol, message).value(QLatin1String("error")).toObject().value(QLatin1String("code")).toInt(), code);
    }

    void notificationsAreNotAnswered()
    {
        McpProtocol protocol = make();
        QVERIFY(protocol.handle(json("{'jsonrpc':'2.0','method':'notifications/initialized'}")).isEmpty());
        // A tool call without an id must not run the tool either
        McpProtocol::Call call;
        QVERIFY(protocol.handle(json("{'jsonrpc':'2.0','method':'tools/call','params':{'name':'get_messages'}}"), &call).isEmpty());
        QVERIFY(call.tool.isEmpty());
    }

    void server()
    {
        QTemporaryDir folder;
#ifdef Q_OS_WIN
        const QString address = QStringLiteral("dronehub-test-%1").arg(QCoreApplication::applicationPid());
#else
        const QString address = folder.filePath(QStringLiteral("s/claude.sock"));
#endif
        const QString log = folder.filePath(QStringLiteral("activity.log"));
        McpProtocol protocol = make();
        McpServer server(&protocol, log, address);
        QVERIFY(!server.listening());

        QLocalSocket client;
        client.connectToServer(address);
        QVERIFY(!client.waitForConnected(200));     // off by default

        server.setEnabled(true);
        QVERIFY2(server.listening(), qPrintable(server.problem()));
        client.connectToServer(address);
        QVERIFY(client.waitForConnected(1000));
        QTRY_COMPARE(server.clientCount(), 1);

        // Two messages in three pieces
        client.write("{\"jsonrpc\":\"2.0\",\"id\":1,\"meth");
        client.flush();
        QTest::qWait(20);
        client.write("od\":\"ping\"}\n{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/call\",");
        client.write("\"params\":{\"name\":\"get_messages\"}}\n");
        QTRY_COMPARE(server.activity().count(), 1);
        QTRY_VERIFY(client.canReadLine());
        QCOMPARE(QJsonDocument::fromJson(client.readLine()).object().value(QLatin1String("id")).toInt(), 1);
        QTRY_VERIFY(client.canReadLine());
        QCOMPARE(QJsonDocument::fromJson(client.readLine()).object().value(QLatin1String("id")).toInt(), 2);

        QFile file(log);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(file.readAll().contains("get_messages\tok"));

        // A second copy of the app leaves the first one alone
        McpServer second(&protocol, QString(), address);
        second.setEnabled(true);
        QVERIFY(!second.listening());
        QVERIFY(!second.problem().isEmpty());
        QVERIFY(server.listening());

        server.setEnabled(false);
        QTRY_COMPARE(client.state(), QLocalSocket::UnconnectedState);
        QCOMPARE(server.clientCount(), 0);
        client.connectToServer(address);
        QVERIFY(!client.waitForConnected(200));
    }

#ifndef Q_OS_WIN
    void socketIsPrivate()
    {
        QTemporaryDir folder;
        const QString address = folder.filePath(QStringLiteral("s/claude.sock"));
        McpProtocol protocol = make();
        McpServer server(&protocol, QString(), address);
        server.setEnabled(true);
        QVERIFY(server.listening());
        const QFileDevice::Permissions others = QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ExeGroup
                                              | QFileDevice::ReadOther | QFileDevice::WriteOther | QFileDevice::ExeOther;
        QVERIFY(!(QFile::permissions(folder.filePath(QStringLiteral("s"))) & others));
        QVERIFY(!(QFile::permissions(address) & others));
    }
#endif
};

QTEST_GUILESS_MAIN(tst_McpProtocol)
#include "tst_McpProtocol.moc"
