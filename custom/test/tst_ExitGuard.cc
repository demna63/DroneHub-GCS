#include "ExitGuard.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>
#include <QtCore/QProcess>
#include <QtCore/QThread>
#include <QtTest/QTest>

#include <cstring>

/// #312: the end of the app waits for the DNS, which nobody can break off. ~QCoreApplication waits, as in QHostInfo
class ExitGuardTest : public QObject
{
    Q_OBJECT

private slots:
    void _ends_data();
    void _ends();
};

namespace {

constexpr int kCode = 7;

/// This program as the app: QHostInfoLookupManager waits in the same way, when the application is destroyed
int asTheApp(int argc, char **argv, int hangsMsecs, bool guarded)
{
    ExitGuard guard(std::chrono::seconds(1));
    QCoreApplication app(argc, argv);
    (void) QObject::connect(&app, &QObject::destroyed, [hangsMsecs]() { QThread::msleep(hangsMsecs); });
    if (guarded) {
        guard.start(kCode);
    }
    (void) std::atexit([]() { (void) std::fputs("whole end\n", stdout); });
    return kCode;
}

}  // namespace

void ExitGuardTest::_ends_data()
{
    QTest::addColumn<QString>("how");
    QTest::addColumn<int>("least");
    QTest::addColumn<int>("most");
    QTest::addColumn<bool>("whole");
    QTest::newRow("it does not hang") << QStringLiteral("quick") << 0 << 900 << true;
    QTest::newRow("it hangs, but not long") << QStringLiteral("short") << 500 << 1900 << true;
    QTest::newRow("it hangs") << QStringLiteral("long") << 1000 << 4000 << false;
    QTest::newRow("it hangs, without the guard") << QStringLiteral("alone") << 6000 << 15000 << true;
}

void ExitGuardTest::_ends()
{
    QFETCH(const QString, how);
    QProcess app;
    QElapsedTimer time;
    time.start();
    app.start(QCoreApplication::applicationFilePath(), {QStringLiteral("as-the-app"), how});
    QVERIFY(app.waitForFinished(20000));
    const qint64 took = time.elapsed();
    QCOMPARE(app.exitStatus(), QProcess::NormalExit);
    QCOMPARE(app.exitCode(), kCode);
    QFETCH(const int, least);
    QFETCH(const int, most);
    QVERIFY2(took >= least && took <= most, qPrintable(QString::number(took)));
    QFETCH(const bool, whole);
    QCOMPARE(app.readAllStandardOutput().contains("whole end"), whole);
    QCOMPARE(app.readAllStandardError().contains("hangs"), !whole);
}

int main(int argc, char **argv)
{
    if (argc == 3 && std::strcmp(argv[1], "as-the-app") == 0) {
        const auto is = [&](const char *how) { return std::strcmp(argv[2], how) == 0; };
        return asTheApp(argc, argv, is("quick") ? 0 : is("short") ? 500 : 6000, !is("alone"));
    }
    QCoreApplication app(argc, argv);
    ExitGuardTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_ExitGuard.moc"
