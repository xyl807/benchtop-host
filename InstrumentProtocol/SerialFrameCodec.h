#pragma once
#include <QByteArray>
#include <QJsonObject>

namespace benchtop {
class SerialFrameCodec {
  public:
    static quint16 crc16(const char *bytes, int length);
    static QByteArray encode(const QJsonObject &object, bool data, int limit);
    // Consume noise and bad frames. Leave an incomplete suffix for the next read.
    static bool take(QByteArray &buffer, int limit, QJsonObject &object, bool &data);
};
} // namespace benchtop
