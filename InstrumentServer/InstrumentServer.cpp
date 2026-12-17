#include "InstrumentServer.h"
#include <InstrumentProtocol/FrameCodec.h>
#include <QTcpSocket>
#include <QUuid>
#include <utility>

namespace benchtop {
Reply Reply::failure(const QString &code, const QString &message) {
    return {{}, makeErrorObject(code, message, false, "none")};
}
InstrumentServer::InstrumentServer(QObject *parent) : QObject(parent) {
    connect(&control, &QTcpServer::newConnection, this, [this] { acceptPeers(control, false); });
    connect(&data, &QTcpServer::newConnection, this, [this] { acceptPeers(data, true); });
    connect(&watchdog, &QTimer::timeout, this, [this] {
        expireOwner();
        for (auto socket : peers.keys()) {
            if (peers.contains(socket) && peers.value(socket).expiry.hasExpired())
                socket->abort();
        }
    });
}
InstrumentServer::~InstrumentServer() { close(); }
bool InstrumentServer::listen(const ServerConfig &c) {
    if (control.isListening() || c.token.trimmed().isEmpty() || c.heartbeatTimeoutMs <= 0 ||
        c.streams.task.isEmpty() || c.streams.sample.isEmpty() || c.streams.sample == c.streams.task)
        return false;
    if (!control.listen(c.address, c.port))
        return false;
    if (!data.listen(c.address, c.dataPort)) {
        control.close();
        return false;
    }
    config = c;
    watchdog.start(250);
    return true;
}
void InstrumentServer::close() {
    watchdog.stop();
    control.close();
    data.close();
    for (auto socket : peers.keys()) {
        socket->disconnect(this);
        socket->abort();
        socket->deleteLater();
    }
    peers.clear();
    if (!owner.isEmpty()) transition({}, localControl, "shutdown");
    store.reset();
}
bool InstrumentServer::registerMethod(const QString &name, Access access, Handler handler) {
    static const QStringList reserved = {
        "session.login",          "session.heartbeat",   "session.logout",    "system.getInfo",
        "system.getCapabilities", "event.subscribe",     "event.unsubscribe", "control.acquire",
        "control.release",        "control.lease.renew", "stream.attach",     "stream.pull", "control.getState"};
    if (name.isEmpty() || name == kCommandMethod || reserved.contains(name) || methods.contains(name) || !handler)
        return false;
    methods.insert(name, {access, std::move(handler), {}});
    return true;
}
static bool validCommand(const QString &name) {
    return !name.isEmpty() && name == name.trimmed();
}

bool InstrumentServer::registerCommand(const QString &name, Handler handler) {
    if (!validCommand(name) || !handler)
        return false;
    if (!methods.contains(kCommandMethod))
        methods.insert(kCommandMethod, {Access::Control, {}, {}});
    auto &commands = methods[kCommandMethod].commands;
    if (commands.contains(name))
        return false;
    commands.insert(name, std::move(handler));
    return true;
}

Reply InstrumentServer::Method::invoke(const QJsonObject &params) const {
    if (handler)
        return handler(params);
    const QString name = params.value("command").toString();
    const auto args = params.value("args");
    if (!validCommand(name) || (!args.isUndefined() && !args.isObject()))
        return Reply::failure("INVALID_PARAM", "expected command name and optional args object");
    const auto it = commands.constFind(name);
    if (it == commands.cend())
        return Reply::failure("COMMAND_NOT_FOUND", "unknown command");
    return it.value()(args.toObject());
}

void InstrumentServer::acceptPeers(QTcpServer &listener, bool dataPlane) {
    while (auto socket = listener.nextPendingConnection()) {
        Peer peer;
        peer.data = dataPlane;
        peer.address = socket->peerAddress().toString();
        peer.expiry = QDeadlineTimer(config.heartbeatTimeoutMs);
        peers.insert(socket, peer);
        socket->setReadBufferSize(kMaxFrameBytes + 4);
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] { read(socket); });
        connect(socket, &QTcpSocket::disconnected, this, [this, socket] { removePeer(socket); });
    }
}
void InstrumentServer::removePeer(QTcpSocket *socket) {
    const Peer peer = peers.take(socket);
    socket->deleteLater();
    if (peer.data || peer.session.isEmpty())
        return;
    if (peer.session == owner) {
        // A late FIN must not downgrade an already expired lease to a clean disconnect.
        const QString reason = peer.expiry.hasExpired() ? "heartbeat_timeout"
                               : lease.hasExpired() ? "lease_expired" : "disconnect";
        transition({}, false, reason);
    }
    for (auto other : peers.keys()) {
        if (peers.value(other).session == peer.session)
            other->abort();
    }
}
void InstrumentServer::send(QTcpSocket *socket, const QJsonObject &object) {
    auto frame = FrameCodec::encode(object);
    if (frame.isEmpty() || socket->bytesToWrite() > 2 * kMaxFrameBytes) {
        // Never invalidate the dispatcher's Peer reference from a nested publish().
        QTimer::singleShot(0, socket, [socket] { socket->abort(); });
        return;
    }
    socket->write(frame);
}
void InstrumentServer::read(QTcpSocket *socket) {
    if (!peers.contains(socket))
        return;
    peers[socket].buffer += socket->readAll();
    while (peers.contains(socket)) {
        Peer &peer = peers[socket];
        const auto frame = FrameCodec::decode(peer.buffer);
        if (frame.kind == DecodedFrame::Kind::Incomplete)
            return;
        if (frame.kind != DecodedFrame::Kind::Response) {
            socket->abort();
            return;
        }
        peer.buffer = frame.leftover;
        const auto &msg = frame.payload;
        const auto id = msg.value("id").toString();
        const auto method = msg.value("method").toString();
        const bool logout = !peer.data && method == "session.logout";
        Reply reply;
        if (id.isEmpty() || method.isEmpty() || msg.value("version").toString() != kApiVersion ||
            !msg.value("params").isObject())
            reply = Reply::failure("BAD_REQUEST", "version, id, method and params required");
        else
            reply = dispatch(peer, method, msg.value("params").toObject());
        if (!peers.contains(socket))
            return;
        const bool ok = reply.error.isEmpty();
        send(socket, {{"version", kApiVersion},
                      {"id", id},
                      {"ok", ok},
                      {ok ? "result" : "error", ok ? reply.result : reply.error}});
        if (logout && ok) {
            socket->disconnectFromHost();
            return;
        }
    }
}
Reply InstrumentServer::stream(Peer &peer, const QString &method, const QJsonObject &params) {
    if (method == "stream.attach" && peer.session.isEmpty()) {
        const auto id = params.value("sessionId").toString();
        for (const auto &candidate : std::as_const(peers)) {
            if (!id.isEmpty() && !candidate.data && candidate.session == id &&
                !candidate.expiry.hasExpired()) {
                peer.session = id;
                peer.expiry = QDeadlineTimer(QDeadlineTimer::Forever);
                return {{{"attached", true}}, {}};
            }
        }
    }
    // An attached socket alone cannot keep a stale control session alive.
    bool active = false;
    for (const auto &candidate : std::as_const(peers)) {
        if (!candidate.data && !peer.session.isEmpty() && candidate.session == peer.session &&
            !candidate.expiry.hasExpired()) {
            active = true;
            break;
        }
    }
    if (!active)
        return Reply::failure("SESSION_INVALID", "active session required");
    if (method != "stream.pull")
        return Reply::failure("METHOD_NOT_FOUND", "expected stream.pull");
    DataPullRequest request;
    request.taskId = params.value("taskId").toString();
    for (auto ev : params.value("events").toArray())
        request.events.append(ev.toString());
    request.offset = params.value("offset").toInt();
    request.limit = params.value("limit").toInt(200);
    const auto page = store.Pull(request);
    return {page.result, page.error};
}
Reply InstrumentServer::dispatch(Peer &peer, const QString &method, const QJsonObject &params) {
    expireOwner();
    if (peer.data)
        return stream(peer, method, params);
    if (peer.expiry.hasExpired())
        return Reply::failure("SESSION_INVALID", "session expired");
    if (method == "session.login" && peer.session.isEmpty()) {
        if (params.value("token").toString() != config.token)
            return Reply::failure("UNAUTHORIZED", "invalid token");
        peer.session = QUuid::createUuid().toString(QUuid::WithoutBraces);
        peer.expiry = QDeadlineTimer(config.heartbeatTimeoutMs);
        return {{{"sessionId", peer.session}, {"role", "readonly"}, {"controlGranted", false}}, {}};
    }
    if (peer.session.isEmpty())
        return Reply::failure("UNAUTHORIZED", "login required");
    if (method == "control.getState") {
        auto state = controlState();
        state.insert("controlGranted", owner == peer.session);
        return {state, {}};
    }
    if (method == "session.logout" && owner == peer.session)
        transition({}, false, "logout");
    if (method == "session.heartbeat" || method == "session.logout") {
        peer.expiry = QDeadlineTimer(config.heartbeatTimeoutMs);
        return {};
    }
    if (method == "system.getInfo") {
        auto info = config.deviceInfo;
        info.insert("apiVersion", kApiVersion);
        info.insert("transport", QJsonObject{{"dataPlane", QJsonObject{{"port", dataPort()}}}});
        return {info, {}};
    }
    if (method == "system.getCapabilities") {
        auto caps = config.capabilities;
        caps << "core.session" << "core.systemInfo" << "core.control" << "core.event"
             << "core.dataPlane";
        QStringList commands = methods.value(kCommandMethod).commands.keys();
        commands.sort();
        caps.removeAll(kCommandMethod);
        if (!commands.isEmpty())
            caps.append(kCommandMethod);
        caps.removeDuplicates();
        return {{{"capabilities", QJsonArray::fromStringList(caps)},
                 {"commands", QJsonArray::fromStringList(commands)}}, {}};
    }
    if (method == "event.subscribe" || method == "event.unsubscribe") {
        for (auto ev : params.value("events").toArray()) {
            const auto name = ev.toString();
            peer.events.removeAll(name);
            if (method == "event.subscribe")
                peer.events.append(name);
        }
        return {};
    }
    const bool granted = owner == peer.session && !lease.hasExpired();
    if (method == "control.acquire") {
        if (localControl)
            return Reply::failure("LOCAL_CONTROL_HELD", "local control active");
        if (!owner.isEmpty() && !granted && !lease.hasExpired())
            return Reply::failure("LEASE_DENIED", "another client holds control");
        if (!granted && !available)
            return Reply::failure("INSTRUMENT_BUSY", "instrument not ready for remote control");
        if (!granted) {
            lease = QDeadlineTimer(config.heartbeatTimeoutMs);
            transition(peer.session, false, "acquired");
        }
    } else if (method == "control.release") {
        if (!granted)
            return Reply::failure("LEASE_INVALID", "not the controller");
        transition({}, false, "release");
        return {{{"controlGranted", false}}, {}};
    } else if (method == "control.lease.renew") {
        if (!granted)
            return Reply::failure("LEASE_INVALID", "acquire control first");
    } else {
        if (!methods.contains(method))
            return Reply::failure("METHOD_NOT_FOUND", method);
        const auto entry = methods.value(method);
        if (entry.access == Access::Control && !granted)
            return Reply::failure("NO_WRITE_PRIVILEGE", "acquire control first");
        return entry.invoke(params);
    }
    lease = QDeadlineTimer(config.heartbeatTimeoutMs);
    auto result = controlState();
    result.insert("controlGranted", true);
    result.insert("expireMs", config.heartbeatTimeoutMs);
    return {result, {}};
}
QJsonObject InstrumentServer::controlState() const {
    QString address;
    if (!owner.isEmpty() && !lease.hasExpired()) {
        for (const auto &peer : peers) {
            if (!peer.data && peer.session == owner && !peer.expiry.hasExpired()) {
                address = peer.address;
                break;
            }
        }
    }
    const bool active = !address.isEmpty();
    return {{"remoteControlActive", active}, {"localWriteLocked", active},
            {"canAcquire", available && !active && !localControl},
            {"controllerAddress", address}, {"localControlHeld", localControl},
            {"workMode", active ? "online" : "standalone"}};
}

void InstrumentServer::expireOwner() {
    if (owner.isEmpty()) return;
    for (const auto &peer : std::as_const(peers)) {
        if (peer.data || peer.session != owner) continue;
        if (peer.expiry.hasExpired()) transition({}, false, "heartbeat_timeout");
        else if (lease.hasExpired()) transition({}, false, "lease_expired");
        return;
    }
    transition({}, false, "disconnect");
}

void InstrumentServer::transition(const QString &session, bool held, const QString &reason) {
    owner = session;
    localControl = held;
    auto state = controlState();
    state.insert("reason", reason);
    // A broadcast must never tell observers that they own the lease.
    if (owner.isEmpty()) state.insert("controlGranted", false);
    publish("control.changed", state);
    Q_EMIT controlChanged(state);
    if (reason == "heartbeat_timeout" || reason == "lease_expired")
        Q_EMIT stopRequested(reason);
}

void InstrumentServer::setControlAvailable(bool value) {
    if (available == value) return;
    available = value;
    if (owner.isEmpty() && !localControl)
        transition({}, false, available ? "available" : "unavailable");
}

void InstrumentServer::setLocalControl(bool held) {
    if (held == localControl) return;
    if (held) reclaimLocalControl();
    else transition({}, false, "local_released");
}

void InstrumentServer::reclaimLocalControl() {
    if (localControl && owner.isEmpty()) return;
    const bool stop = !owner.isEmpty();
    transition({}, true, "local_preempt");
    if (stop) Q_EMIT stopRequested("local_preempt");
}

void InstrumentServer::emergencyStop() {
    transition({}, true, "emergency_stop");
    Q_EMIT stopRequested("emergency_stop");
}

void InstrumentServer::publish(const QString &event, const QJsonObject &payload) {
    QJsonObject msg{{"version", kApiVersion}, {"event", event}, {"seq", ++seq}, {"data", payload}};
    for (auto socket : peers.keys()) {
        auto peer = peers.value(socket);
        if (!peer.data && !peer.session.isEmpty() && !peer.expiry.hasExpired() && peer.events.contains(event))
            send(socket, msg);
    }
}
void InstrumentServer::appendSample(const QJsonObject &sample) {
    store.AppendSamplingEvent(config.streams.sample, sample);
}
void InstrumentServer::appendTaskPoint(const QString &taskId, QJsonObject point) {
    point.insert("taskId", taskId);
    store.AppendTaskEvent(taskId, config.streams.task, point);
}
} // namespace benchtop
