#include "ClientWorker.h"

#include "InstrumentProtocol/FrameCodec.h"

#include <QDateTime>
#include <QJsonArray>
#include <QNetworkProxy>
#include <QTcpSocket>

namespace benchtop {

ClientWorker::ClientWorker(const ClientConfig &config, QObject *parent)
    : QObject(parent), m_config(config), m_autoReconnect(config.autoReconnect),
      m_dataPlaneEnabled(config.dataPlaneEnabled), m_dataPort(config.dataPort) {}

void ClientWorker::initializeOnThread() {
    if (m_initializedOnThread) {
        return;
    }
    m_initializedOnThread = true;

#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    const auto socketErrorSignal = &QAbstractSocket::errorOccurred;
#else
    const auto socketErrorSignal = QOverload<QAbstractSocket::SocketError>::of(&QAbstractSocket::error);
#endif
    m_socket = new QTcpSocket(this);
    m_socket->setProxy(QNetworkProxy::NoProxy);
    connect(m_socket, &QTcpSocket::readyRead, this, &ClientWorker::onReadyRead);
    connect(m_socket, &QTcpSocket::connected, this, &ClientWorker::onSocketConnected);
    connect(m_socket, &QTcpSocket::disconnected, this, &ClientWorker::onSocketDisconnected);
    connect(m_socket, socketErrorSignal, this, &ClientWorker::onSocketError);

    m_connectTimer = new QTimer(this);
    m_connectTimer->setSingleShot(true);
    connect(m_connectTimer, &QTimer::timeout, this, &ClientWorker::onConnectTimeout);

    m_heartbeatTimer = new QTimer(this);
    m_heartbeatTimer->setSingleShot(true);
    connect(m_heartbeatTimer, &QTimer::timeout, this, &ClientWorker::onHeartbeatTimeout);

    m_reconnectTimer = new QTimer(this);
    m_reconnectTimer->setSingleShot(true);
    connect(m_reconnectTimer, &QTimer::timeout, this, &ClientWorker::onReconnectTimeout);

    m_dataSocket = new QTcpSocket(this);
    m_dataSocket->setProxy(QNetworkProxy::NoProxy);
    connect(m_dataSocket, &QTcpSocket::connected, this, &ClientWorker::onDataConnected);
    connect(m_dataSocket, &QTcpSocket::disconnected, this, &ClientWorker::onDataDisconnected);
    connect(m_dataSocket, &QTcpSocket::readyRead, this, &ClientWorker::onDataReadyRead);

    m_drainDeadline = new QTimer(this);
    m_drainDeadline->setSingleShot(true);
    connect(m_drainDeadline, &QTimer::timeout, this, [this] { deliverTerminal(true); });
    m_dataDeadline = new QTimer(this);
    m_dataDeadline->setSingleShot(true);
    connect(m_dataDeadline, &QTimer::timeout, m_dataSocket, &QTcpSocket::abort);
    connect(m_dataSocket, socketErrorSignal, this, [this] {
        if (m_dataSocket->state() == QAbstractSocket::UnconnectedState)
            onDataDisconnected();
    });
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
    if (m_socket->state() != QAbstractSocket::ConnectedState) {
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

void ClientWorker::onReadyRead() {
    m_readBuffer.append(m_socket->readAll());
    const QVector<QJsonObject> frames = FrameCodec::extractAllFrames(&m_readBuffer);
    for (const QJsonObject &frame : frames) {
        if (frame.contains(QStringLiteral("event"))) {
            handleEvent(frame);
        } else {
            handleResponse(frame);
        }
    }
}

void ClientWorker::sendFrame(const QJsonObject &payload) {
    if (m_socket->state() != QAbstractSocket::ConnectedState) {
        return;
    }
    const QByteArray frame = FrameCodec::encode(payload);
    m_socket->write(frame);
    m_socket->flush();
}

void ClientWorker::recordTrace(const QString &method, int latencyMs, bool ok, const QString &detail) {
    emit traceRecorded(method, latencyMs, ok, detail);
}

QString ClientWorker::nextRequestId() { return QStringLiteral("req-%1").arg(++m_requestCounter); }

QString ClientWorker::nextDataRequestId() {
    return QStringLiteral("data-%1").arg(++m_dataRequestCounter);
}

} // namespace benchtop
