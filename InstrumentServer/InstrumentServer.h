#pragma once
#include "ServerExport.h"
#include "DataStore.h"
#include <InstrumentProtocol/Protocol.h>
#include <InstrumentProtocol/StreamEvents.h>
#include <InstrumentProtocol/SerialConfig.h>
#include <QDeadlineTimer>
#include <QTcpServer>
#include <QTimer>
#include <functional>

namespace benchtop {
class Transport;
struct ServerConfig {
    QHostAddress address = QHostAddress::LocalHost;
    quint16 port = kDefaultPort;
    quint16 dataPort = kDefaultDataPort;
    QString token;
    QJsonObject deviceInfo;
    QStringList capabilities;
    StreamEvents streams;
    int heartbeatTimeoutMs = 10000;
    bool tcpEnabled = true;
    bool serialEnabled = false;
    SerialConfig serial;
};

struct BENCHTOP_SERVER_API Reply {
    QJsonObject result;
    QJsonObject error;
    static Reply failure(const QString &code, const QString &message);
};

class BENCHTOP_SERVER_API InstrumentServer : public QObject {
    Q_OBJECT
  public:
    explicit InstrumentServer(QObject *parent = nullptr);
    ~InstrumentServer() override;
    enum class Access { Read, Control };
    using Handler = std::function<Reply(const QJsonObject &)>;
    bool registerMethod(const QString &method, Access access, Handler handler);
    // Only the current control owner can invoke a command. Handlers receive args only.
    bool registerCommand(const QString &command, Handler handler);
    bool listen(const ServerConfig &config);
    void close();
    quint16 port() const { return control.serverPort(); }
    quint16 dataPort() const { return data.serverPort(); }
    void publish(const QString &event, const QJsonObject &payload);
    void appendSample(const QJsonObject &sample);
    void appendTaskPoint(const QString &taskId, QJsonObject point);
    void clearTask(const QString &taskId) { store.ClearTask(taskId); }
    // Owner-thread API. Acquisition is explicit, even after reconnect.
    QJsonObject controlState() const;
    // Product readiness only gates new grants. It never revokes the current holder.
    void setControlAvailable(bool available);
    // Configure before listen(). The opaque approval id is never a session credential.
    void requireControlApproval() { approvalRequired = true; }
    void resolveControlRequest(const QString &approvalId, bool allow);
    void setLocalControl(bool held);
    void reclaimLocalControl();
    void emergencyStop();

  Q_SIGNALS:
    void controlRequested(const QString &approvalId, const QString &address);
    void controlRequestClosed(const QString &approvalId);
    void controlChanged(const QJsonObject &state);
    void stopRequested(const QString &reason);

    // Raw protocol objects may contain credentials. Observers must redact before logging.
    // Outbound notifications refer to frames accepted by the transport.
    void requestReceived(const QString &id, const QString &method, const QJsonObject &params);
    void responseSent(const QString &method, const QJsonObject &response, qint64 latencyMs);
    void eventSent(const QJsonObject &event);

  private:
    struct Peer {
        QString address;
        bool serial = false;
        QString session;
        QString approvalId;
        QString requestId;
        QDeadlineTimer approvalDeadline;
        QStringList events;
        QDeadlineTimer expiry;
        bool data = false;
    };
    struct Method {
        Access access;
        Handler handler;
        // Keep the registry in the reserved method entry without growing the exported QObject.
        QHash<QString, Handler> commands;
        Reply invoke(const QJsonObject &params) const;
    };
    void expireOwner();
    void transition(const QString &session, bool held, const QString &reason);
    void acceptPeers(QTcpServer &listener, bool dataPlane);
    void receive(Transport *socket, const QJsonObject &msg, bool dataPlane);
    void resetSerialSession();
    void openSerial();
    Transport *serial = nullptr;
    QTimer reopen;
    void removePeer(Transport *socket);
    bool send(Transport *socket, QJsonObject &object, bool dataPlane = false);
    void cancelApproval(Peer &peer);
    void finishApproval(Transport *socket, bool allow, const QString &denial);
    Reply dispatch(Peer &peer, const QString &method, const QJsonObject &params, bool approved = false);
    Reply stream(Peer &peer, const QString &method, const QJsonObject &params);
    QTcpServer control, data;
    QTimer watchdog;
    ServerConfig config;
    QHash<Transport *, Peer> peers;
    QHash<QString, Method> methods;
    DataStore store;
    QString owner;
    QDeadlineTimer lease;
    bool localControl = false;
    bool available = true;
    bool approvalRequired = false;
    qint64 seq = 0;
};
} // namespace benchtop
