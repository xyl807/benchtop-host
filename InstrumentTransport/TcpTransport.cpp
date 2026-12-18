#include "Transport.h"
#include <InstrumentProtocol/FrameCodec.h>
#include <QHostAddress>
#include <QNetworkProxy>
#include <QTcpSocket>

namespace benchtop {
namespace {
class TcpTransport final : public Transport {
    QTcpSocket *socket;
    QByteArray buffer;
    const bool dataPlane;

  public:
    TcpTransport(QObject *parent, QTcpSocket *accepted, bool data)
        : Transport(parent), socket(accepted ? accepted : new QTcpSocket(this)), dataPlane(data) {
        if (accepted)
            socket->setParent(this);
        else
            socket->setProxy(QNetworkProxy::NoProxy);
        socket->setReadBufferSize(kMaxFrameBytes + 4);
        connect(socket, &QTcpSocket::readyRead, this, [this] {
            buffer.append(socket->readAll());
            while (connected()) {
                auto frame = FrameCodec::decode(buffer);
                if (frame.kind == DecodedFrame::Kind::Incomplete)
                    break;
                if (frame.kind == DecodedFrame::Kind::Invalid) {
                    close();
                    break;
                }
                buffer = std::move(frame.leftover);
                if (received)
                    received(frame.payload, dataPlane);
            }
        });
        connect(socket, &QTcpSocket::connected, this, [this] {
            if (opened)
                opened();
        });
        connect(socket, &QTcpSocket::disconnected, this, [this] {
            buffer.clear();
            if (closed)
                closed();
        });
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
        const auto errorSignal = &QAbstractSocket::errorOccurred;
#else
        const auto errorSignal = QOverload<QAbstractSocket::SocketError>::of(&QAbstractSocket::error);
#endif
        connect(socket, errorSignal, this, [this] {
            if (failed)
                failed(socket->errorString());
        });
    }
    bool connected() const override { return socket->state() == QAbstractSocket::ConnectedState; }
    bool idle() const override { return socket->state() == QAbstractSocket::UnconnectedState; }
    QString address() const override { return socket->peerAddress().toString(); }
    void open(const QString &host, quint16 port) override { socket->connectToHost(host, port); }
    void finish() override { socket->disconnectFromHost(); }
    void close() override { socket->abort(); }
    bool send(const QJsonObject &object, bool) override {
        auto bytes = FrameCodec::encode(object);
        if (!connected() || bytes.isEmpty() || socket->bytesToWrite() > 2 * kMaxFrameBytes)
            return false;
        if (socket->write(bytes) != bytes.size())
            return false;
        socket->flush();
        return true;
    }
};
} // namespace
Transport *Transport::tcp(QObject *parent, QTcpSocket *accepted, bool data) {
    return new TcpTransport(parent, accepted, data);
}
} // namespace benchtop
