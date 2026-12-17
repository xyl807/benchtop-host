#include <InstrumentClient/InstrumentClient.h>
#include <InstrumentServer/InstrumentServer.h>
#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>

using namespace benchtop;
template <class F> bool waitFor(F predicate, int timeout = 3500) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (!predicate() && elapsed.elapsed() < timeout) {
        QCoreApplication::processEvents();
        QThread::msleep(2);
    }
    return predicate();
}
#define CHECK(condition)                                                                                \
    do {                                                                                                \
        if (!(condition))                                                                               \
            qFatal("Failed at line %d: %s", __LINE__, #condition);                                      \
    } while (false)

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QStringList stops;
    QStringList reasons;
    InstrumentServer server;
    auto noop = [](const QJsonObject &) { return Reply{}; };
    CHECK(!server.registerMethod("instrument.command", InstrumentServer::Access::Read, noop));
    CHECK(!server.registerCommand(" ", noop));
    CHECK(!server.registerCommand("test.empty", {}));
    CHECK(server.registerCommand("test.stop", noop));
    CHECK(!server.registerCommand("test.stop", noop));
    CHECK(server.registerCommand("test.start", noop));
    ServerConfig cfg;
    cfg.token = "test-only";
    cfg.port = cfg.dataPort = 0;
    cfg.heartbeatTimeoutMs = 1200;
    QObject::connect(&server, &InstrumentServer::stopRequested,
                     [&](const QString &reason) { stops.append(reason); });
    QObject::connect(&server, &InstrumentServer::controlChanged, [&](const QJsonObject &s) {
        CHECK(!s.contains("sessionId"));
        CHECK(s["remoteControlActive"] == s["localWriteLocked"]);
        reasons.append(s["reason"].toString());
    });
    server.setControlAvailable(false);
    CHECK(server.listen(cfg));
    cfg.port = server.port();
    ClientConfig cc;
    cc.token = cfg.token;
    cc.port = cfg.port;
    cc.reconnectInitialMs = 100;
    cc.heartbeatIntervalMs = 500;
    InstrumentClient client;
    int logins = 0;
    QObject::connect(&client, &InstrumentClient::deviceInfoReceived, [&](const QJsonObject &, bool ok) {
        if (ok)
            ++logins;
    });
    client.configure(cc);
    client.start();
    auto readOnly = [&] { return client.phase() == ConnectionPhase::ReadOnly; };
    CHECK(waitFor(readOnly));
    auto call = [&](const QString &method) {
        QString outcome;
        client.callAsync(method, {}, [&](const ApiCallResult &r) {
            outcome = r.ok ? "OK" : r.error.value("code").toString();
        });
        CHECK(waitFor([&] { return !outcome.isEmpty(); }));
        return outcome;
    };
    CHECK(call("control.acquire") == "INSTRUMENT_BUSY");
    server.setControlAvailable(true);
    CHECK(call("control.acquire") == "OK");
    CHECK(call("control.acquire") == "OK");
    CHECK(reasons.count("acquired") == 1);
    server.reclaimLocalControl();
    server.reclaimLocalControl();
    CHECK(waitFor(readOnly));
    CHECK(stops == QStringList{"local_preempt"});
    CHECK(call("control.acquire") == "LOCAL_CONTROL_HELD");
    server.setLocalControl(false);
    CHECK(call("control.acquire") == "OK");
    server.emergencyStop();
    CHECK(waitFor(readOnly));
    CHECK(stops.size() == 2 && stops.last() == "emergency_stop");
    // Reconnect while the local hold is still in force. Never replay a grant.
    server.close();
    CHECK(server.listen(cfg));
    CHECK(waitFor([&] { return logins == 2 && readOnly(); }));
    CHECK(call("control.acquire") == "LOCAL_CONTROL_HELD");
    server.setLocalControl(false);
    CHECK(call("control.acquire") == "OK");
    server.close();
    CHECK(server.listen(cfg));
    CHECK(waitFor([&] { return logins == 3 && readOnly(); }));
    CHECK(call("control.lease.renew") == "LEASE_INVALID");
    CHECK(stops.size() == 2);
    client.stop();

    // Keep the session alive without renewing its lease, then let both time out.
    cc.autoReconnect = false;
    cc.heartbeatIntervalMs = 5000;
    for (bool keepSession : {true, false}) {
        client.configure(cc);
        client.start();
        CHECK(waitFor(readOnly));
        CHECK(call("control.acquire") == "OK");
        QTimer heartbeat;
        QObject::connect(&heartbeat, &QTimer::timeout,
                         [&] { client.callAsync("session.heartbeat", {}, {}); });
        if (keepSession)
            heartbeat.start(300);
        const QString expected = keepSession ? "lease_expired" : "heartbeat_timeout";
        CHECK(waitFor([&] { return stops.last() == expected; }));
        CHECK(stops.count(expected) == 1);
        CHECK(!server.controlState().value("remoteControlActive").toBool());
        if (keepSession)
            CHECK(waitFor(readOnly));
        else
            CHECK(waitFor([&] { return !client.isConnected(); }));
        client.stop();
    }
    return 0;
}
