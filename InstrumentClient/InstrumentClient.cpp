#include "InstrumentClient.h"
#include "ClientWorker.h"

namespace benchtop {

namespace {

const QStringList kDefaultEvents = {
    QStringLiteral("state.changed"), QStringLiteral("alarm.changed"), QStringLiteral("control.changed"),
    QStringLiteral("task.progress"), QStringLiteral("task.finished"), QStringLiteral("task.failed"),
};

} // namespace

InstrumentClient::InstrumentClient(QObject *parent) : QObject(parent) {
    qRegisterMetaType<benchtop::ConnectionPhase>("benchtop::ConnectionPhase");
    qRegisterMetaType<benchtop::ApiCallResult>("benchtop::ApiCallResult");
}

InstrumentClient::~InstrumentClient() { stop(); }

void InstrumentClient::configure(const ClientConfig &config) {
    m_config = config;
    if (m_worker != nullptr) {
        QMetaObject::invokeMethod(
            m_worker, [worker = m_worker, config]() { worker->setConfig(config); },
            Qt::QueuedConnection);
    }
}

void InstrumentClient::start() {
    if (m_ioThread != nullptr) {
        return;
    }
    if (!m_config.enabled) {
        return;
    }

    m_ioThread = new QThread(this);
    m_worker = new ClientWorker(m_config);
    m_worker->moveToThread(m_ioThread);

    connect(m_ioThread, &QThread::started, m_worker, &ClientWorker::initializeOnThread);
    connect(m_ioThread, &QThread::started, m_worker, &ClientWorker::connectToHost);
    connect(m_worker, &ClientWorker::connectedChanged, this,
            &InstrumentClient::onWorkerConnectedChanged);
    connect(m_worker, &ClientWorker::phaseChanged, this, &InstrumentClient::onWorkerPhaseChanged);
    connect(m_worker, &ClientWorker::responseReady, this, &InstrumentClient::onWorkerResponseReady);
    connect(m_worker, &ClientWorker::deviceInfoReceived, this, &InstrumentClient::onWorkerDeviceInfo);
    connect(m_worker, &ClientWorker::eventReceived, this, &InstrumentClient::onWorkerEventReceived);
    connect(m_worker, &ClientWorker::traceRecorded, this, &InstrumentClient::traceRecorded);

    connect(m_ioThread, &QThread::finished, m_worker, &QObject::deleteLater);
    m_ioThread->start();
    subscribeDefaultEvents();
}

void InstrumentClient::stop() {
    m_lastState = {};
    if (m_worker)
        disconnect(m_worker, nullptr, this, nullptr);
    if (m_worker != nullptr) {
        QMetaObject::invokeMethod(m_worker, &ClientWorker::disconnectFromHost,
                                  Qt::BlockingQueuedConnection);
    }
    if (m_ioThread != nullptr) {
        m_ioThread->quit();
        m_ioThread->wait();
        delete m_ioThread;
        m_connected = false;
        m_phase = ConnectionPhase::Disconnected;
    }
    m_worker = nullptr;
    m_ioThread = nullptr;
    m_callbacks.clear();
}

void InstrumentClient::subscribeDefaultEvents() {
    if (m_worker == nullptr) {
        return;
    }
    QMetaObject::invokeMethod(
        m_worker, [this]() { m_worker->subscribeEvents(kDefaultEvents); }, Qt::QueuedConnection);
}

void InstrumentClient::sendCommand(const QString &command, const QJsonObject &args, Callback callback,
                                   int timeoutMs) {
    callAsync(kCommandMethod, {{"command", command}, {"args", args}}, std::move(callback), timeoutMs);
}

void InstrumentClient::callAsync(const QString &method, const QJsonObject &params, Callback callback,
                                 int timeoutMs) {
    if (!m_worker || (m_phase != ConnectionPhase::Ready && m_phase != ConnectionPhase::ReadOnly)) {
        ApiCallResult result;
        result.ok = false;
        result.error =
            makeErrorObject(QStringLiteral("INSTRUMENT_NOT_CONNECTED"),
                            QStringLiteral("client not started"), true, QStringLiteral("start_client"));
        if (callback) {
            callback(result);
        }
        return;
    }

    const QString canonicalMethod = method.trimmed();
    const QString requestId = nextRequestId();
    if (callback) {
        m_callbacks.insert(requestId, std::move(callback));
    }

    const bool isWrite = canonicalMethod == kCommandMethod;
    const int effectiveTimeout = timeoutMs > 0 ? timeoutMs : m_config.requestTimeoutMs;
    QMetaObject::invokeMethod(
        m_worker,
        [this, requestId, canonicalMethod, params, effectiveTimeout, isWrite]() {
            m_worker->sendRequest(requestId, canonicalMethod, params, effectiveTimeout, isWrite);
        },
        Qt::QueuedConnection);
}

void InstrumentClient::onWorkerConnectedChanged(bool connected) {
    m_connected = connected;
    if (!connected) {
        m_lastState = {};
        emit stateUpdated(m_lastState);
    }
    emit connectedChanged(connected);
}

void InstrumentClient::onWorkerPhaseChanged(ConnectionPhase phase) {
    m_phase = phase;
    emit phaseChanged(phase);
}

void InstrumentClient::onWorkerResponseReady(const ApiCallResult &result) {
    if (result.ok && result.result.contains(QStringLiteral("instrumentState"))) {
        m_lastState = result.result;
        emit stateUpdated(m_lastState);
    }
    dispatchCallback(result);
}

void InstrumentClient::onWorkerDeviceInfo(const QJsonObject &info, bool ok) {
    emit deviceInfoReceived(info, ok);
}

void InstrumentClient::onWorkerEventReceived(const QString &eventName, qint64 seq,
                                             const QJsonObject &data) {
    Q_UNUSED(seq)
    const QString canonicalEvent = eventName.trimmed();
    if (canonicalEvent == QStringLiteral("state.changed")) {
        m_lastState = data;
        emit stateUpdated(m_lastState);
    }
    emit eventReceived(canonicalEvent, seq, data);
}

void InstrumentClient::dispatchCallback(const ApiCallResult &result) {
    const Callback callback = m_callbacks.take(result.requestId);
    if (callback) {
        callback(result);
    }
}

QString InstrumentClient::nextRequestId() { return QStringLiteral("cli-%1").arg(++m_requestCounter); }

} // namespace benchtop
