#include "ClientWorker.h"

#include "InstrumentProtocol/FrameCodec.h"

#include <QDebug>
#include <QHostAddress>
#include <QJsonArray>
#include <QTcpSocket>
#include <QTimer>

namespace benchtop {

void ClientWorker::resolveDataPlaneFromDeviceInfo() {
    const QJsonObject transport = m_deviceInfo.value(QStringLiteral("transport")).toObject();
    const QJsonObject dataPlane = transport.value(QStringLiteral("dataPlane")).toObject();
    if (dataPlane.contains(QStringLiteral("port"))) {
        m_dataPort = static_cast<quint16>(dataPlane.value(QStringLiteral("port")).toInt(m_dataPort));
        m_dataPlaneEnabled = m_config.dataPlaneEnabled;
    } else if (hasCapability(QStringLiteral("core.dataPlane"))) {
        m_dataPlaneEnabled = m_config.dataPlaneEnabled;
    }
}

void ClientWorker::tryConnectDataPlane() {
    if (!m_dataPlaneEnabled || m_sessionId.isEmpty() || m_dataSocket == nullptr) {
        return;
    }
    if (m_dataSocket->state() != QAbstractSocket::UnconnectedState) {
        return;
    }
    qInfo() << "[ClientWorker] connecting data plane to" << m_config.host << "port" << m_dataPort;
    m_dataSocket->connectToHost(m_config.host, m_dataPort);
}

void ClientWorker::disconnectDataPlane() {
    stopDataPullTimer();
    m_dataAttached = false;
    m_dataRequestInFlight = false;
    m_pendingDataRequestId.clear();
    m_pendingDataMethod.clear();
    m_dataReadBuffer.clear();
    if (m_dataSocket != nullptr && m_dataSocket->state() != QAbstractSocket::UnconnectedState) {
        m_dataSocket->disconnectFromHost();
    }
}

void ClientWorker::onDataConnected() {
    qInfo() << "[ClientWorker] data plane connected, peer=" << m_dataSocket->peerAddress().toString()
            << "port=" << m_dataSocket->peerPort();
    sendDataRequest(QStringLiteral("stream.attach"),
                    QJsonObject{{QStringLiteral("sessionId"), m_sessionId}});
}

void ClientWorker::onDataDisconnected() {
    qWarning() << "[ClientWorker] data plane disconnected";
    m_dataDeadline->stop();
    m_dataRequestInFlight = false;
    m_dataReadBuffer.clear();
    m_pendingDataRequestId.clear();
    m_pendingDataMethod.clear();
    m_dataAttached = false;
    stopDataPullTimer();
    if (m_socket != nullptr && m_socket->state() == QAbstractSocket::ConnectedState &&
        !m_sessionId.isEmpty() && m_dataPlaneEnabled) {
        QTimer::singleShot(m_config.reconnectInitialMs, this, &ClientWorker::tryConnectDataPlane);
    }
}

void ClientWorker::onDataReadyRead() {
    m_dataReadBuffer.append(m_dataSocket->readAll());
    const QVector<QJsonObject> frames = FrameCodec::extractAllFrames(&m_dataReadBuffer);
    for (const QJsonObject &frame : frames) {
        if (!frame.contains(QStringLiteral("event"))) {
            handleDataResponse(frame);
        }
    }
}

void ClientWorker::sendDataRequest(const QString &method, const QJsonObject &params) {
    if (m_dataSocket == nullptr || m_dataSocket->state() != QAbstractSocket::ConnectedState ||
        m_dataRequestInFlight) {
        return;
    }
    const QString requestId = nextDataRequestId();
    m_pendingDataRequestId = requestId;
    m_pendingDataMethod = method;
    m_dataRequestInFlight = true;
    m_pullTaskId = params.value("taskId").toString();
    m_dataDeadline->start(m_config.requestTimeoutMs);
    m_finalPull = !m_finishingTask.isEmpty() && params.value("taskId").toString() == m_finishingTask;
    const QByteArray frame = FrameCodec::encode(buildRequest(requestId, method, params));
    m_dataSocket->write(frame);
    m_dataSocket->flush();
}

void ClientWorker::handleDataResponse(const QJsonObject &payload) {
    const QString requestId = payload.value(QStringLiteral("id")).toString();
    if (!m_pendingDataRequestId.isEmpty() && requestId != m_pendingDataRequestId) {
        return;
    }

    if (!m_dataRequestInFlight)
        return;
    m_dataDeadline->stop();
    const bool ok = payload.value(QStringLiteral("ok")).toBool(false);
    const QString method = m_pendingDataMethod;
    m_dataRequestInFlight = false;
    m_pendingDataRequestId.clear();
    m_pendingDataMethod.clear();

    if (method == QStringLiteral("stream.attach")) {
        if (ok) {
            m_dataAttached = true;
            qInfo() << "[ClientWorker] data plane attached";
            startDataPullTimer();
        } else {
            m_dataSocket->abort();
            qWarning() << "[ClientWorker] stream.attach failed"
                       << payload.value(QStringLiteral("error"))
                              .toObject()
                              .value(QStringLiteral("code"))
                              .toString();
        }
        return;
    }

    if (method == QStringLiteral("stream.pull") && ok) {
        const QJsonObject result = payload.value(QStringLiteral("result")).toObject();
        const bool taskScoped = result.contains(QStringLiteral("taskId"));
        processPulledItems(result, taskScoped);
        if (taskScoped && m_finalPull && m_finishingTask == result.value("taskId").toString()) {
            if (result.value("hasMore").toBool())
                onDataPullTimeout();
            else
                deliverTerminal(false);
        }
    } else if (!ok) {
        const auto error = payload.value("error").toObject();
        recordTrace(method, 0, false, error.value("code").toString());
        if (error.contains("nextOffset")) {
            const int n = error.value("nextOffset").toInt();
            if (m_pullTaskId.isEmpty())
                m_samplingPullOffset = n;
            else
                m_taskPullOffsets[m_pullTaskId] = n;
        }
        if (m_finalPull)
            deliverTerminal(true);
    }
}

void ClientWorker::deliverTerminal(bool incomplete) {
    if (m_finishingTask.isEmpty())
        return;
    m_drainDeadline->stop();
    clearActivePullTask(m_finishingTask);
    m_finishingTask.clear();
    auto data = m_terminalEvent.value("data").toObject();
    if (incomplete)
        data.insert("dataIncomplete", true);
    const QString event = m_terminalEvent.value("event").toString();
    const auto seq = m_terminalEvent.value("seq").toVariant().toLongLong();
    m_terminalEvent = {};
    emit eventReceived(event, seq, data);
}

void ClientWorker::processPulledItems(const QJsonObject &pullResult, bool taskScoped) {
    const QJsonArray items = pullResult.value(QStringLiteral("items")).toArray();
    for (const QJsonValue &value : items) {
        if (!value.isObject()) {
            continue;
        }
        const QJsonObject item = value.toObject();
        const QString eventName = item.value(QStringLiteral("event")).toString();
        if (!isDataPlaneEvent(eventName)) {
            continue;
        }
        QJsonObject data = item;
        data.remove(QStringLiteral("event"));
        data.remove(QStringLiteral("seq"));
        data.remove(QStringLiteral("time"));
        const qint64 seq = item.value(QStringLiteral("seq")).toVariant().toLongLong();
        emit eventReceived(eventName, seq, data);
    }

    const int nextOffset = pullResult.value(QStringLiteral("nextOffset")).toInt(0);
    if (taskScoped) {
        const QString taskId = pullResult.value(QStringLiteral("taskId")).toString();
        if (!taskId.isEmpty()) {
            m_taskPullOffsets.insert(taskId, nextOffset);
        }
    } else {
        m_samplingPullOffset = nextOffset;
    }
}

void ClientWorker::startDataPullTimer() {
    if (m_dataPullTimer != nullptr && m_dataAttached && !m_dataPullTimer->isActive()) {
        m_dataPullTimer->start();
    }
}

void ClientWorker::stopDataPullTimer() {
    if (m_dataPullTimer != nullptr) {
        m_dataPullTimer->stop();
    }
}

void ClientWorker::onDataPullTimeout() {
    if (!m_dataAttached || m_dataRequestInFlight) {
        return;
    }
    if (!m_activePullTaskId.isEmpty()) {
        QJsonObject params;
        params.insert(QStringLiteral("taskId"), m_activePullTaskId);
        params.insert(QStringLiteral("offset"), m_taskPullOffsets.value(m_activePullTaskId, 0));
        params.insert(QStringLiteral("limit"), 200);
        QJsonArray events;
        events.append(m_config.streams.task);
        params.insert(QStringLiteral("events"), events);
        sendDataRequest(QStringLiteral("stream.pull"), params);
        return;
    }

    QJsonObject params;
    params.insert(QStringLiteral("offset"), m_samplingPullOffset);
    params.insert(QStringLiteral("limit"), 50);
    QJsonArray events;
    events.append(m_config.streams.sample);
    params.insert(QStringLiteral("events"), events);
    sendDataRequest(QStringLiteral("stream.pull"), params);
}

void ClientWorker::trackTaskForDataPull(const QString &taskId) {
    if (taskId.isEmpty()) {
        return;
    }
    if (!m_finishingTask.isEmpty() && taskId != m_finishingTask)
        deliverTerminal(true);
    m_activePullTaskId = taskId;
    if (!m_taskPullOffsets.contains(taskId)) {
        m_taskPullOffsets.insert(taskId, 0);
    }
    startDataPullTimer();
}

void ClientWorker::clearActivePullTask(const QString &taskId) {
    if (!taskId.isEmpty()) {
        m_taskPullOffsets.remove(taskId);
    }
    if (m_activePullTaskId == taskId) {
        m_activePullTaskId.clear();
    }
}

} // namespace benchtop
