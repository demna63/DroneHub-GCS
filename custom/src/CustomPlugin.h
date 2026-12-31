#pragma once

#include <QtCore/QObject>
#include <QtCore/QLoggingCategory>
#include <QtCore/QVariantList>
#include <QtQml/QQmlAbstractUrlInterceptor>

#include <memory>

#include "QGCCorePlugin.h"
#include "QGCOptions.h"
#include "QGCPalette.h"
#include "DhgmSettings.h"
#include "DroneHubCloudSettings.h"
#include "ClaudeSettings.h"

class CustomOptions;
class QQmlApplicationEngine;
class CotForwarder;
class DroneHubCloudForwarder;
class StagedParameters;
class PlanDraft;
class BatteryWatch;
class FenceCheck;
class LinkLossMonitor;
class LostVehicles;
class EngineCommands;
class EngineHost;
class EngineLinks;
class McpProtocol;
class McpServer;
class McpTools;

Q_DECLARE_LOGGING_CATEGORY(CustomPluginLog)

/// DroneHub GCS core plugin (QGC v5.1 API).
///
/// რეგისტრაცია ხდება CMake compile-defs-ით (CUSTOMHEADER/CUSTOMCLASS) —
/// QGC core თვითონ ქმნის singleton-ს instance()-ით.
///
/// პასუხისმგებლობა: branding (logo/app name), DroneHub პალიტრა (paletteOverride),
/// ქართული ფონტი + locale (init), QML override mechanism (createQmlApplicationEngine).
class CustomPlugin : public QGCCorePlugin
{
    Q_OBJECT
public:
    explicit CustomPlugin(QObject* parent = nullptr);
    ~CustomPlugin() override;

    static QGCCorePlugin* instance();

    // QGCCorePlugin overrides
    void                    init()                                                          final;
    void                    cleanup()                                                       final;
    QGCOptions*             options()                                                       final;
    QString                 showAdvancedUIMessage() const                                   final;
    const QmlObjectListModel* customMapItems()                                              final;
    bool                    overrideSettingsGroupVisibility(const QString& name)            final;
    void                    adjustSettingMetaData(const QString& settingsGroup,
                                                  FactMetaData& metaData,
                                                  bool& userVisible)                         final;
    void                    paletteOverride(const QString& colorName,
                                            QGCPalette::PaletteColorInfo_t& colorInfo)       final;
    QQmlApplicationEngine*  createQmlApplicationEngine(QObject* parent)                      final;
    /// Removes the URL interceptor while the engine is still alive (5.1 hook, called from
    /// QGCApplication::shutdown before cleanup()).
    void                    destroyQmlApplicationEngine(QQmlApplicationEngine* qmlEngine)    final;

    /// WMM declination (degrees, east positive) — PX4 world_magnetic_model lookup, same as FC geo_lookup.
    Q_INVOKABLE double magneticDeclination(double latitude, double longitude) const;
    /// Says a short text aloud, when the voice is on in the settings
    Q_INVOKABLE void speak(const QString& text) const;

    /// DHGM forwarding პარამეტრები (Settings → Telemetry).
    Q_PROPERTY(DhgmSettings* dhgmSettings READ dhgmSettings CONSTANT)
    /// dronehub.ge Cloud სინქრონიზაცია (Settings → Telemetry / Cloud).
    /// Why the DHGM plugin gets no data, in words for the pilot; empty when all is well
    Q_PROPERTY(QString dhgmProblem READ dhgmProblem NOTIFY dhgmProblemChanged)
    Q_PROPERTY(DroneHubCloudSettings* droneHubCloudSettings READ droneHubCloudSettings CONSTANT)

    /// Live state of the Cloud forwarder (translated text, never contains the token).
    Q_PROPERTY(QString droneHubCloudStatus READ droneHubCloudStatus NOTIFY droneHubCloudStatusChanged)

    /// Parameter changes waiting for "Write to vehicle" on the setup pages.
    Q_PROPERTY(QObject* stagedParameters READ stagedParameters CONSTANT)

    QObject* stagedParameters() const;

    /// Mission drafted by Claude, waiting for the user (PlanDraft).
    Q_PROPERTY(QObject* planDraft READ planDraft CONSTANT)

    QObject* planDraft() const;

    /// Low battery and percentage that does not fit the voltage, active vehicle (BatteryWatch).
    Q_PROPERTY(QObject* batteryWatch READ batteryWatch CONSTANT)

    QObject* batteryWatch() const;

    /// Whether the active vehicle still has the geofence that the app knows (FenceCheck).
    Q_PROPERTY(QObject* fenceCheck READ fenceCheck CONSTANT)

    QObject* fenceCheck() const;

    /// Message loss of the active vehicle over the last seconds (LinkLossMonitor).
    Q_PROPERTY(QObject* linkLoss READ linkLoss CONSTANT)

    QObject* linkLoss() const;

    /// Last positions of vehicles whose connection closed while they were armed (LostVehicles).
    Q_PROPERTY(QObject* lostVehicles READ lostVehicles CONSTANT)

    QObject* lostVehicles() const;

    /// The engine of DroneHub, running only when it was switched on before the start. Null in a build without it
    EngineHost* engineHost() const { return _engineHost; }
    EngineLinks* engineLinks() const { return _engineLinks; }
    /// For a test, which has an engine of its own: the one of the app runs only once
    void setEngineLinks(EngineLinks* links) { _engineLinks = links; }
    bool createLink(std::shared_ptr<LinkConfiguration>& config, std::shared_ptr<LinkInterface>& link) final;
    bool carriesVehicles(const LinkInterface* link) const final;

    /// The links to the vehicles as the engine sees them (EngineState). Null in a build without it
    Q_PROPERTY(QObject* engineState READ engineState CONSTANT)
    QObject* engineState() const;

    /// Orders to arm, to disarm and to change the mode, given by the engine (EngineCommands). Null in a build without it
    Q_PROPERTY(QObject* engineCommands READ engineCommandsObject CONSTANT)
    QObject* engineCommandsObject() const;
    void setEngineCommands(EngineCommands* commands) { _engineCommands = commands; }        ///< for a test, as setEngineLinks()
    EngineCommands* engineCommands() const { return _engineCommands; }
    bool givesOrders() const final;
    bool orderCommand(Vehicle* vehicle, int command, float param1, float param2, float param3) final;
    bool orderMode(Vehicle* vehicle, uint32_t customMode) final;
    bool orderHold(Vehicle* vehicle) final;
    bool orderTakeoff(Vehicle* vehicle, double height) final;
    bool orderMission(Vehicle* vehicle) final;

    /// What contradicts the geofence and the rally points of this PlanMasterController, for the pilot (PlanSafety).
    Q_INVOKABLE QString planWarning(QObject* planMasterController) const;

    /// Connection to Claude (Application Settings > Claude), see McpServer.
    Q_PROPERTY(ClaudeSettings* claudeSettings READ claudeSettings CONSTANT)
    /// One translated line: off, waiting, connected, or what went wrong
    Q_PROPERTY(QString claudeStatus READ claudeStatus NOTIFY claudeChanged)
    Q_PROPERTY(bool claudeConnected READ claudeConnected NOTIFY claudeChanged)
    /// What Claude asked, newest first: [{ time, tool, error }]
    Q_PROPERTY(QVariantList claudeActivity READ claudeActivity NOTIFY claudeChanged)

    ClaudeSettings* claudeSettings() const { return _claudeSettings; }
    QString claudeStatus() const;
    bool claudeConnected() const;
    QVariantList claudeActivity() const;
    /// Saves the extension for Claude Desktop to the Downloads folder and opens it there.
    /// Returns a translated line for the user.
    Q_INVOKABLE QString installClaudeExtension();

    /// App-wide search: match of one entry, 0 = none (SearchMatch::score).
    Q_INVOKABLE int searchScore(const QString& query, const QString& name, const QString& text) const;
    /// Parameters of the active vehicle that match, best first: [{ fact, score }].
    Q_INVOKABLE QVariantList searchParameters(const QString& query, int limit) const;
    DhgmSettings* dhgmSettings() { return _dhgmSettings; }
    QString dhgmProblem() const;
    DroneHubCloudSettings* droneHubCloudSettings() { return _droneHubCloudSettings; }
    QString droneHubCloudStatus() const;

signals:
    void droneHubCloudStatusChanged();
    void dhgmProblemChanged();
    void claudeChanged();

private:
    void _wireDhgmForwarding();
    void _wireDroneHubCloudForwarding();
    void _startClaudeLink();
    /// Normalizes Settings → MAVLink forwarding "Host name" (a bare port such as "14445"
    /// made QGC send to 0.0.56.93:0 and raise a link-error popup on every packet).
    /// Runs in init(), before LinkManager creates the forwarding link, and on every edit.
    void _sanitizeMavlinkForwardHost();
    /// არეგისტრირებს bundled ქართულ ფონტს. UI locale-ს QGC თავად აყენებს არჩეული ენის მიხედვით
    /// (QGCApplication::setLanguage) — აქ QLocale::setDefault აღარ ხდება.
    void _registerFonts();
    /// TTS-ის ხმა en_US-ზეა pin-ული და ქართული ხმა არცერთ პლატფორმას არ აქვს: ნათარგმნ
    /// გაფრთხილებებს ინგლისურად ვკითხულობთ (SpeechEnglishFallback, qgc_ka.ts-იდან).
    void _installSpeechEnglishFallback();
    /// true, როცა QGC-ის აქტიური UI ენა ქართულია (არჩეული ან System → ka).
    static bool _isGeorgianUi();

    /// Bundled MAVLink action JSON-ების კოპირება save path-ში + default არჩევა.
    void _installDefaultMavlinkActions();

    CustomOptions*                  _options   = nullptr;
    QQmlApplicationEngine*          _qmlEngine = nullptr;
    class CustomOverrideInterceptor* _selector = nullptr;

    /// DHGM ინტეგრაცია — ვეჰიკლების ტელემეტრია → CoT/JSON (DHGM plugin).
    class CotForwarder*             _cotForwarder = nullptr;
    DhgmSettings*                   _dhgmSettings = nullptr;

    StagedParameters*               _stagedParameters = nullptr;
    PlanDraft*                      _planDraft = nullptr;
    BatteryWatch*                   _batteryWatch = nullptr;
    FenceCheck*                     _fenceCheck = nullptr;
    LinkLossMonitor*                _linkLoss = nullptr;
    LostVehicles*                   _lostVehicles = nullptr;
    EngineHost*                     _engineHost = nullptr;
    EngineLinks*                    _engineLinks = nullptr;
    EngineCommands*                 _engineCommands = nullptr;

    std::unique_ptr<McpProtocol>    _mcpProtocol;
    McpServer*                      _mcpServer = nullptr;
    McpTools*                       _mcpTools = nullptr;
    ClaudeSettings*                 _claudeSettings = nullptr;

    /// dronehub.ge Cloud backend forwarding.
    class DroneHubCloudForwarder*   _cloudForwarder = nullptr;
    DroneHubCloudSettings*          _droneHubCloudSettings = nullptr;
};

/*===========================================================================*/

/// გადაამისამართებს core QML resource URL-ებს custom override-ებზე, თუ არსებობს:
///   qrc:/qml/.../FlyView.qml  →  qrc:/Custom/qml/.../FlyView.qml
/// ეს არის QGC-ის sanctioned override mechanism (upstream QML-ს არ ვშლით).
class CustomOverrideInterceptor : public QQmlAbstractUrlInterceptor
{
public:
    CustomOverrideInterceptor();

    QUrl intercept(const QUrl& url, QQmlAbstractUrlInterceptor::DataType type) final;
};
