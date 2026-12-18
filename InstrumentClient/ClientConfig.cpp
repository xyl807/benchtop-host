#include "ClientConfig.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

namespace benchtop {

namespace {

void applyJson(ClientConfig *config, const QJsonObject &obj) {
    const auto type = obj.value("transport").toString("tcp").toLower();
    if (type == "serial") {
        config->transport = TransportType::Serial;
        auto &s = config->serial;
        const auto serial = obj.value("serial").toObject();
        s.portName = serial.value("portName").toString();
        s.baudRate = serial.value("baudRate").toInt(s.baudRate);
        s.dataBits = serial.value("dataBits").toInt(s.dataBits);
        s.stopBits = serial.value("stopBits").toInt(s.stopBits);
        s.parity = serial.value("parity").toString(s.parity);
        s.flowControl = serial.value("flowControl").toString(s.flowControl);
        s.maxFrameBytes = serial.value("maxFrameBytes").toInt(s.maxFrameBytes);
        s.vendorId = serial.value("vendorId").toInt(-1);
        s.productId = serial.value("productId").toInt(-1);
        s.serialNumber = serial.value("serialNumber").toString();
    } else if (type != "tcp") {
        config->enabled = false;
        return;
    }
    config->streams.sample = obj.value("sampleEvent").toString(config->streams.sample);
    config->streams.task = obj.value("taskEvent").toString(config->streams.task);
    if (obj.contains(QStringLiteral("enabled"))) {
        config->enabled = obj.value(QStringLiteral("enabled")).toBool(config->enabled);
    }
    if (obj.contains(QStringLiteral("host"))) {
        config->host = obj.value(QStringLiteral("host")).toString(config->host);
    }
    if (obj.contains(QStringLiteral("port"))) {
        config->port = static_cast<quint16>(obj.value(QStringLiteral("port")).toInt(config->port));
    }
    if (obj.contains(QStringLiteral("dataPort"))) {
        config->dataPort =
            static_cast<quint16>(obj.value(QStringLiteral("dataPort")).toInt(config->dataPort));
    }
    if (obj.contains(QStringLiteral("dataPullIntervalMs"))) {
        config->dataPullIntervalMs =
            obj.value(QStringLiteral("dataPullIntervalMs")).toInt(config->dataPullIntervalMs);
    }
    if (obj.contains(QStringLiteral("dataPlaneEnabled"))) {
        config->dataPlaneEnabled =
            obj.value(QStringLiteral("dataPlaneEnabled")).toBool(config->dataPlaneEnabled);
    }
    if (obj.contains(QStringLiteral("token"))) {
        config->token = obj.value(QStringLiteral("token")).toString(config->token);
    }
    if (obj.contains(QStringLiteral("heartbeatIntervalMs"))) {
        config->heartbeatIntervalMs = qMax(
            500, obj.value(QStringLiteral("heartbeatIntervalMs")).toInt(config->heartbeatIntervalMs));
    }
    if (obj.contains(QStringLiteral("heartbeatMissLimit"))) {
        config->heartbeatMissLimit =
            qMax(1, obj.value(QStringLiteral("heartbeatMissLimit")).toInt(config->heartbeatMissLimit));
    }
    if (obj.contains(QStringLiteral("reconnectMode"))) {
        const QString mode = obj.value(QStringLiteral("reconnectMode")).toString().trimmed().toLower();
        if (mode == QStringLiteral("fixed") || mode == QStringLiteral("exponential")) {
            config->reconnectMode = mode;
        }
    }
    if (obj.contains(QStringLiteral("reconnectInitialMs"))) {
        config->reconnectInitialMs =
            qMax(200, obj.value(QStringLiteral("reconnectInitialMs")).toInt(config->reconnectInitialMs));
    }
    if (obj.contains(QStringLiteral("reconnectIntervalMs"))) {
        config->reconnectInitialMs = qMax(
            200, obj.value(QStringLiteral("reconnectIntervalMs")).toInt(config->reconnectInitialMs));
    }
    if (obj.contains(QStringLiteral("reconnectMaxMs"))) {
        config->reconnectMaxMs =
            qMax(config->reconnectInitialMs,
                 obj.value(QStringLiteral("reconnectMaxMs")).toInt(config->reconnectMaxMs));
    }
    if (obj.contains(QStringLiteral("reconnectMaxAttempts"))) {
        config->reconnectMaxAttempts = qMax(
            0, obj.value(QStringLiteral("reconnectMaxAttempts")).toInt(config->reconnectMaxAttempts));
    }
    if (obj.contains(QStringLiteral("autoReconnect"))) {
        config->autoReconnect = obj.value(QStringLiteral("autoReconnect")).toBool(config->autoReconnect);
    }
    if (obj.contains(QStringLiteral("requestTimeoutMs"))) {
        config->requestTimeoutMs =
            obj.value(QStringLiteral("requestTimeoutMs")).toInt(config->requestTimeoutMs);
    }
    if (obj.contains(QStringLiteral("connectTimeoutMs"))) {
        config->connectTimeoutMs = ClientConfig::clampConnectTimeoutMs(
            obj.value(QStringLiteral("connectTimeoutMs")).toInt(config->connectTimeoutMs));
    }
}

QJsonObject loadJsonObject(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    return doc.isObject() ? doc.object() : QJsonObject{};
}

} // namespace

int ClientConfig::clampConnectTimeoutMs(int timeoutMs) {
    if (timeoutMs <= 0) {
        return kDefaultConnectTimeoutMs;
    }
    return qBound(kMinConnectTimeoutMs, timeoutMs, kMaxConnectTimeoutMs);
}

ClientConfig ClientConfig::fromJsonFile(const QString &path) {
    ClientConfig config;
    auto obj = loadJsonObject(path);
    applyJson(&config, obj.value("upperApi").toObject(obj));
    return config;
}

} // namespace benchtop
