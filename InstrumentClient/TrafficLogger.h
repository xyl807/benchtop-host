#pragma once
#include "ClientExport.h"

#include "RollingLogSink.h"

#include <QJsonObject>
#include <QString>

namespace benchtop {

class BENCHTOP_CLIENT_API TrafficLogger {
  public:
    static TrafficLogger &instance();

    void configure(const QString &directory);

    void logRequest(const QString &requestId, const QString &method, const QJsonObject &params);
    void logResponse(const QString &method, const QJsonObject &payload, int latencyMs);
    void logTimeout(const QString &requestId, const QString &method, int timeoutMs);
    void logEvent(const QJsonObject &payload);

  private:
    TrafficLogger() = default;

    static bool isHeartbeatMethod(const QString &method);
    RollingLogSink &sinkForMethod(const QString &method);
    QString timestampNow() const;
    static QJsonObject sanitizeForLog(const QJsonObject &object);
    static QString compactJson(const QJsonObject &object);

    RollingLogSink m_trafficSink;
    RollingLogSink m_heartbeatSink;

    static constexpr int kTrafficMaxFileSizeMb = 10;
    static constexpr int kTrafficMaxRotatedFiles = 4;
    static constexpr char kTrafficLogFileName[] = "benchtop.log";

    static constexpr int kHeartbeatMaxFileSizeMb = 5;
    static constexpr int kHeartbeatMaxRotatedFiles = 2;
    static constexpr char kHeartbeatLogFileName[] = "benchtop-heartbeat.log";
};

} // namespace benchtop
