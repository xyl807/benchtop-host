#include "Transport.h"
#ifdef BENCHTOP_HAS_SERIAL
#include <InstrumentProtocol/SerialFrameCodec.h>
#include <InstrumentProtocol/Protocol.h>
#include <QSerialPort>
#include <QSerialPortInfo>
#include <QQueue>
#include <QTimer>
#include <QDebug>

namespace benchtop {
namespace {
class SerialTransport final : public Transport {
    const SerialConfig cfg;
    QSerialPort port;
    QTimer gap;
    QByteArray input, current;
    QQueue<QByteArray> controlQueue, dataQueue;
    bool online = false;
    int queued = 0;
    quint64 generation = 0;

    QString resolvePort() const {
        if (cfg.vendorId < 0 && cfg.productId < 0 && cfg.serialNumber.isEmpty())
            return cfg.portName.trimmed();
        QString match;
        for (const auto &info : QSerialPortInfo::availablePorts()) {
            if (cfg.vendorId >= 0 &&
                (!info.hasVendorIdentifier() || info.vendorIdentifier() != cfg.vendorId))
                continue;
            if (cfg.productId >= 0 &&
                (!info.hasProductIdentifier() || info.productIdentifier() != cfg.productId))
                continue;
            if (!cfg.serialNumber.isEmpty() && info.serialNumber() != cfg.serialNumber)
                continue;
            if (!match.isEmpty())
                return {}; // Ambiguous USB identity: never choose arbitrarily.
            match = info.systemLocation();
        }
        return match;
    }
    void lost() {
        const auto epoch = generation;
        QTimer::singleShot(0, this, [this, epoch] {
            if (epoch == generation && online)
                close();
        });
    }
    void pump() {
        if (!online || port.bytesToWrite())
            return;
        if (current.isEmpty()) {
            if (queued == 0)
                return;
            current = (!controlQueue.isEmpty() ? controlQueue : dataQueue).dequeue();
        }
        const auto n = port.write(current);
        if (n <= 0) {
            lost();
            return;
        }
        current.remove(0, int(n));
        queued -= int(n);
    }
    void read() {
        input += port.readAll();
        QJsonObject frame;
        bool data = false;
        while (online && SerialFrameCodec::take(input, cfg.maxFrameBytes, frame, data)) {
            if (received)
                received(frame, data);
        }
        if (input.isEmpty())
            gap.stop();
        else
            gap.start();
    }
    bool configure() {
        const auto name = resolvePort();
        const auto parity = cfg.parity.toLower(), flow = cfg.flowControl.toLower();
        if (name.isEmpty() || cfg.baudRate <= 0 || cfg.dataBits != 8 ||
            (cfg.stopBits != 1 && cfg.stopBits != 2) ||
            (parity != "none" && parity != "even" && parity != "odd") ||
            (flow != "none" && flow != "hardware") || cfg.maxFrameBytes < 512 ||
            cfg.maxFrameBytes > kMaxFrameBytes)
            return false;
        port.setPortName(name);
        port.setReadBufferSize(cfg.maxFrameBytes + 10);
        return port.setBaudRate(cfg.baudRate) && port.setDataBits(QSerialPort::Data8) &&
               port.setParity(parity == "even"  ? QSerialPort::EvenParity
                              : parity == "odd" ? QSerialPort::OddParity
                                                : QSerialPort::NoParity) &&
               port.setStopBits(cfg.stopBits == 1 ? QSerialPort::OneStop : QSerialPort::TwoStop) &&
               port.setFlowControl(flow == "hardware" ? QSerialPort::HardwareControl
                                                      : QSerialPort::NoFlowControl) &&
               port.open(QIODevice::ReadWrite);
    }

  public:
    SerialTransport(QObject *parent, const SerialConfig &config) : Transport(parent), cfg(config) {
        gap.setSingleShot(true);
        gap.setInterval(1000);
        connect(&gap, &QTimer::timeout, this, [this] { input.clear(); });
        connect(&port, &QSerialPort::readyRead, this, [this] { read(); });
        connect(&port, &QSerialPort::bytesWritten, this, [this] { pump(); }, Qt::QueuedConnection);
        connect(&port, &QSerialPort::errorOccurred, this, [this](QSerialPort::SerialPortError error) {
            if (online &&
                (error == QSerialPort::ResourceError || error == QSerialPort::ReadError ||
                 error == QSerialPort::WriteError || error == QSerialPort::DeviceNotFoundError))
                lost();
        });
    }
    void open(const QString &, quint16) override {
        if (online)
            return;
        if (!configure()) {
            if (failed)
                failed("serial port unavailable or invalid: " + port.errorString());
            return;
        }
        online = true;
        if (opened)
            opened();
    }
    bool connected() const override { return online; }
    bool idle() const override { return !online; }
    QString address() const override { return "serial:" + port.portName(); }
    void resetSession() override {
        controlQueue.clear();
        dataQueue.clear();
        queued = current.size();
    }
    void finish() override {
        // Best effort logout on the client I/O thread. Never wait indefinitely for CTS.
        if (online && port.bytesToWrite())
            port.waitForBytesWritten(100);
        close();
    }
    void close() override {
        if (!online)
            return;
        online = false;
        ++generation;
        gap.stop();
        input.clear();
        current.clear();
        resetSession();
        port.close();
        if (closed)
            closed();
    }
    bool send(const QJsonObject &object, bool data) override {
        if (!online)
            return false;
        auto bytes = SerialFrameCodec::encode(object, data, cfg.maxFrameBytes);
        if (bytes.isEmpty())
            return false;
        // Only one physical frame is handed to the driver at a time.
        if (queued + bytes.size() > 16 * (cfg.maxFrameBytes + 10)) {
            lost();
            return false;
        }
        queued += bytes.size();
        (data ? dataQueue : controlQueue).enqueue(bytes);
        pump();
        return true;
    }
};
} // namespace
Transport *Transport::serial(QObject *parent, const SerialConfig &config) {
    return new SerialTransport(parent, config);
}
} // namespace benchtop
#else
namespace benchtop {
Transport *Transport::serial(QObject *, const SerialConfig &) { return nullptr; }
} // namespace benchtop
#endif
