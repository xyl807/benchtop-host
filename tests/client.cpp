#include <InstrumentClient/InstrumentClient.h>
#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QProcess>
using namespace benchtop;

template <class Predicate> bool waitFor(Predicate predicate) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate() && timer.elapsed() < 2500) {
        QCoreApplication::processEvents();
        QThread::msleep(2);
    }
    return predicate();
}
#define CHECK(expr)                                                                                     \
    do {                                                                                                \
        if (!(expr)) {                                                                                  \
            qCritical() << "failed at" << __LINE__ << #expr;                                            \
            return 1;                                                                                   \
        }                                                                                               \
    } while (false)
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    CHECK(argc == 2);
    QProcess child;
    child.setProcessChannelMode(QProcess::ForwardedErrorChannel);
    child.start(app.arguments().at(1), QStringList{});
    CHECK(child.waitForReadyRead(2000));
    ClientConfig cfg;
    cfg.port = child.readLine().trimmed().toUShort();
    CHECK(cfg.port);
    cfg.dataPort = 1;
    cfg.streams = {"eight.sample", "eight.point"};
    cfg.dataPullIntervalMs = 40;
    cfg.heartbeatIntervalMs = 500;
    cfg.autoReconnect = false;
    InstrumentClient invalid;
    bool denied = false;
    QObject::connect(&invalid, &InstrumentClient::traceRecorded,
                     [&](QString method, int, bool ok, QString code) {
                         if (method == "session.login" && !ok && code == "UNAUTHORIZED")
                             denied = true;
                     });
    invalid.configure(cfg);
    invalid.start();
    CHECK(waitFor([&] { return denied; }));
    invalid.stop();
    cfg.token = "test-only";
    InstrumentClient client, second;
    bool sample = false, ordered = true, finished = false;
    int count = 0, beats = 0;
    QObject::connect(&client, &InstrumentClient::traceRecorded,
                     [&](QString method, int, bool ok, QString) {
                         if (method == "session.heartbeat" && ok)
                             ++beats;
                     });
    QObject::connect(&client, &InstrumentClient::eventReceived,
                     [&](QString event, qint64, QJsonObject data) {
                         if (event == "eight.sample")
                             sample = data.value("channels").toArray().size() == 8;
                         if (event == "eight.point") {
                             ordered &= data.value("index").toInt(-1) == count;
                             ++count;
                         }
                         if (event == "task.finished") {
                             ordered &= count == 405;
                             finished = true;
                         }
                     });
    for (auto c : {&client, &second}) {
        c->configure(cfg);
        c->start();
        CHECK(waitFor([&] { return c->phase() == ConnectionPhase::ReadOnly; }));
    }
    CHECK(waitFor([&] { return sample && client.lastState().value("instrumentState") == "idle"; }));
    auto call = [](InstrumentClient &c, QString method) {
        QString outcome;
        c.callAsync(method, {}, [&](const ApiCallResult &r) {
            outcome = r.ok ? "ok" : r.error.value("code").toString();
        });
        if (!waitFor([&] { return !outcome.isEmpty(); }))
            qFatal("request timeout");
        return outcome;
    };
    auto start = [](InstrumentClient &c, int points) {
        QString outcome;
        c.sendCommand("eight.start", {{"points", points}}, [&](const ApiCallResult &r) {
            outcome = r.ok ? r.result.value("taskId").toString() : r.error.value("code").toString();
        });
        if (!waitFor([&] { return !outcome.isEmpty(); }))
            qFatal("command timeout");
        return outcome;
    };
    CHECK(start(client, 405) == "NO_WRITE_PRIVILEGE");
    CHECK(call(client, "control.acquire") == "ok");
    CHECK(call(second, "control.acquire") == "LEASE_DENIED");
    CHECK(start(second, 405) == "NO_WRITE_PRIVILEGE");
    CHECK(call(client, "eight.start") == "METHOD_NOT_FOUND");
    CHECK(start(client, 0) == "INVALID_PARAM");
    CHECK(start(client, 405) == "t1");
    CHECK(waitFor([&] { return finished && beats >= 2; }));
    CHECK(ordered && count == 405);
    CHECK(call(second, "mock.local") == "ok");
    CHECK(waitFor([&] { return client.phase() == ConnectionPhase::ReadOnly; }));
    CHECK(call(client, "control.acquire") == "LOCAL_CONTROL_HELD");
    client.stop();
    second.stop();
    child.terminate();
    child.waitForFinished();
    return 0;
}
