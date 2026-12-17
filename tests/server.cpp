#include <InstrumentServer/InstrumentServer.h>
#include <QCoreApplication>
#include <QTextStream>
using namespace benchtop;
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    InstrumentServer server;
    ServerConfig config;
    config.port = config.dataPort = 0;
    config.token = "test-only";
    config.streams = {"eight.sample", "eight.point"};
    config.deviceInfo = {{"deviceModel", "mock-8w"}};
    config.capabilities << "eight.read";
    using Access = InstrumentServer::Access;
    server.registerMethod("instrument.getState", Access::Read,
                          [](const QJsonObject &) { return Reply{{{"instrumentState", "idle"}}, {}}; });
    if (!server.registerCommand("eight.start", [&](const QJsonObject &args) {
        if (args.value("points").toInt() != 405)
            return Reply::failure("INVALID_PARAM", "expected 405 points");
        QTimer::singleShot(15, &server, [&] {
            for (int i = 0; i < 405; i++)
                server.appendTaskPoint("t1", {{"index", i}});
            server.publish("task.finished", {{"taskId", "t1"}});
        });
        return Reply{{{"taskId", "t1"}, {"state", "running"}}, {}};
    }))
        return 1;
    server.registerMethod("mock.local", Access::Read, [&](const QJsonObject &) {
        server.setLocalControl(true);
        return Reply{};
    });
    if (!server.listen(config))
        return 1;
    server.appendSample({{"channels", QJsonArray{1, 2, 3, 4, 5, 6, 7, 8}}});
    QTextStream output(stdout);
    output << server.port() << '\n';
    output.flush();
    QTimer::singleShot(12000, &app, &QCoreApplication::quit);
    return app.exec();
}
