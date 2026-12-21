#include "ClientWorker.h"

#include <QDebug>

#include <QDateTime>
#include <QJsonArray>

#include <InstrumentTransport/Transport.h>

namespace benchtop {

ClientWorker::ClientWorker(const ClientConfig &config, QObject *parent)
    : QObject(parent), m_config(config), m_autoReconnect(config.autoReconnect),
      m_dataPlaneEnabled(config.dataPlaneEnabled), m_dataPort(config.dataPort) {}

void ClientWorker::initializeOnThread() {
    if (m_initializedOnThread) {
        return;
    }
    m_initializedOnThread = true;

    const bool serial = m_config.transport == TransportType::Serial;
    m_socket = serial ? Transport::serial(this, m_config.serial) : Transport::tcp(this);
    if (!m_socket) {
        qWarning() << "[ClientWorker] serial transport disabled in this build";
        return;
    }
    m_socket->received = [this](const QJsonObject &msg, bool data) {
        if (data)
            handleDataResponse(msg);
        else if (msg.contains("event"))
            handleEvent(msg);
        else
            handleResponse(msg);
    };
    m_socket->opened = [this] { onSocketConnected(); };
    m_socket->closed = [this] { onSocketDisconnected(); };
    m_socket->failed = [this](const QString &why) {
        qWarning() << "[ClientWorker]" << why;
        onSocketError();
    };
    m_connectTimer = new QTimer(this);
    m_connectTimer->setSingleShot(true);
    connect(m_connectTimer, &QTimer::timeout, this, &ClientWorker::onConnectTimeout);

    m_heartbeatTimer = new QTimer(this);
    m_heartbeatTimer->setSingleShot(true);
    connect(m_heartbeatTimer, &QTimer::timeout, this, &ClientWorker::onHeartbeatTimeout);

    m_reconnectTimer = new QTimer(this);
    m_reconnectTimer->setSingleShot(true);
    connect(m_reconnectTimer, &QTimer::timeout, this, &ClientWorker::onReconnectTimeout);

    if (serial)
        m_dataSocket = m_socket;
    else {
        m_dataSocket = Transport::tcp(this, nullptr, true);
        m_dataSocket->opened = [this] { onDataConnected(); };
        m_dataSocket->closed = [this] { onDataDisconnected(); };
        m_dataSocket->received = [this](const QJsonObject &msg, bool) {
            if (!msg.contains("event"))
                handleDataResponse(msg);
        };
        m_dataSocket->failed = [this](const QString &) {
            if (m_dataSocket->idle())
                onDataDisconnected();
        };
    }
    m_drainDeadline = new QTimer(this);
    m_drainDeadline->setSingleShot(true);
    connect(m_drainDeadline, &QTimer::timeout, this, [this] { deliverTerminal(true); });
    m_dataDeadline = new QTimer(this);
    m_dataDeadline->setSingleShot(true);
    connect(m_dataDeadline, &QTimer::timeout, this, [this] { m_dataSocket->close(); });
    m_dataPullTimer = new QTimer(this);
    m_dataPullTimer->setInterval(m_config.dataPullIntervalMs > 0 ? m_config.dataPullIntervalMs
                                                                 : kDefaultDataPullIntervalMs);
    connect(m_dataPullTimer, &QTimer::timeout, this, &ClientWorker::onDataPullTimeout);
}

void ClientWorker::setConfig(const ClientConfig &config) {
    m_config = config;
    m_autoReconnect = config.autoReconnect;
    m_dataPlaneEnabled = config.dataPlaneEnabled;
    m_dataPort = config.dataPort;
    if (m_heartbeatTimer != nullptr && m_heartbeatTimer->isActive()) {
        m_heartbeatTimer->start(qMax(500, m_config.heartbeatIntervalMs));
    }
    if (m_dataPullTimer != nullptr) {
        m_dataPullTimer->setInterval(m_config.dataPullIntervalMs > 0 ? m_config.dataPullIntervalMs
                                                                     : kDefaultDataPullIntervalMs);
    }
}

void ClientWorker::setAutoReconnectEnabled(bool enabled) { m_autoReconnect = enabled; }

void ClientWorker::sendRequest(const QString &requestId, const QString &method,
                               const QJsonObject &params, int timeoutMs, bool isWrite) {
    initializeOnThread();
    if (!m_socket || !m_socket->connected()) {
        ApiCallResult result;
        result.requestId = requestId;
        result.error = makeErrorObject("INSTRUMENT_NOT_CONNECTED", "socket closed", true, "reconnect");
        emit responseReady(result);
        return;
    }
    QueuedWrite item;
    item.requestId = requestId;
    item.method = method;
    item.params = params;
    item.timeoutMs = timeoutMs > 0 ? timeoutMs : m_config.requestTimeoutMs;
    item.isWrite = isWrite;
    // Keep business requests FIFO on both transports. Serial control frames
    // take priority over data pulls at the frame boundary.
    if ((m_socket == m_dataSocket && (method == "session.heartbeat" || method == "control.lease.renew")) ||
        (method == "session.heartbeat" && m_pending.size() == 1 &&
         m_pending.constBegin().value()->method == "control.acquire"))
        m_writeQueue.prepend(item);
    else
        m_writeQueue.enqueue(item);
    pumpWriteQueue();
}

void ClientWorker::subscribeEvents(const QStringList &events) {
    m_subscribedEvents = events;
    if (m_phase != ConnectionPhase::Ready && m_phase != ConnectionPhase::ReadOnly) {
        return;
    }
    QStringList controlEvents = events;
    if (m_dataPlaneEnabled) {
        QStringList filtered;
        for (const QString &event : events) {
            if (!isDataPlaneEvent(event.trimmed())) {
                filtered.append(event);
            }
        }
        controlEvents = filtered;
    }
    if (controlEvents.isEmpty()) {
        return;
    }
    sendRequest(nextRequestId(), QStringLiteral("event.subscribe"),
                QJsonObject{{QStringLiteral("events"), QJsonArray::fromStringList(controlEvents)}},
                m_config.requestTimeoutMs, false);
}

void ClientWorker::setPhase(ConnectionPhase phase) {
    if (m_phase == phase) {
        return;
    }
    m_phase = phase;
    emit phaseChanged(phase);
}

void ClientWorker::applyRemoteControlRevoked(const QString &reason) {
    Q_UNUSED(reason);
    if (!m_controlGranted && m_phase == ConnectionPhase::ReadOnly) {
        return;
    }
    m_controlGranted = false;
    if (m_phase == ConnectionPhase::Ready || m_phase == ConnectionPhase::Degraded) {
        setPhase(ConnectionPhase::ReadOnly);
    }
}

bool ClientWorker::sendFrame(QJsonObject payload, bool data) {
    auto socket = data ? m_dataSocket : m_socket;
    if (!socket || !socket->connected())
        return false;
    if (m_socket == m_dataSocket && !m_sessionId.isEmpty())
        payload.insert("sessionId", m_sessionId);
    return socket->send(payload, data);
}

void ClientWorker::recordTrace(const QString &method, int latencyMs, bool ok, const QString &detail) {
    emit traceRecorded(method, latencyMs, ok, detail);
}

QString ClientWorker::nextRequestId() { return QStringLiteral("req-%1").arg(++m_requestCounter); }

QString ClientWorker::nextDataRequestId() {
    return QStringLiteral("data-%1").arg(++m_dataRequestCounter);
}

} // namespace benchtop
