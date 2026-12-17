#include "TrafficLogger.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QVariant>

namespace benchtop {

TrafficLogger &TrafficLogger::instance() {
    static TrafficLogger logger;
    return logger;
}

void TrafficLogger::configure(const QString &directory) {
    m_trafficSink.configure(directory, QString::fromLatin1(kTrafficLogFileName), kTrafficMaxFileSizeMb,
                            kTrafficMaxRotatedFiles);
    m_heartbeatSink.configure(directory, QString::fromLatin1(kHeartbeatLogFileName),
                              kHeartbeatMaxFileSizeMb, kHeartbeatMaxRotatedFiles);
}

bool TrafficLogger::isHeartbeatMethod(const QString &method) {
    return method == QStringLiteral("session.heartbeat");
}

RollingLogSink &TrafficLogger::sinkForMethod(const QString &method) {
    return isHeartbeatMethod(method) ? m_heartbeatSink : m_trafficSink;
}

QString TrafficLogger::timestampNow() const {
    return QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
}

QString TrafficLogger::compactJson(const QJsonObject &object) {
    return QString::fromUtf8(QJsonDocument(sanitizeForLog(object)).toJson(QJsonDocument::Compact));
}

QJsonObject TrafficLogger::sanitizeForLog(const QJsonObject &object) {
    QJsonObject sanitized;
    for (auto it = object.begin(); it != object.end(); ++it) {
        const QString key = it.key();
        if (key == "token" || key == "sessionId" || key == "leaseId") {
            sanitized.insert(key, QStringLiteral("***"));
            continue;
        }

        if (it.value().isObject()) {
            sanitized.insert(key, sanitizeForLog(it.value().toObject()));
            continue;
        }

        sanitized.insert(key, it.value());
    }
    return sanitized;
}

void TrafficLogger::logRequest(const QString &requestId, const QString &method,
                               const QJsonObject &params) {
    const QString line = QStringLiteral("%1 [REQUEST] id=%2 method=%3 params=%4")
                             .arg(timestampNow(), requestId, method, compactJson(params));
    sinkForMethod(method).appendLine(line);
}

void TrafficLogger::logResponse(const QString &method, const QJsonObject &payload, int latencyMs) {
    const QString requestId = payload.value(QStringLiteral("id")).toString();
    const bool ok = payload.value(QStringLiteral("ok")).toBool(false);
    const QString line =
        QStringLiteral("%1 [RESPONSE] id=%2 ok=%3 latencyMs=%4 body=%5")
            .arg(timestampNow(), requestId, ok ? QStringLiteral("true") : QStringLiteral("false"),
                 QString::number(latencyMs), compactJson(payload));
    sinkForMethod(method).appendLine(line);
}

void TrafficLogger::logTimeout(const QString &requestId, const QString &method, int timeoutMs) {
    const QString line =
        QStringLiteral("%1 [RESPONSE] id=%2 ok=false method=%3 error=INSTRUMENT_TIMEOUT timeoutMs=%4")
            .arg(timestampNow(), requestId, method, QString::number(timeoutMs));
    sinkForMethod(method).appendLine(line);
}

void TrafficLogger::logEvent(const QJsonObject &payload) {
    const QString eventName = payload.value(QStringLiteral("event")).toString();
    const QString seq = payload.value(QStringLiteral("seq")).toVariant().toString();
    const QString line = QStringLiteral("%1 [EVENT] event=%2 seq=%3 body=%4")
                             .arg(timestampNow(), eventName, seq, compactJson(payload));
    m_trafficSink.appendLine(line);
}

} // namespace benchtop
