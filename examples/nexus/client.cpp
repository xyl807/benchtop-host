#include "options.h"
#include <InstrumentClient/TrafficLogger.h>
#include <InstrumentClient/InstrumentClient.h>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QJsonArray>
#include <QTimer>

using namespace benchtop;

// Start server first. Run a second client --observe to watch without taking control.
class DemoClient {
    static constexpr int Points = 615;
    const QString mode;
    QString taskId;
    bool started = false, subscribed = false, sampled = false, notice = false;
    bool stopSent = false, stopConfirmed = false, terminal = false;
    int received = 0;
    InstrumentClient client;

    static void error(const QString &where, const QJsonObject &detail = {}) {
        qCritical() << where << detail;
        QCoreApplication::exit(1);
    }

    // Read-only requests use callAsync. The SDK also fetches device info on login.
    void discover() {
        client.callAsync("system.getCapabilities", {}, [this](const ApiCallResult &r) {
            if (!r.ok)
                return error("capabilities", r.error);
            qInfo() << "capabilities" << r.result;
            const auto commands = r.result.value("commands").toArray();
            if (mode != "--observe" && (!commands.contains("demo.echo") ||
                !commands.contains("demo.start") || !commands.contains("demo.stop")))
                return error("Expected the demo server");
            subscribe();
        });
        client.callAsync("instrument.getState", {}, [](const ApiCallResult &r) {
            if (!r.ok)
                return error("state", r.error);
            qInfo() << "state" << r.result;
        });
        client.callAsync("control.getState", {}, [](const ApiCallResult &r) {
            if (!r.ok)
                return error("control state", r.error);
            qInfo() << "control" << r.result;
        });
    }

    void subscribe() {
        // Task and control events are subscribed by default. Add a product event.
        client.callAsync("event.subscribe", {{"events", QJsonArray{"demo.notice"}}},
                         [this](const ApiCallResult &r) {
            if (!r.ok)
                return error("subscribe", r.error);
            subscribed = true;
            acquireWhenReady();
        });
    }

    void acquireWhenReady() {
        if (mode == "--observe" || started || !subscribed || !sampled)
            return;
        started = true;
        client.callAsync("control.acquire", {}, [this](const ApiCallResult &r) {
            if (!r.ok || !r.result.value("controlGranted").toBool())
                return error("control denied", r.error);
            client.sendCommand("demo.echo", {{"message", "hello"}}, [this](const ApiCallResult &echo) {
                if (!echo.ok || echo.result.value("message").toString() != "hello")
                    return error("echo", echo.error);
                qInfo() << echo.result;
                startTask();
            });
        });
    }

    void startTask() {
        client.sendCommand("demo.start", {{"points", Points}, {"fail", mode == "--fail"}},
                           [this](const ApiCallResult &r) {
            taskId = r.result.value("taskId").toString();
            if (!r.ok || taskId.isEmpty() || r.result.value("state").toString() != "running")
                return error("start", r.error);
            qInfo() << "accepted" << taskId;
        });
    }

    void onEvent(const QString &name, const QJsonObject &data) {
        if (name == "demo.sample") {
            if (!sampled) {
                qInfo() << "sample" << data;
                sampled = true;
                acquireWhenReady();
            }
            return;
        }
        if (name == "demo.notice")
            notice = data.value("message").toString() == "hello";
        if (name != "demo.point")
            qInfo() << name << data;
        if (taskId.isEmpty() || data.value("taskId").toString() != taskId)
            return;
        if (name == "demo.point") {
            if (data.value("index").toInt(-1) != received || data.value("value").toInt(-1) != received * 2)
                return error("missing, duplicate or incorrect point", data);
            ++received;
        } else if (name == "task.progress" && mode == "--stop" && !stopSent) {
            stopSent = true;
            client.sendCommand("demo.stop", {{"taskId", taskId}}, [this](const ApiCallResult &r) {
                if (!r.ok || !r.result.value("stopped").toBool())
                    return error("stop", r.error);
                stopConfirmed = true;
                complete();
            });
        } else if (name == "task.finished" || name == "task.failed") {
            // The SDK drains the final data page before delivering the terminal event.
            const QString reason = data.value("reason").toString();
            if (!notice || data.value("dataIncomplete").toBool() || received == 0 ||
                received != data.value("count").toInt() ||
                (mode.isEmpty() && (name != "task.finished" || received != Points)) ||
                (!mode.isEmpty() && name != "task.failed") ||
                (mode == "--stop" && reason != "stopped") ||
                (mode == "--fail" && reason != "demo_failure") ||
                (mode == "--reclaim" && reason != "local_preempt"))
                return error("unexpected terminal event or incomplete data", data);
            terminal = true;
            complete();
        }
    }

    void complete() {
        // The stop reply and final data page may arrive in either order.
        if (!terminal || (mode == "--stop" && !stopConfirmed))
            return;
        qInfo() << "verified points" << received;
        client.callAsync("event.unsubscribe", {{"events", QJsonArray{"demo.notice"}}},
                         [this](const ApiCallResult &r) {
            if (!r.ok)
                return error("unsubscribe", r.error);
            if (mode == "--reclaim")
                return QCoreApplication::quit(); // The server already revoked the lease.
            client.callAsync("control.release", {}, [](const ApiCallResult &release) {
                if (!release.ok)
                    return error("release", release.error);
                qInfo() << "control.release ok";
                QCoreApplication::quit();
            });
        });
    }

public:
    explicit DemoClient(const QString &scenario) : mode(scenario) {}

    int run(QCoreApplication &app, ClientConfig config) {
        config.token = qEnvironmentVariable("BENCHTOP_DEMO_TOKEN");
        config.streams = {"demo.sample", "demo.point"};
        config.dataPullIntervalMs = 50;
        config.autoReconnect = mode == "--observe";
        config.reconnectInitialMs = 500; // Keep the observer demo responsive across a server restart.
        const bool serial = config.transport == TransportType::Serial;
        // Allow the serial link time to drain multiple 4 KiB pages.
        if (serial)
            config.requestTimeoutMs = 30000;
        QObject::connect(&client, &InstrumentClient::traceRecorded, &client,
                         [](const QString &method, int, bool ok, const QString &code) {
            if (!ok && method == "session.login")
                error("Login failed: " + code);
        });
        QObject::connect(&client, &InstrumentClient::deviceInfoReceived, &client,
                         [](const QJsonObject &info, bool ok) { if (ok) qInfo() << "device" << info; });
        QObject::connect(&client, &InstrumentClient::phaseChanged, &client, [this](ConnectionPhase phase) {
            if (phase == ConnectionPhase::ReadOnly && !started && !subscribed)
                discover();
            if (phase == ConnectionPhase::Disconnected || phase == ConnectionPhase::Reconnecting)
                subscribed = sampled = false;
        });
        QObject::connect(&client, &InstrumentClient::eventReceived, &client,
                         [this](const QString &name, qint64, const QJsonObject &data) { onEvent(name, data); });
        if (mode != "--observe")
            QTimer::singleShot(serial ? 45000 : 10000, &client, [] { error("Timeout: check link and token"); });
        client.configure(config);
        client.start();
        const int result = app.exec();
        client.stop();
        return result;
    }
};

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QCommandLineParser cli;
    cli.setApplicationDescription("Set BENCHTOP_DEMO_TOKEN. Default: verify 615 demo points.");
    demo::addTransportOptions(cli);
    cli.addOption({"host", "TCP server address.", "host", "127.0.0.1"});
    cli.addOption({"observe", "Read only, reconnect on link loss. Ctrl+C to exit."});
    cli.addOption({"stop", "Stop the task after the first progress event."});
    cli.addOption({"fail", "Ask the server to simulate a task failure."});
    cli.addOption({"reclaim", "Expect server --reclaim to take back control."});
    cli.addOption({"log-dir", "Write SDK traffic and heartbeat logs here.", "directory"});
    ClientConfig config;
    if (!demo::parse(cli, config.port, config.serial))
        return 1;
    config.host = cli.value("host").trimmed();
    if (cli.isSet("serial"))
        config.transport = TransportType::Serial;
    if (!config.port || config.host.isEmpty() ||
        (cli.isSet("serial") && (cli.isSet("host") || cli.isSet("port")))) {
        qCritical() << "Use either --host <address> --port <1..65535> or --serial <device>";
        return 1;
    }
    QString mode;
    for (const auto &option : {"observe", "stop", "fail", "reclaim"}) {
        if (!cli.isSet(option))
            continue;
        if (!mode.isEmpty()) {
            qCritical() << "Choose only one scenario";
            return 1;
        }
        mode = QStringLiteral("--") + option;
    }
    if (cli.isSet("log-dir")) {
        const auto dir = cli.value("log-dir").trimmed();
        if (dir.isEmpty() || !QDir().mkpath(dir)) {
            qCritical() << "Cannot create log directory";
            return 1;
        }
        TrafficLogger::instance().configure(dir);
    }
    return DemoClient(mode).run(app, config);
}
