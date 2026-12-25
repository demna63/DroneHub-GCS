/****************************************************************************
 * DroneHub GCS — reads terrain heights out of an SRTM1 file (.hgt, one square degree).
 * Pure functions, no network: see SrtmTerrain for the download.
 ****************************************************************************/

#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QString>

class QIODevice;

/// A terrain tile of QGC covers 0.01 x 0.01 degrees and is named by its column and row, counted from 180W 90S
namespace SrtmTile {

constexpr int kSamplesPerDegree = 3600;                 ///< one arc second
constexpr int kSamplesPerRow    = kSamplesPerDegree + 1;///< neighbouring files share their edge
constexpr int kTilesPerDegree   = 100;
constexpr int kCellsPerTile     = kSamplesPerDegree / kTilesPerDegree;
constexpr qint64 kFileBytes     = qint64(kSamplesPerRow) * kSamplesPerRow * 2;

/// Name of the file that covers a tile, for example "N41E044"; empty when the tile is not on the globe
QString squareName(int tileX, int tileY);

/// Cuts one tile out of the file, in the binary format of TerrainTile.
/// Empty when the file is damaged or has no height somewhere in the tile.
QByteArray cut(QIODevice &file, int tileX, int tileY);

} // namespace SrtmTile
