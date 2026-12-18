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
    CHECK(argc == 3);
    InstrumentServer server;
    ServerConfig sc;
    sc.token = "test-only";
    sc.port = sc.dataPort = 0;
    sc.serialEnabled = true;
    sc.serial.portName = argv[1];
    sc.serial.maxFrameBytes = 1024;
    sc.heartbeatTimeoutMs = 1500;
    sc.streams = {"eight.sample", "eight.point"};
    int calls = 0;
    CHECK(server.registerCommand("eight.start", [&](const QJsonObject &) {
        ++calls;
        for (int i = 0; i < 60; ++i)
            server.appendTaskPoint("run", {{"index", i}, {"pad", QString(150, 'x')}});
        QTimer::singleShot(50, &server, [&] { server.publish("task.finished", {{"taskId", "run"}}); });
        return Reply{{{"state", "running"}, {"taskId", "run"}}, {}};
    }));
    CHECK(server.listen(sc));
    server.appendSample({{"a", 42}});
    ClientConfig cc;
    cc.token = sc.token;
    cc.port = server.port();
    cc.streams = sc.streams;
    cc.heartbeatIntervalMs = 500;
    cc.dataPullIntervalMs = 40;
    InstrumentClient tcp, uart;
    tcp.configure(cc);
    tcp.start();
    cc.transport = TransportType::Serial;
    cc.serial = sc.serial;
    cc.serial.portName = argv[2];
    cc.reconnectInitialMs = 100;
    {
        InstrumentClient invalid;
        auto bad = cc;
        bad.token = "incorrect";
        bool rejected = false;
        QObject::connect(&invalid, &InstrumentClient::traceRecorded,
                         [&](QString method, int, bool ok, QString code) {
                             if (method == "session.login" && !ok && code == "UNAUTHORIZED")
                                 rejected = true;
                         });
        invalid.configure(bad);
        invalid.start();
        CHECK(waitFor([&] { return rejected; }));
        invalid.stop();
    }
    uart.configure(cc);
    bool sample = false, terminal = false;
    int index = 0;
    QObject::connect(&uart, &InstrumentClient::eventReceived,
                     [&](QString event, qint64, QJsonObject msg) {
                         if (event == sc.streams.sample)
                             sample = msg["a"].toInt() == 42;
                         if (event == sc.streams.task)
                             CHECK(msg["index"].toInt() == index++);
                         if (event == "task.finished") {
                             CHECK(!msg["dataIncomplete"].toBool() && index == 60);
                             terminal = true;
                         }
                     });
    uart.start();
    auto readOnly = [&] { return uart.phase() == ConnectionPhase::ReadOnly; };
    CHECK(waitFor([&] { return readOnly() && tcp.phase() == ConnectionPhase::ReadOnly && sample; }));
    auto call = [](InstrumentClient &c, QString method, QJsonObject args = QJsonObject{}) {
        QString code;
        auto cb = [&](const ApiCallResult &r) { code = r.ok ? "OK" : r.error["code"].toString(); };
        if (method == "eight.start")
            c.sendCommand(method, args, cb);
        else
            c.callAsync(method, args, cb);
        CHECK(waitFor([&] { return !code.isEmpty(); }));
        return code;
    };
    CHECK(call(tcp, "control.acquire") == "OK");
    CHECK(call(uart, "control.acquire") == "LEASE_DENIED");
    CHECK(call(uart, "eight.start") == "NO_WRITE_PRIVILEGE" && calls == 0);
    CHECK(call(tcp, "control.release") == "OK");
    CHECK(call(uart, "control.acquire") == "OK");
    CHECK(call(tcp, "control.acquire") == "LEASE_DENIED");
    CHECK(call(uart, "eight.start", {{"huge", QString(2048, 'z')}}) == "SEND_FAILED");
    CHECK(call(uart, "eight.start") == "OK");
    CHECK(waitFor([&] { return terminal; }) && calls == 1);
    server.reclaimLocalControl();
    CHECK(waitFor(readOnly));
    server.setLocalControl(false);
    CHECK(call(uart, "control.acquire") == "OK");
    uart.stop();
    CHECK(waitFor([&] { return !server.controlState()["remoteControlActive"].toBool(); }));
    tcp.stop();
    server.close();
    sc.tcpEnabled = false;
    CHECK(server.listen(sc));
    uart.start();
    CHECK(waitFor(readOnly));
    CHECK(call(uart, "control.acquire") == "OK");
    bool disconnected = false;
    QObject::connect(&uart, &InstrumentClient::connectedChanged, [&](bool connected) {
        if (!connected)
            disconnected = true;
    });
    // No physical disconnect on the client side when a UART server restarts.
    server.close();
    CHECK(server.listen(sc));
    CHECK(waitFor([&] { return disconnected && readOnly(); }, 6000));
    CHECK(call(uart, "eight.start") == "NO_WRITE_PRIVILEGE" && calls == 1);
    uart.stop();
    server.close();

    // Simulate a silent peer: the UART remains open, but no heartbeat arrives in time.
    sc.heartbeatTimeoutMs = 800;
    cc.heartbeatIntervalMs = 3000;
    cc.dataPlaneEnabled = false;
    bool expired = false;
    QObject::connect(&server, &InstrumentServer::stopRequested, [&](QString reason) {
        if (reason == "heartbeat_timeout" || reason == "lease_expired")
            expired = true;
    });
    CHECK(server.listen(sc));
    uart.configure(cc);
    uart.start();
    CHECK(waitFor(readOnly));
    CHECK(call(uart, "control.acquire") == "OK");
    CHECK(waitFor([&] { return expired && !server.controlState()["remoteControlActive"].toBool(); }));
    uart.stop();
    server.close();
}
