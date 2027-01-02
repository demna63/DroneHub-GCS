#pragma once

#include <QtCore/QString>
#include <QtCore/QStringList>

#include <cstdint>

/// How much ExpressLRS carries to the vehicle. Its receiver tells only the autopilot, so the user says which packet rate the radio is
/// set to (Lua script, "Packet Rate"), and the engine gives it no more than that (dh::Paced)
namespace ElrsRates {

/// As the Lua script of the radio calls them, the slowest first
QStringList names();
/// To the vehicle. 0: this is no such rate, and the link has no limit
uint32_t bytesPerSecond(const QString &name);

}  // namespace ElrsRates
