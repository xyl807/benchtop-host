#include "ClientWorker.h"

#include "TrafficLogger.h"

#include <QDateTime>
#include <QDebug>
#include <QJsonArray>
#include <InstrumentTransport/Transport.h>
#include <QTimer>

namespace benchtop {

void ClientWorker::pumpWriteQueue() {
    // A local operator may take longer than the session TTL to decide. Permit
    // exactly one heartbeat alongside an outstanding acquire, never business I/O.
    const bool approvalWait = m_pending.size() == 1 &&
                              m_pending.constBegin().value()->method == "control.acquire";
    if (m_writeQueue.isEmpty() || (m_writeInFlight &&
        !(approvalWait && m_writeQueue.head().method == "session.heartbeat"))) {
        return;
    }
    if (!m_socket->connected()) {
        return;
    }

    const QueuedWrite item = m_writeQueue.dequeue();
    m_writeInFlight = true;

    auto *pending = new PendingRequest;
    pending->requestId = item.requestId;
    pending->method = item.method;
    pending->params = item.params;
    pending->timeoutMs = item.timeoutMs;
    pending->isWrite = item.isWrite;
    pending->timer = new QTimer(this);
    pending->timer->setSingleShot(true);
    pending->timer->setInterval(item.timeoutMs);
    connect(pending->timer, &QTimer::timeout, this, [this, requestId = item.requestId]() {
        auto *entry = m_pending.value(requestId, nullptr);
        if (entry == nullptr) {
            m_writeInFlight = !m_pending.isEmpty();
            pumpWriteQueue();
            return;
        }
        ApiCallResult result;
        result.ok = false;
        result.requestId = requestId;
        result.error = makeErrorObject(QStringLiteral("INSTRUMENT_TIMEOUT"),
                                       QStringLiteral("request timeout"), true, QStringLiteral("retry"));
        if (m_phase == ConnectionPhase::Authenticating) {
            completePending(requestId, result);
            m_socket->close();
            return;
        }
        if (entry->method == QStringLiteral("session.heartbeat")) {
            ++m_heartbeatMisses;
            TrafficLogger::instance().logTimeout(requestId, entry->method, entry->timeoutMs);
            qWarning() << "[ClientWorker] session.heartbeat timeout"
                       << "requestId=" << requestId << "timeoutMs=" << entry->timeoutMs
                       << "heartbeatMisses=" << m_heartbeatMisses << "/" << m_config.heartbeatMissLimit
                       << "writeQueueDepth=" << m_writeQueue.size()
                       << "pendingRequests=" << m_pending.size();
            if (m_heartbeatMisses >= m_config.heartbeatMissLimit) {
                m_lastDisconnectReason = QStringLiteral("heartbeat_miss_limit");
                qWarning() << "[ClientWorker] disconnecting: heartbeat_miss_limit"
                           << "misses=" << m_heartbeatMisses;
                completePending(requestId, result);
                m_socket->close();
                return;
            }
        } else {
            TrafficLogger::instance().logTimeout(requestId, entry->method, entry->timeoutMs);
        }
        completePending(requestId, result);
    });
    m_pending.insert(item.requestId, pending);
    m_requestStartedMs.insert(item.requestId, QDateTime::currentMSecsSinceEpoch());
    pending->timer->start();

    TrafficLogger::instance().logRequest(item.requestId, item.method, item.params);
    if (!sendFrame(buildRequest(item.requestId, item.method, item.params))) {
        ApiCallResult failure;
        failure.requestId = item.requestId;
        failure.error = makeErrorObject("SEND_FAILED", "frame too large or transport unavailable", false,
                                        "check_frame");
        completePending(item.requestId, failure);
        if (m_phase == ConnectionPhase::Authenticating)
            m_socket->close();
    }
}

void ClientWorker::handleResponse(const QJsonObject &payload) {
    const QString requestId = payload.value(QStringLiteral("id")).toString();
    if (!m_pending.contains(requestId))
        return;
    const bool ok = payload.value(QStringLiteral("ok")).toBool(false);

    ApiCallResult result;
    result.requestId = requestId;
    result.ok = ok;
    if (ok) {
        result.result = payload.value(QStringLiteral("result")).toObject();
    } else {
        result.error = payload.value(QStringLiteral("error")).toObject();
    }

    const qint64 startedMs = m_requestStartedMs.value(requestId, 0);
    const int latencyMs =
        startedMs > 0 ? static_cast<int>(QDateTime::currentMSecsSinceEpoch() - startedMs) : 0;
    const QString method = m_pending.value(requestId) ? m_pending.value(requestId)->method : QString();
    const QString canonicalMethod = method.trimmed();
    TrafficLogger::instance().logResponse(method, payload, latencyMs);
    recordTrace(method, latencyMs, ok,
                ok ? QString() : result.error.value(QStringLiteral("code")).toString());

    if (!ok && m_socket == m_dataSocket && result.error.value("code") == "SESSION_INVALID") {
        m_socket->close();
        return;
    }
    if (canonicalMethod == "session.login" && !ok) {
        m_autoReconnect = false;
        completePending(requestId, result);
        m_socket->close();
        return;
    }
    if (canonicalMethod == QStringLiteral("session.login") && ok) {
        m_sessionId = result.result.value(QStringLiteral("sessionId")).toString();
        m_controlGranted = result.result.value(QStringLiteral("controlGranted")).toBool(false);
        qInfo() << "[ClientWorker] session.login ok, controlGranted=" << m_controlGranted;
        continueSessionBootstrap();
    } else if (canonicalMethod == QStringLiteral("system.getInfo") && ok) {
        m_deviceInfo = result.result;
        resolveDataPlaneFromDeviceInfo();
        qInfo() << "[ClientWorker] system.getInfo ok, deviceModel="
                << m_deviceInfo.value(QStringLiteral("deviceModel")).toString()
                << "serialNumber=" << m_deviceInfo.value(QStringLiteral("serialNumber")).toString()
                << "apiVersion=" << m_deviceInfo.value(QStringLiteral("apiVersion")).toString();
        emit deviceInfoReceived(m_deviceInfo, true);
        if (m_phase == ConnectionPhase::Authenticating) {
            sendRequest(nextRequestId(), QStringLiteral("system.getCapabilities"), {},
                        m_config.requestTimeoutMs, false);
        }
    } else if (canonicalMethod == QStringLiteral("system.getCapabilities") && ok) {
        const QJsonArray capsArray = result.result.value(QStringLiteral("capabilities")).toArray();
        m_capabilities.clear();
        for (const QJsonValue &item : capsArray) {
            m_capabilities.append(item.toString());
        }
        qInfo() << "[ClientWorker] system.getCapabilities ok, count=" << m_capabilities.size();
        resolveDataPlaneFromDeviceInfo();
        if (m_phase == ConnectionPhase::Authenticating)
            finishSessionBootstrap();
    } else if (canonicalMethod == QStringLiteral("system.getInfo") && !ok) {
        qWarning() << "[ClientWorker] system.getInfo failed"
                   << "code=" << result.error.value(QStringLiteral("code")).toString();
        emit deviceInfoReceived(QJsonObject(), false);
        if (m_phase == ConnectionPhase::Authenticating)
            finishSessionBootstrap();
    } else if (canonicalMethod == QStringLiteral("system.getCapabilities") && !ok) {
        qWarning() << "[ClientWorker] system.getCapabilities failed"
                   << "code=" << result.error.value(QStringLiteral("code")).toString();
        finishSessionBootstrap();
    } else if (canonicalMethod == QStringLiteral("device.setWorkMode") && ok) {
        qInfo() << "[ClientWorker] device.setWorkMode ok, mode="
                << result.result.value(QStringLiteral("mode")).toString();
        setPhase(m_controlGranted ? ConnectionPhase::Ready : ConnectionPhase::ReadOnly);
        if (!m_subscribedEvents.isEmpty()) {
            subscribeEvents(m_subscribedEvents);
        }
        sendHeartbeat();
        m_heartbeatTimer->start(m_config.heartbeatIntervalMs);
        sendRequest(nextRequestId(), QStringLiteral("instrument.getState"), {},
                    m_config.requestTimeoutMs, false);
        tryConnectDataPlane();
    } else if (canonicalMethod == QStringLiteral("device.setWorkMode") && !ok) {
        qWarning() << "[ClientWorker] device.setWorkMode failed"
                   << "code=" << result.error.value(QStringLiteral("code")).toString()
                   << "message=" << result.error.value(QStringLiteral("message")).toString();
        setPhase(m_controlGranted ? ConnectionPhase::Degraded : ConnectionPhase::ReadOnly);
    } else if (canonicalMethod == QStringLiteral("control.acquire") && ok) {
        m_controlGranted = result.result.value(QStringLiteral("controlGranted")).toBool(false);
        if (!m_controlGranted) {
            setPhase(ConnectionPhase::ReadOnly);
            completePending(requestId, result);
            return;
        }
        setPhase(ConnectionPhase::Ready);
        qInfo() << "[ClientWorker] control.acquire ok"
                << "expireMs=" << result.result.value(QStringLiteral("expireMs")).toInt();
        sendRequest(nextRequestId(), QStringLiteral("control.lease.renew"), {}, 3000, true);
    } else if (canonicalMethod == QStringLiteral("control.acquire") && !ok) {
        qWarning() << "[ClientWorker] control.acquire failed"
                   << "code=" << result.error.value(QStringLiteral("code")).toString();
    } else if ((canonicalMethod == QStringLiteral("control.release") ||
                canonicalMethod == QStringLiteral("control.lease.release")) &&
               ok) {
        m_controlGranted = false;
        setPhase(ConnectionPhase::ReadOnly);
        qInfo() << "[ClientWorker] control.release ok";
    } else if ((canonicalMethod == QStringLiteral("control.lease.renew") ||
                canonicalMethod == QStringLiteral("control.renew")) &&
               !ok) {
        const QString code = result.error.value(QStringLiteral("code")).toString();
        qWarning() << "[ClientWorker] control.lease.renew failed code=" << code;
        if (code == QStringLiteral("LEASE_INVALID") || code == QStringLiteral("NO_WRITE_PRIVILEGE") ||
            code == QStringLiteral("SESSION_INVALID")) {
            applyRemoteControlRevoked(QStringLiteral("lease_renew_failed"));
        }
    } else if (canonicalMethod == QStringLiteral("session.heartbeat") && ok) {
        m_heartbeatMisses = 0;
        completePending(requestId, result);
        return;
    } else if (canonicalMethod == QStringLiteral("session.heartbeat") && !ok) {
        ++m_heartbeatMisses;
        qWarning() << "[ClientWorker] session.heartbeat failed"
                   << "code=" << result.error.value(QStringLiteral("code")).toString()
                   << "message=" << result.error.value(QStringLiteral("message")).toString()
                   << "heartbeatMisses=" << m_heartbeatMisses << "/" << m_config.heartbeatMissLimit
                   << "latencyMs=" << latencyMs;
        if (m_heartbeatMisses >= m_config.heartbeatMissLimit) {
            m_lastDisconnectReason = QStringLiteral("heartbeat_miss_limit");
            qWarning() << "[ClientWorker] disconnecting: heartbeat_miss_limit"
                       << "misses=" << m_heartbeatMisses;
            completePending(requestId, result);
            m_socket->close();
            return;
        }
    } else if (ok && m_dataPlaneEnabled && result.result.value("state").toString() == "running") {
        trackTaskForDataPull(result.result.value("taskId").toString());
    }

    completePending(requestId, result);
}

void ClientWorker::completePending(const QString &requestId, const ApiCallResult &result) {
    PendingRequest *pending = m_pending.take(requestId);
    if (pending != nullptr) {
        if (pending->timer != nullptr) {
            pending->timer->stop();
            pending->timer->deleteLater();
        }
        delete pending;
    }
    m_requestStartedMs.remove(requestId);
    emit responseReady(result);

    m_writeInFlight = !m_pending.isEmpty();
    // A synchronous encoding failure must not recurse through the whole queue.
    if (!m_writeQueue.isEmpty())
        QTimer::singleShot(0, this, &ClientWorker::pumpWriteQueue);
}

void ClientWorker::handleEvent(const QJsonObject &payload) {
    TrafficLogger::instance().logEvent(payload);
    const QString rawEventName = payload.value(QStringLiteral("event")).toString();
    const QString eventName = rawEventName.trimmed();
    if (isDataPlaneEvent(eventName)) {
        return;
    }
    const qint64 seq = payload.value(QStringLiteral("seq")).toVariant().toLongLong();
    const QJsonObject data = payload.value(QStringLiteral("data")).toObject();
    if (eventName == QStringLiteral("task.finished") || eventName == QStringLiteral("task.failed")) {
        if (m_dataPlaneEnabled && !m_activePullTaskId.isEmpty() &&
            m_activePullTaskId ==
                data.value("taskId").toString()) { // Wait for a pull started after the terminal event,
                                                   // even when an older page is in flight.
            m_drainDeadline->start(qMax(1000, m_config.requestTimeoutMs));
            m_terminalEvent = payload;
            m_finishingTask = m_activePullTaskId;
            onDataPullTimeout();
            return;
        }
    } else if (eventName == QStringLiteral("task.progress") && m_dataPlaneEnabled) {
        trackTaskForDataPull(data.value(QStringLiteral("taskId")).toString());
    } else if (eventName == QStringLiteral("control.changed")) {
        const bool explicitRevoked = (data.contains(QStringLiteral("controlGranted")) &&
                                      !data.value(QStringLiteral("controlGranted")).toBool(true)) ||
                                     (data.contains(QStringLiteral("granted")) &&
                                      !data.value(QStringLiteral("granted")).toBool(true));
        const QString reason = data.value(QStringLiteral("reason")).toString();
        const bool preempted =
            reason == QStringLiteral("local_preempt") || reason == QStringLiteral("emergency_stop") ||
            reason == QStringLiteral("heartbeat_timeout") || reason == QStringLiteral("lease_expired");
        const bool standaloneMode =
            data.value(QStringLiteral("workMode")).toString() == QStringLiteral("standalone");
        if (explicitRevoked || preempted || standaloneMode) {
            applyRemoteControlRevoked(reason);
        }
    }
    emit eventReceived(eventName, seq, data);
}

} // namespace benchtop
