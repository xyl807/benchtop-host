#pragma once
#include "ServerExport.h"
#include "DataStore.h"
#include <InstrumentProtocol/Protocol.h>
#include <InstrumentProtocol/StreamEvents.h>
#include <QDeadlineTimer>
#include <QTcpServer>
#include <QTimer>
#include <functional>

namespace benchtop {
struct ServerConfig {
    QHostAddress address = QHostAddress::LocalHost;
    quint16 port = kDefaultPort;
    quint16 dataPort = kDefaultDataPort;
    QString token;
    QJsonObject deviceInfo;
    QStringList capabilities;
    StreamEvents streams;
    int heartbeatTimeoutMs = 10000;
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
    void setLocalControl(bool held);
    void reclaimLocalControl();
    void emergencyStop();

  Q_SIGNALS:
    void controlChanged(const QJsonObject &state);
    void stopRequested(const QString &reason);

  private:
    struct Peer {
        QString address;
        QByteArray buffer;
        QString session;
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
    void read(QTcpSocket *socket);
    void removePeer(QTcpSocket *socket);
    void send(QTcpSocket *socket, const QJsonObject &object);
    Reply dispatch(Peer &peer, const QString &method, const QJsonObject &params);
    Reply stream(Peer &peer, const QString &method, const QJsonObject &params);
    QTcpServer control, data;
    QTimer watchdog;
    ServerConfig config;
    QHash<QTcpSocket *, Peer> peers;
    QHash<QString, Method> methods;
    DataStore store;
    QString owner;
    QDeadlineTimer lease;
    bool localControl = false;
    bool available = true;
    qint64 seq = 0;
};
} // namespace benchtop
