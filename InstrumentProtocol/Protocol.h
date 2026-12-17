#pragma once

#include <QJsonObject>
#include <QMetaType>
#include <QString>
#include <QStringList>

namespace benchtop {

constexpr char kCommandMethod[] = "instrument.command";
constexpr char kApiVersion[] = "1.0";
constexpr quint16 kDefaultPort = 9000;
constexpr quint16 kDefaultDataPort = 9001;
constexpr int kDefaultDataPullIntervalMs = 250;
constexpr int kMaxFrameBytes = 1024 * 1024;
constexpr int kDefaultHeartbeatMs = 5000;
constexpr int kDefaultHeartbeatMissLimit = 3;
constexpr int kDefaultReconnectIntervalMs = 5000;
constexpr int kDefaultReconnectMaxAttempts = 3;
constexpr int kDefaultConnectTimeoutMs = 10000;
constexpr int kMinConnectTimeoutMs = 3000;
constexpr int kMaxConnectTimeoutMs = 120000;

enum class ConnectionPhase {
    Disconnected,
    Connecting,
    Authenticating,
    Ready,
    ReadOnly,
    Degraded,
    Reconnecting,
};

QString connectionPhaseToString(ConnectionPhase phase);
QJsonObject makeErrorObject(const QString &code, const QString &message, bool retryable,
                            const QString &suggestedAction, const QJsonObject &currentState = {});

QJsonObject buildRequest(const QString &id, const QString &method, const QJsonObject &params);

} // namespace benchtop

Q_DECLARE_METATYPE(benchtop::ConnectionPhase)
