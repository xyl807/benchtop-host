#include "ClientWorker.h"
#include <QHostAddress>

#include <QDebug>
#include <QEventLoop>
#include <InstrumentTransport/Transport.h>
#include <QTimer>

namespace benchtop {

void ClientWorker::connectToHost() {
    initializeOnThread();
    m_reconnectAttempts = 0;
    m_reconnectDelayMs = 0;
    startConnectAttempt();
}

void ClientWorker::startConnectAttempt() {
    initializeOnThread();
    if (!m_socket || !m_socket->idle()) {
        return;
    }
    m_lastDisconnectReason.clear();
    setPhase(ConnectionPhase::Connecting);
    const int connectTimeoutMs = ClientConfig::clampConnectTimeoutMs(m_config.connectTimeoutMs);
    qDebug() << "[ClientWorker] connecting"
            << (m_socket == m_dataSocket ? m_config.serial.portName : m_config.host);
    if (m_connectTimer != nullptr) {
        m_connectTimer->start(connectTimeoutMs);
    }
    m_socket->open(m_config.host, m_config.port);
}

void ClientWorker::finishDisconnectFromHost() {
    if (m_socket)
        m_socket->finish();
    if (m_connectTimer != nullptr) {
        m_connectTimer->stop();
    }
    disconnectDataPlane();
    m_controlGranted = false;
    m_sessionId.clear();
    m_activePullTaskId.clear();
    m_taskPullOffsets.clear();
    m_samplingPullOffset = 0;
    if (m_socket != nullptr && !m_socket->idle()) {
        m_socket->close();
    }
    setPhase(ConnectionPhase::Disconnected);
}

void ClientWorker::disconnectFromHost() {
    if (m_sessionReady)
        qInfo() << "[ClientWorker] disconnected by user";
    m_sessionReady = false;
    m_outageReported = false;
    m_lastDisconnectReason = QStringLiteral("manual");
    qDebug() << "[ClientWorker] disconnect requested, reason=manual";
    m_autoReconnect = false;
    if (m_connectTimer != nullptr) {
        m_connectTimer->stop();
    }
    if (m_reconnectTimer != nullptr) {
        m_reconnectTimer->stop();
    }
    if (m_heartbeatTimer != nullptr) {
        m_heartbeatTimer->stop();
    }

    if (!m_sessionId.isEmpty())
        sendFrame(buildRequest(nextRequestId(), "session.logout", {}));
    finishDisconnectFromHost();
}

void ClientWorker::onSocketConnected() {
    if (m_connectTimer != nullptr) {
        m_connectTimer->stop();
    }
    m_heartbeatMisses = 0;
    m_lastDisconnectReason.clear();
    qDebug() << "[ClientWorker] connected" << m_socket->address();
    emit connectedChanged(true);
    setPhase(ConnectionPhase::Authenticating);
    startSessionBootstrap();
}

void ClientWorker::startSessionBootstrap() {
    m_capabilities.clear();
    m_deviceInfo = {};
    sendRequest(nextRequestId(), QStringLiteral("session.login"),
                QJsonObject{{QStringLiteral("role"), QStringLiteral("readonly")},
                            {QStringLiteral("token"), m_config.token}},
                m_config.requestTimeoutMs, false);
}

void ClientWorker::continueSessionBootstrap() {
    sendRequest(nextRequestId(), QStringLiteral("system.getInfo"), {}, m_config.requestTimeoutMs, false);
}

void ClientWorker::finishSessionBootstrap() {
    if (m_outageReported)
        qInfo() << "[ClientWorker] connection restored";
    m_sessionReady = true;
    m_outageReported = false;
    m_reconnectAttempts = 0;
    m_reconnectDelayMs = 0;
    setPhase(m_controlGranted ? ConnectionPhase::Ready : ConnectionPhase::ReadOnly);
    if (!m_subscribedEvents.isEmpty()) {
        subscribeEvents(m_subscribedEvents);
    }
    sendHeartbeat();
    m_heartbeatTimer->start(qMax(500, m_config.heartbeatIntervalMs));
    sendRequest(nextRequestId(), QStringLiteral("instrument.getState"), {}, m_config.requestTimeoutMs,
                false);
    tryConnectDataPlane();
}

bool ClientWorker::hasCapability(const QString &capability) const {
    return m_capabilities.contains(capability);
}

void ClientWorker::reportConnectionLoss() {
    if (m_outageReported || m_lastDisconnectReason == QStringLiteral("manual"))
        return;
    m_outageReported = true;
    if (m_autoReconnect)
        qWarning() << "[ClientWorker] connection lost, retrying";
    else
        qWarning() << "[ClientWorker] connection failed";
}

void ClientWorker::onSocketDisconnected() {
    if (m_sessionReady || m_phase == ConnectionPhase::Connecting || m_phase == ConnectionPhase::Authenticating)
        reportConnectionLoss();
    m_sessionReady = false;
    const QString reason =
        m_lastDisconnectReason.isEmpty() ? QStringLiteral("remote_or_network") : m_lastDisconnectReason;
    qDebug() << "[ClientWorker] socket disconnected, reason=" << reason
               << "heartbeatMisses=" << m_heartbeatMisses
               << "heartbeatMissLimit=" << m_config.heartbeatMissLimit
               << "pendingRequests=" << m_pending.size() << "writeQueueDepth=" << m_writeQueue.size()
               << "autoReconnect=" << m_autoReconnect;
    m_lastDisconnectReason.clear();

    if (m_connectTimer != nullptr) {
        m_connectTimer->stop();
    }
    m_heartbeatTimer->stop();
    stopDataPullTimer();
    deliverTerminal(true);
    m_sessionId.clear();
    m_controlGranted = false;
    m_dataPort = m_config.dataPort;
    m_requestStartedMs.clear();
    m_activePullTaskId.clear();
    m_taskPullOffsets.clear();
    m_finishingTask.clear();
    m_terminalEvent = {};
    m_samplingPullOffset = 0;
    disconnectDataPlane();
    m_writeInFlight = false;
    emit connectedChanged(false);

    for (auto it = m_pending.begin(); it != m_pending.end(); ++it) {
        if (it.value()->timer != nullptr) {
            it.value()->timer->stop();
            it.value()->timer->deleteLater();
        }
        ApiCallResult result;
        result.ok = false;
        result.requestId = it.key();
        result.error =
            makeErrorObject(QStringLiteral("INSTRUMENT_NOT_CONNECTED"),
                            QStringLiteral("connection lost"), true, QStringLiteral("reconnect"));
        emit responseReady(result);
        delete it.value();
    }
    m_pending.clear();
    while (!m_writeQueue.isEmpty()) {
        ApiCallResult r;
        r.requestId = m_writeQueue.dequeue().requestId;
        r.error = makeErrorObject("INSTRUMENT_NOT_CONNECTED", "connection lost", true, "reconnect");
        emit responseReady(r);
    }

    if (m_autoReconnect) {
        setPhase(ConnectionPhase::Reconnecting);
        scheduleReconnect();
    } else {
        setPhase(ConnectionPhase::Disconnected);
    }
}

void ClientWorker::onSocketError() {
    if (m_connectTimer != nullptr) {
        m_connectTimer->stop();
    }
    if (m_phase == ConnectionPhase::Connecting) {
        reportConnectionLoss();
        if (m_autoReconnect) {
            setPhase(ConnectionPhase::Reconnecting);
            scheduleReconnect();
        } else {
            setPhase(ConnectionPhase::Disconnected);
        }
    }
}

void ClientWorker::onConnectTimeout() {
    if (m_phase != ConnectionPhase::Connecting || m_socket == nullptr) {
        return;
    }
    const int connectTimeoutMs = ClientConfig::clampConnectTimeoutMs(m_config.connectTimeoutMs);
    m_lastDisconnectReason = QStringLiteral("connect_timeout");
    qDebug() << "[ClientWorker] connect timeout after" << connectTimeoutMs
               << "ms, host=" << m_config.host << "port=" << m_config.port;
    m_socket->close();
    if (m_phase == ConnectionPhase::Connecting) {
        reportConnectionLoss();
        if (m_autoReconnect) {
            setPhase(ConnectionPhase::Reconnecting);
            scheduleReconnect();
        } else {
            setPhase(ConnectionPhase::Disconnected);
        }
    }
}

void ClientWorker::scheduleReconnect() {
    if (m_config.reconnectMaxAttempts > 0 && m_reconnectAttempts >= m_config.reconnectMaxAttempts) {
        qDebug() << "[ClientWorker] reconnect attempts exhausted"
                   << "attempts=" << m_reconnectAttempts
                   << "maxAttempts=" << m_config.reconnectMaxAttempts;
        setPhase(ConnectionPhase::Disconnected);
        qWarning() << "[ClientWorker] reconnect failed";
        emit reconnectExhausted(m_reconnectAttempts);
        return;
    }

    ++m_reconnectAttempts;
    // A refusal can occur before onSocketConnected() has ever run.
    const int initialDelayMs =
        m_config.reconnectInitialMs > 0 ? m_config.reconnectInitialMs : kDefaultReconnectIntervalMs;
    int delayMs = initialDelayMs;
    if (m_config.reconnectMode.compare(QStringLiteral("fixed"), Qt::CaseInsensitive) != 0) {
        const int maxDelayMs = qMax(initialDelayMs, m_config.reconnectMaxMs);
        delayMs = qBound(initialDelayMs, m_reconnectDelayMs, maxDelayMs);
        m_reconnectDelayMs = delayMs + qMin(delayMs, maxDelayMs - delayMs);
    }
    qDebug() << "[ClientWorker] scheduling reconnect attempt" << m_reconnectAttempts << "/"
            << m_config.reconnectMaxAttempts << "mode=" << m_config.reconnectMode
            << "delayMs=" << delayMs;
    m_reconnectTimer->start(delayMs);
}

void ClientWorker::onReconnectTimeout() {
    if (m_socket->idle()) {
        startConnectAttempt();
    }
}

void ClientWorker::sendHeartbeat() {
    sendRequest(nextRequestId(), QStringLiteral("session.heartbeat"), {}, 3000, false);
    if (m_controlGranted) {
        sendRequest(nextRequestId(), QStringLiteral("control.lease.renew"), {}, 3000, true);
    }
}

void ClientWorker::onHeartbeatTimeout() {
    sendHeartbeat();
    m_heartbeatTimer->start(qMax(500, m_config.heartbeatIntervalMs));
}

} // namespace benchtop
