#pragma once
#include "ClientExport.h"

#include "InstrumentProtocol/Protocol.h"
#include <InstrumentProtocol/StreamEvents.h>

#include <InstrumentProtocol/SerialConfig.h>
#include <QString>

namespace benchtop {

struct BENCHTOP_CLIENT_API ClientConfig {
    bool enabled = true;
    QString host = QStringLiteral("127.0.0.1");
    quint16 port = kDefaultPort;
    quint16 dataPort = kDefaultDataPort;
    int dataPullIntervalMs = kDefaultDataPullIntervalMs;
    bool dataPlaneEnabled = true;
    QString token;
    StreamEvents streams;
    int heartbeatIntervalMs = kDefaultHeartbeatMs;
    int heartbeatMissLimit = kDefaultHeartbeatMissLimit;
    QString reconnectMode = QStringLiteral("fixed");
    int reconnectInitialMs = kDefaultReconnectIntervalMs;
    int reconnectMaxMs = 30000;
    int reconnectMaxAttempts = kDefaultReconnectMaxAttempts;
    bool autoReconnect = true;
    int requestTimeoutMs = 15000;
    int connectTimeoutMs = kDefaultConnectTimeoutMs;

    TransportType transport = TransportType::Tcp;
    SerialConfig serial;

    static int clampConnectTimeoutMs(int timeoutMs);
    static ClientConfig fromJsonFile(const QString &path);
};

} // namespace benchtop
