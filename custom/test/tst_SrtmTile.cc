// DroneHub GCS — tests of SrtmTile (no QGC dependency)
#include <QtCore/QBuffer>
#include <QtCore/QtEndian>
#include <QtTest/QtTest>

#include <cstring>

#include "SrtmTile.h"

namespace {

/// A file where every sample says where it lies: height = row from the south + column / 100 steps
QByteArray makeFile(qint16 (*height)(int row, int column))
{
    QByteArray bytes(SrtmTile::kFileBytes, Qt::Uninitialized);
    qint16 *out = reinterpret_cast<qint16 *>(bytes.data());
    for (int row = SrtmTile::kSamplesPerDegree; row >= 0; row--) {
        for (int column = 0; column < SrtmTile::kSamplesPerRow; column++) {
            *out++ = qToBigEndian(height(row, column));
        }
    }
    return bytes;
}

template<typename T> T at(const QByteArray &tile, int offset)
{
    T value;
    std::memcpy(&value, tile.constData() + offset, sizeof(T));
    return value;
}

} // namespace

class tst_SrtmTile : public QObject
{
    Q_OBJECT

private slots:
    void names_data()
    {
        QTest::addColumn<int>("x");
        QTest::addColumn<int>("y");
        QTest::addColumn<QString>("name");
        QTest::newRow("Tbilisi")   << 22482 << 13171 << "N41E044";
        QTest::newRow("Rio")       << 13680 << 6709  << "S23W044";
        QTest::newRow("zero")      << 18000 << 9000  << "N00E000";
        QTest::newRow("below")     << 17999 << 8999  << "S01W001";
        QTest::newRow("off west")  << -1    << 9000  << "";
        QTest::newRow("off north") << 18000 << 18000 << "";
    }
    void names()
    {
        QFETCH(int, x);
        QFETCH(int, y);
        QTEST(SrtmTile::squareName(x, y), "name");
    }

    void cutsTheRightPlace()
    {
        QByteArray bytes = makeFile([](int row, int column) { return qint16(row / 2 * 2 + (column >= 1800 ? 5000 : 0)); });
        QBuffer file(&bytes);
        QVERIFY(file.open(QIODevice::ReadOnly));

        // 41.71..41.72 N, 44.82..44.83 E: rows 2556..2592, columns 2952..2988
        const QByteArray tile = SrtmTile::cut(file, 22482, 13171);
        QCOMPARE(tile.size(), 48 + 36 * 36 * 2);
        QVERIFY(qAbs(at<double>(tile, 0) - 41.71) < 1e-8);
        QVERIFY(qAbs(at<double>(tile, 8) - 44.82) < 1e-8);
        QVERIFY(qAbs(at<double>(tile, 16) - 41.72) < 1e-8);
        QVERIFY(qAbs(at<double>(tile, 24) - 44.83) < 1e-8);
        QCOMPARE(at<qint16>(tile, 44), qint16(36));
        QCOMPARE(at<qint16>(tile, 46), qint16(36));
        QCOMPARE(at<qint16>(tile, 48), qint16(7556));                        // south west cell
        QCOMPARE(at<qint16>(tile, 48 + 35 * 36 * 2), qint16(7591));          // north west cell
        QCOMPARE(at<qint16>(tile, 32), qint16(7556));
        QCOMPARE(at<qint16>(tile, 34), qint16(7591));

        // The first and the last tile of the square use its shared edges
        QVERIFY(!SrtmTile::cut(file, 22400, 13100).isEmpty());
        QVERIFY(!SrtmTile::cut(file, 22499, 13199).isEmpty());
    }

    void refusesHolesAndDamage()
    {
        QByteArray bytes = makeFile([](int row, int column) { return qint16(row == 2560 && column == 2960 ? -32768 : 400); });
        QBuffer file(&bytes);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(SrtmTile::cut(file, 22482, 13171).isEmpty());
        QVERIFY(!SrtmTile::cut(file, 22483, 13171).isEmpty());

        QByteArray half = bytes.left(bytes.size() / 2);
        QBuffer damaged(&half);
        QVERIFY(damaged.open(QIODevice::ReadOnly));
        QVERIFY(SrtmTile::cut(damaged, 22483, 13171).isEmpty());
    }
};

QTEST_GUILESS_MAIN(tst_SrtmTile)
#include "tst_SrtmTile.moc"
