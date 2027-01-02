#pragma once

// Only for the .cc files of this folder, as EngineParts.h
#include <asio/io_context.hpp>

#include <QtCore/QHash>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <functional>
#include <memory>

#include "Transport.h"

class LinkConfiguration;

/// What the engine opens for a configuration of QGC. The one place that knows the kinds of links: a new kind is a branch here
namespace EngineTransport {

/// False: there is no vehicle at the other end (a log, forwarding to another computer, the mock), so QGC does it as always
bool forVehicles(const LinkConfiguration &config);
/// Why the engine cannot open it yet. Empty: it can
QString refusal(const LinkConfiguration &config);
/// Host names that have to be looked up first: the engine takes only addresses there
QStringList namesToLookUp(const LinkConfiguration &config);

/// Made on the thread of the engine, and with nothing of the configuration, which belongs to the screen
using Maker = std::function<std::unique_ptr<dh::Transport>(asio::io_context &loop)>;
/// Room on the way to the vehicle, in bytes a second. 0: no limit
uint32_t bytesPerSecond(const LinkConfiguration &config);
/// addresses: of namesToLookUp(), as far as they were found
Maker maker(const LinkConfiguration &config, const QHash<QString, QString> &addresses);

}  // namespace EngineTransport
