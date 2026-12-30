#pragma once
#include "ClientExport.h"

#include "ClientConfig.h"
#include "InstrumentProtocol/Protocol.h"

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QQueue>
#include <QTimer>
#include <functional>

namespace benchtop {
class Transport;

struct ApiCallResult {
    bool ok = false;
    QString requestId;
    QJsonObject result;
    QJsonObject error;
};

using ApiResultCallback = std::function<void(const ApiCallResult &)>;

class BENCHTOP_CLIENT_API ClientWorker : public QObject {
    Q_OBJECT

  public:
    explicit ClientWorker(const ClientConfig &config, QObject *parent = nullptr);

    void setConfig(const ClientConfig &config);

  public slots:
    void initializeOnThread();
    void connectToHost();
    void disconnectFromHost();
    void sendRequest(const QString &requestId, const QString &method, const QJsonObject &params,
                     int timeoutMs, bool isWrite);
    void subscribeEvents(const QStringList &events);
    void setAutoReconnectEnabled(bool enabled);

  signals:
    void connectedChanged(bool connected);
    void phaseChanged(benchtop::ConnectionPhase phase);
    void responseReady(const benchtop::ApiCallResult &result);
    // 登录引导里的 system.getInfo。ok 为 false 时 info 为空。
    void deviceInfoReceived(const QJsonObject &info, bool ok);
    void eventReceived(const QString &eventName, qint64 seq, const QJsonObject &data);
    void traceRecorded(const QString &method, int latencyMs, bool ok, const QString &detail);
    void reconnectExhausted(int attempts);

  private slots:
    void onSocketConnected();
    void onSocketDisconnected();
    void onSocketError();
    void onConnectTimeout();
    void onHeartbeatTimeout();
    void onReconnectTimeout();
    void pumpWriteQueue();
    void onDataConnected();
    void onDataDisconnected();
    void onDataPullTimeout();

  private:
    struct PendingRequest {
        QString requestId;
        QString method;
        QJsonObject params;
        int timeoutMs = 0;
        bool isWrite = false;
        int attempts = 0;
        QTimer *timer = nullptr;
    };

    struct QueuedWrite {
        QString requestId;
        QString method;
        QJsonObject params;
        int timeoutMs = 0;
        bool isWrite = false;
    };

    void setPhase(ConnectionPhase phase);
    void applyRemoteControlRevoked(const QString &reason);
    bool sendFrame(QJsonObject payload, bool data = false);
    void handleResponse(const QJsonObject &payload);
    void handleEvent(const QJsonObject &payload);
    void completePending(const QString &requestId, const ApiCallResult &result);
    void startConnectAttempt();
    void scheduleReconnect();
    void startSessionBootstrap();
    void continueSessionBootstrap();
    void finishSessionBootstrap();
    void sendHeartbeat();
    void recordTrace(const QString &method, int latencyMs, bool ok, const QString &detail);
    QString nextRequestId();
    QString nextDataRequestId();
    bool hasCapability(const QString &capability) const;
    void finishDisconnectFromHost();
    void resolveDataPlaneFromDeviceInfo();
    void tryConnectDataPlane();
    void disconnectDataPlane();
    void sendDataRequest(const QString &method, const QJsonObject &params);
    void handleDataResponse(const QJsonObject &payload);
    void processPulledItems(const QJsonObject &pullResult, bool taskScoped);
    void startDataPullTimer();
    void stopDataPullTimer();
    void trackTaskForDataPull(const QString &taskId);
    void clearActivePullTask(const QString &taskId);
    bool isDataPlaneEvent(const QString &name) const {
        return name == m_config.streams.task || name == m_config.streams.sample;
    }
    void deliverTerminal(bool incomplete);
    QTimer *m_drainDeadline = nullptr;
    QString m_pullTaskId;
    QString m_finishingTask;
    QJsonObject m_terminalEvent;
    bool m_finalPull = false;
    QTimer *m_dataDeadline = nullptr;

    ClientConfig m_config;
    Transport *m_socket = nullptr;
    Transport *m_dataSocket = nullptr;
    ConnectionPhase m_phase = ConnectionPhase::Disconnected;
    bool m_autoReconnect = true;
    bool m_writeInFlight = false;
    int m_heartbeatMisses = 0;
    int m_reconnectDelayMs = 0;
    int m_reconnectAttempts = 0;
    qint64 m_requestCounter = 0;
    qint64 m_dataRequestCounter = 0;
    QString m_sessionId;
    bool m_controlGranted = false;

    QString m_activePullTaskId;
    QString m_lastDisconnectReason;
    // One outage can include many failed TCP attempts and partial handshakes.
    bool m_sessionReady = false;
    bool m_outageReported = false;
    void reportConnectionLoss();
    QStringList m_subscribedEvents;
    QStringList m_capabilities;
    QJsonObject m_deviceInfo;

    bool m_initializedOnThread = false;
    bool m_dataPlaneEnabled = false;
    quint16 m_dataPort = kDefaultDataPort;
    bool m_dataAttached = false;
    bool m_dataRequestInFlight = false;
    QString m_pendingDataRequestId;
    QString m_pendingDataMethod;
    int m_samplingPullOffset = 0;
    QHash<QString, int> m_taskPullOffsets;

    QTimer *m_connectTimer = nullptr;
    QTimer *m_heartbeatTimer = nullptr;
    QTimer *m_reconnectTimer = nullptr;
    QTimer *m_dataPullTimer = nullptr;
    QHash<QString, PendingRequest *> m_pending;
    QQueue<QueuedWrite> m_writeQueue;
    QHash<QString, qint64> m_requestStartedMs;
};

} // namespace benchtop

Q_DECLARE_METATYPE(benchtop::ApiCallResult)
