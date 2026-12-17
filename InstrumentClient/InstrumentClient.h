#pragma once
#include "ClientExport.h"

#include "ClientConfig.h"
#include "ClientWorker.h"
#include "InstrumentProtocol/Protocol.h"

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QThread>
#include <functional>

namespace benchtop {

using Callback = std::function<void(const ApiCallResult &)>;

class BENCHTOP_CLIENT_API InstrumentClient : public QObject {
    Q_OBJECT

  public:
    explicit InstrumentClient(QObject *parent = nullptr);
    ~InstrumentClient() override;

    void configure(const ClientConfig &config);
    void start();
    void stop();

    bool isConnected() const { return m_connected; }
    ConnectionPhase phase() const { return m_phase; }
    QJsonObject lastState() const { return m_lastState; }

    void callAsync(const QString &method, const QJsonObject &params, Callback callback,
                   int timeoutMs = 0);

    void sendCommand(const QString &command, const QJsonObject &args, Callback callback,
                     int timeoutMs = 0);

    void subscribeDefaultEvents();

  signals:
    void connectedChanged(bool connected);
    void phaseChanged(benchtop::ConnectionPhase phase);
    void stateUpdated(const QJsonObject &state);
    void deviceInfoReceived(const QJsonObject &info, bool ok);
    void eventReceived(const QString &eventName, qint64 seq, const QJsonObject &data);
    void traceRecorded(const QString &method, int latencyMs, bool ok, const QString &detail);

  private slots:
    void onWorkerConnectedChanged(bool connected);
    void onWorkerPhaseChanged(ConnectionPhase phase);
    void onWorkerResponseReady(const ApiCallResult &result);
    void onWorkerDeviceInfo(const QJsonObject &info, bool ok);
    void onWorkerEventReceived(const QString &eventName, qint64 seq, const QJsonObject &data);

  private:
    QString nextRequestId();
    void dispatchCallback(const ApiCallResult &result);

    ClientConfig m_config;
    QThread *m_ioThread = nullptr;
    ClientWorker *m_worker = nullptr;
    bool m_connected = false;
    ConnectionPhase m_phase = ConnectionPhase::Disconnected;
    QJsonObject m_lastState;
    qint64 m_requestCounter = 0;
    QHash<QString, Callback> m_callbacks;
};

} // namespace benchtop
