#include "Protocol.h"

#include <QJsonDocument>

namespace benchtop {

QString connectionPhaseToString(ConnectionPhase phase) {
    switch (phase) {
    case ConnectionPhase::Disconnected:
        return QStringLiteral("disconnected");
    case ConnectionPhase::Connecting:
        return QStringLiteral("connecting");
    case ConnectionPhase::Authenticating:
        return QStringLiteral("authenticating");
    case ConnectionPhase::Ready:
        return QStringLiteral("ready");
    case ConnectionPhase::ReadOnly:
        return QStringLiteral("readonly");
    case ConnectionPhase::Degraded:
        return QStringLiteral("degraded");
    case ConnectionPhase::Reconnecting:
        return QStringLiteral("reconnecting");
    }
    return QStringLiteral("disconnected");
}

QJsonObject makeErrorObject(const QString &code, const QString &message, bool retryable,
                            const QString &suggestedAction, const QJsonObject &currentState) {
    QJsonObject error;
    error.insert(QStringLiteral("code"), code);
    error.insert(QStringLiteral("message"), message);
    error.insert(QStringLiteral("retryable"), retryable);
    error.insert(QStringLiteral("suggestedAction"), suggestedAction);
    if (!currentState.isEmpty()) {
        error.insert(QStringLiteral("currentState"), currentState);
    }
    return error;
}

QJsonObject buildRequest(const QString &id, const QString &method, const QJsonObject &params) {
    QJsonObject request;
    request.insert(QStringLiteral("version"), QString::fromUtf8(kApiVersion));
    request.insert(QStringLiteral("id"), id);
    request.insert(QStringLiteral("method"), method);
    request.insert(QStringLiteral("params"), params);
    return request;
}

} // namespace benchtop
