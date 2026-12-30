#pragma once

#include <QtCore/QHash>
#include <QtCore/QObject>
#include <QtCore/QSet>

#include "EngineUnsent.h"
#include "LinkConfiguration.h"
#include "LinkInterface.h"

#include <functional>

class EngineHost;
class EngineLink;

/// The links of the app that the engine has open. While the engine was switched on at the start, every link to a vehicle is one
/// of these or none: never one of QGC, not even after an error of the engine.
///
/// It has to live longer than the thread of the EngineHost
class EngineLinks : public QObject
{
    Q_OBJECT

public:
    explicit EngineLinks(EngineHost &host, QObject *parent = nullptr);
    ~EngineLinks() override;

    /// False: not for the engine, QGC makes it. True: `link` is it; null: it may not be opened, and the user has been told why
    bool create(SharedLinkConfigurationPtr &config, SharedLinkInterfacePtr &link);
    /// Whether vehicles may be heard and written to on it. From any thread
    bool carriesVehicles(const LinkInterface &link) const;

private:
    friend class EngineLink;

    quint64 _add(EngineLink *link);
    void _remove(quint64 ticket) { (void) _links.remove(ticket); }
    /// From any thread: does it on this one, if the link is still there
    void _tell(quint64 ticket, std::function<void(EngineLink &)> what);
    void _watchSigning();
    void _hostChanged();

    /// Whether the engine has the links of this run of the app. A link that is opened before the engine starts is one of it too
    bool _isOn() const;

    EngineHost &_host;
    const bool _switchedOn;             ///< at the start. Who changes the setting in a flight must not cut the vehicle off
    EngineUnsentTexts _unsent;
    QHash<quint64, EngineLink *> _links;
    quint64 _lastTicket = 0;
    QSet<QString> _refused;             ///< names of what is tried again and again: said once
    QSet<int> _signed;                  ///< vehicles that sign
    bool _watching = false;
};
