#include <limits> // Required by Qt 5.12 qendian.h with newer compilers.
#include "SerialFrameCodec.h"
#include "Protocol.h"
#include <QJsonDocument>
#include <QtEndian>

namespace benchtop {
namespace {
const QByteArray syncWord = QByteArray::fromHex("aa55");
constexpr int header = 8, overhead = header + 2;
} // namespace
quint16 SerialFrameCodec::crc16(const char *bytes, int length) {
    quint16 crc = 0xffff;
    for (int i = 0; i < length; ++i) {
        crc ^= quint8(bytes[i]);
        for (int j = 0; j < 8; ++j)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xa001 : 0);
    }
    return crc;
}

QByteArray SerialFrameCodec::encode(const QJsonObject &object, bool data, int limit) {
    auto body = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (body.size() > limit || body.size() > kMaxFrameBytes)
        return {};
    QByteArray frame = syncWord;
    frame.append(char(1)).append(char(data ? 2 : 1));
    frame.resize(header);
    qToBigEndian<quint32>(body.size(), frame.data() + 4);
    frame += body;
    const auto crc = crc16(frame.constData(), frame.size());
    frame.append(char(crc & 255)).append(char(crc >> 8));
    return frame;
}

bool SerialFrameCodec::take(QByteArray &buffer, int limit, QJsonObject &object, bool &data) {
    for (;;) {
        const int start = buffer.indexOf(syncWord);
        if (start < 0) {
            buffer = buffer.endsWith(char(0xaa)) ? buffer.right(1) : QByteArray();
            return false;
        }
        if (start)
            buffer.remove(0, start);
        if (buffer.size() < header)
            return false;
        const auto n = qFromBigEndian<quint32>(buffer.constData() + 4);
        const int channel = buffer.at(3);
        if (buffer.at(2) != 1 || (channel != 1 && channel != 2) || n < 2 || n > kMaxFrameBytes ||
            int(n) > limit) {
            buffer.remove(0, 2);
            continue;
        }
        const int size = int(n) + overhead;
        if (buffer.size() < size) {
            // AA 55 can occur inside UTF-8 JSON. Never split on a sync
            // word alone. Check the candidate length and CRC first.
            const int next = buffer.indexOf(syncWord, header);
            if (next < 0 || buffer.size() - next < overhead)
                return false;
            const auto candidate = qFromBigEndian<quint32>(buffer.constData() + next + 4);
            if (candidate > kMaxFrameBytes || buffer.size() - next < int(candidate) + overhead ||
                crc16(buffer.constData() + next, header + int(candidate)) !=
                    qFromLittleEndian<quint16>(buffer.constData() + next + header + int(candidate)))
                return false;
            buffer.remove(0, next);
            continue;
        }
        if (crc16(buffer.constData(), size - 2) !=
            qFromLittleEndian<quint16>(buffer.constData() + size - 2)) {
            buffer.remove(0, 2);
            continue;
        }
        auto doc = QJsonDocument::fromJson(buffer.mid(header, n));
        buffer.remove(0, size);
        if (!doc.isObject())
            continue;
        object = doc.object();
        data = channel == 2;
        return true;
    }
}
} // namespace benchtop
