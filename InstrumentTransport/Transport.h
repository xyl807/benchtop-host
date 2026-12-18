#pragma once
#include <InstrumentProtocol/SerialConfig.h>
#include <QObject>
#include <QJsonObject>
#include <functional>

class QTcpSocket;
namespace benchtop {
// All operations, including callbacks, run on the endpoint's event loop.
class Transport : public QObject {
  public:
    using QObject::QObject;
    static Transport *tcp(QObject *parent, QTcpSocket *accepted = nullptr, bool data = false);
    static Transport *serial(QObject *parent, const SerialConfig &config);
    virtual void open(const QString &host = {}, quint16 port = 0) = 0;
    virtual bool connected() const = 0;
    virtual bool idle() const = 0;
    virtual QString address() const = 0;
    virtual bool send(const QJsonObject &object, bool data = false) = 0;
    virtual void close() = 0;
    virtual void finish() { close(); }
    virtual void resetSession() {}
    std::function<void()> opened, closed;
    std::function<void(QString)> failed;
    std::function<void(const QJsonObject &, bool)> received;
};
} // namespace benchtop
