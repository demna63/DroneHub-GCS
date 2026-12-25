#include "SrtmTile.h"

#include <QtCore/QIODevice>
#include <QtCore/QtEndian>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>

namespace {

constexpr qint16 kNoHeight = std::numeric_limits<qint16>::min();

/// Same layout as TerrainTile::TileInfo_t, which is protected
#pragma pack(push, 1)
struct TileHeader {
    double swLat, swLon, neLat, neLon;
    qint16 minElevation, maxElevation;
    double avgElevation;
    qint16 gridSizeLat, gridSizeLon;
};
#pragma pack(pop)
static_assert(sizeof(TileHeader) == 48);

bool onGlobe(int tileX, int tileY)
{
    return (tileX >= 0) && (tileX < 360 * SrtmTile::kTilesPerDegree)
        && (tileY >= 0) && (tileY < 180 * SrtmTile::kTilesPerDegree);
}

} // namespace

QString SrtmTile::squareName(int tileX, int tileY)
{
    if (!onGlobe(tileX, tileY)) {
        return QString();
    }
    const int lon = tileX / kTilesPerDegree - 180;
    const int lat = tileY / kTilesPerDegree - 90;
    return QStringLiteral("%1%2%3%4")
        .arg(lat < 0 ? QLatin1Char('S') : QLatin1Char('N'))
        .arg(std::abs(lat), 2, 10, QLatin1Char('0'))
        .arg(lon < 0 ? QLatin1Char('W') : QLatin1Char('E'))
        .arg(std::abs(lon), 3, 10, QLatin1Char('0'));
}

QByteArray SrtmTile::cut(QIODevice &file, int tileX, int tileY)
{
    if (!onGlobe(tileX, tileY) || (file.size() != kFileBytes)) {
        return QByteArray();
    }

    // Samples from the south west corner of the square; the file starts in the north west
    const int firstColumn = (tileX % kTilesPerDegree) * kCellsPerTile;
    const int firstRow    = (tileY % kTilesPerDegree) * kCellsPerTile;

    constexpr int kSide = kCellsPerTile + 1;
    std::array<std::array<qint16, kSide>, kSide> samples;
    for (int row = 0; row < kSide; row++) {
        const qint64 rowInFile = kSamplesPerDegree - (firstRow + row);
        constexpr qint64 kRowBytes = kSide * qint64(sizeof(qint16));
        char *const target = reinterpret_cast<char *>(samples[row].data());
        if (!file.seek((rowInFile * kSamplesPerRow + firstColumn) * 2) || (file.read(target, kRowBytes) != kRowBytes)) {
            return QByteArray();
        }
        for (qint16 &sample : samples[row]) {
            sample = qFromBigEndian(sample);
            if (sample == kNoHeight) {
                return QByteArray();
            }
        }
    }

    // One value per cell: the middle of its four corners
    std::array<qint16, kCellsPerTile * kCellsPerTile> cells;
    double sum = 0;
    for (int row = 0; row < kCellsPerTile; row++) {
        for (int column = 0; column < kCellsPerTile; column++) {
            const int corners = samples[row][column] + samples[row][column + 1]
                              + samples[row + 1][column] + samples[row + 1][column + 1];
            const qint16 height = static_cast<qint16>(std::lround(corners / 4.0));
            cells[row * kCellsPerTile + column] = height;
            sum += height;
        }
    }

    // A hair wider than the tile: a coordinate on its very edge must not fall out by rounding
    constexpr double kEdge = 1e-9;
    const auto [lowest, highest] = std::minmax_element(cells.cbegin(), cells.cend());
    TileHeader header{};
    header.swLat = static_cast<double>(tileY) / kTilesPerDegree - 90.0 - kEdge;
    header.swLon = static_cast<double>(tileX) / kTilesPerDegree - 180.0 - kEdge;
    header.neLat = static_cast<double>(tileY + 1) / kTilesPerDegree - 90.0 + kEdge;
    header.neLon = static_cast<double>(tileX + 1) / kTilesPerDegree - 180.0 + kEdge;
    header.minElevation = *lowest;
    header.maxElevation = *highest;
    header.avgElevation = sum / static_cast<double>(cells.size());
    header.gridSizeLat = kCellsPerTile;
    header.gridSizeLon = kCellsPerTile;

    QByteArray tile(static_cast<qsizetype>(sizeof(header) + sizeof(cells)), Qt::Uninitialized);
    std::memcpy(tile.data(), &header, sizeof(header));
    std::memcpy(tile.data() + sizeof(header), cells.data(), sizeof(cells));
    return tile;
}
