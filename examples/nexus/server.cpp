#include "options.h"
#include <InstrumentServer/InstrumentServer.h>
#include <QCoreApplication>
#include <QDebug>
#include <QTimer>
#include <QUuid>

using namespace benchtop;

// Generic loopback demo. Run server --reclaim to demonstrate local takeover.
class DemoServer {
    QString taskId;
    int count = 0;
    int total = 0;
    int sample = 0;
    bool fail = false;
    QTimer sampler, producer;
    InstrumentServer server;

    QJsonObject state() const {
        return {{"state", taskId.isEmpty() ? "idle" : "running"}, {"taskId", taskId}};
    }

    Reply startTask(const QJsonObject &args) {
        if (!taskId.isEmpty())
            return Reply::failure("INSTRUMENT_BUSY", "task in progress");
        const int points = args.value("points").toInt();
        if (points < 1 || points > 1000 || (args.contains("fail") && !args["fail"].isBool()))
            return Reply::failure("INVALID_PARAM", "expected 1..1000 points and optional boolean fail");
        taskId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        total = points;
        count = 0;
        fail = args.value("fail").toBool();
        producer.start(200);
        server.publish("state.changed", state());
        return Reply{state(), {}}; // running + taskId starts the SDK's automatic data pulls.
    }

    void finish(const QString &reason = {}) {
        if (taskId.isEmpty())
            return;
        producer.stop();
        const QString id = taskId;
        taskId.clear();
        server.publish(reason.isEmpty() ? "task.finished" : "task.failed",
                       {{"taskId", id}, {"count", count}, {"reason", reason}});
        server.publish("state.changed", state());
        // Keep the last page available while clients drain it.
        QTimer::singleShot(30000, &server, [this, id] { server.clearTask(id); });
    }

    void produce(bool reclaim) {
        // A burst larger than the client's 200-point page demonstrates pagination.
        const int end = qMin(count + 205, total);
        while (count < end) {
            server.appendTaskPoint(taskId, {{"index", count}, {"value", count * 2}});
            ++count;
        }
        server.publish("task.progress", {{"taskId", taskId}, {"count", count}, {"total", total}});
        if (reclaim) {
            server.reclaimLocalControl();
            QTimer::singleShot(1500, &server, [this] { server.setLocalControl(false); });
        } else if (fail) {
            finish("demo_failure");
        } else if (count == total) {
            finish();
        }
    }

public:
    bool listen(ServerConfig config, bool reclaim, bool trace) {
        config.token = qEnvironmentVariable("BENCHTOP_DEMO_TOKEN");
        config.deviceInfo = {{"deviceModel", "Loopback demo"}};
        config.streams = {"demo.sample", "demo.point"};
        config.capabilities << "instrument.getState" << "demo.sample" << "demo.point" << "demo.notice";

        // The signals carry raw credentials. Only print metadata, never params or bodies.
        if (trace) {
            QObject::connect(&server, &InstrumentServer::requestReceived, &server,
                             [](const QString &id, const QString &method, const QJsonObject &) {
                qInfo() << "[REQUEST]" << id << method;
            });
            QObject::connect(&server, &InstrumentServer::responseSent, &server,
                             [](const QString &method, const QJsonObject &reply, qint64 ms) {
                qInfo() << "[RESPONSE]" << reply.value("id").toString() << method
                        << reply.value("ok").toBool() << ms << "ms";
            });
            QObject::connect(&server, &InstrumentServer::eventSent, &server, [](const QJsonObject &event) {
                qInfo() << "[EVENT]" << event.value("event").toString() << event.value("seq").toDouble();
            });
        }
        QObject::connect(&sampler, &QTimer::timeout, &server, [this] {
            server.appendSample({{"sampleNo", ++sample}});
        });
        QObject::connect(&producer, &QTimer::timeout, &server, [this, reclaim] { produce(reclaim); });
        QObject::connect(&server, &InstrumentServer::stopRequested, &server,
                         [this](const QString &reason) { finish(reason); });
        QObject::connect(&server, &InstrumentServer::controlChanged, &server,
                         [this](const QJsonObject &control) {
            const auto reason = control.value("reason").toString();
            qInfo() << "control" << reason;
            // This demo also cancels on explicit release, logout or lost TCP owner.
            if (reason == "release" || reason == "logout" || reason == "disconnect")
                finish(reason);
        });

        if (!server.registerMethod("instrument.getState", InstrumentServer::Access::Read,
                                   [this](const QJsonObject &) { return Reply{state(), {}}; }) ||
            !server.registerCommand("demo.echo", [this](const QJsonObject &args) {
                server.publish("demo.notice", args);
                return Reply{args, {}};
            }) ||
            !server.registerCommand("demo.start", [this](const QJsonObject &args) {
                return startTask(args);
            }) ||
            !server.registerCommand("demo.stop", [this](const QJsonObject &args) {
                if (taskId.isEmpty() || args.value("taskId").toString() != taskId)
                    return Reply::failure("INVALID_PARAM", "expected active taskId");
                finish("stopped");
                return Reply{{{"stopped", true}}, {}};
            }) || !server.listen(config))
            return false;
        sampler.start(250);
        if (config.tcpEnabled)
            qInfo().noquote() << "TCP" << config.address.toString() << server.port() << server.dataPort();
        if (config.serialEnabled)
            qInfo().noquote() << "Serial" << config.serial.portName << config.serial.baudRate;
        return true;
    }
};

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QCommandLineParser cli;
    cli.setApplicationDescription("Set BENCHTOP_DEMO_TOKEN. Use port 0 for an ephemeral server port.");
    demo::addTransportOptions(cli);
    cli.addOption({"bind", "TCP listen address.", "address", "127.0.0.1"});
    cli.addOption({"data-port", "TCP data port.", "port", "9001"});
    cli.addOption({"also-tcp", "Keep TCP enabled alongside --serial."});
    cli.addOption({"reclaim", "Preempt the remote owner after the first batch."});
    cli.addOption({"trace", "Print request, reply and event metadata."});
    ServerConfig config;
    if (!demo::parse(cli, config.port, config.serial))
        return 1;
    config.serialEnabled = cli.isSet("serial");
    config.tcpEnabled = !config.serialEnabled || cli.isSet("also-tcp");
    bool ok = false;
    config.dataPort = cli.value("data-port").toUShort(&ok);
    if (!ok || !config.address.setAddress(cli.value("bind")) ||
        (config.port && config.port == config.dataPort) ||
        (cli.isSet("also-tcp") && !config.serialEnabled) ||
        (!config.tcpEnabled && (cli.isSet("bind") || cli.isSet("port") || cli.isSet("data-port")))) {
        qCritical() << "Check the TCP address, distinct ports and --also-tcp. See --help";
        return 1;
    }
    DemoServer demo;
    if (!demo.listen(config, cli.isSet("reclaim"), cli.isSet("trace"))) {
        qCritical() << "Cannot listen. Check ports, serial support, permissions and device name.";
        return 1;
    }
    return app.exec();
}
