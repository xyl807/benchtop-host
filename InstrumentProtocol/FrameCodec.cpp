#include "FrameCodec.h"

#include <QJsonDocument>
#include <QJsonParseError>

namespace benchtop {

QByteArray FrameCodec::encode(const QJsonObject &payload) {
    const QByteArray json = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    if (json.size() > kMaxFrameBytes)
        return {};
    QByteArray frame;
    frame.resize(4);
    const quint32 length = static_cast<quint32>(json.size());
    frame[0] = static_cast<char>((length >> 24) & 0xFF);
    frame[1] = static_cast<char>((length >> 16) & 0xFF);
    frame[2] = static_cast<char>((length >> 8) & 0xFF);
    frame[3] = static_cast<char>(length & 0xFF);
    frame.append(json);
    return frame;
}

DecodedFrame FrameCodec::decode(const QByteArray &buffer) {
    DecodedFrame result;
    if (buffer.size() < 4) {
        result.leftover = buffer;
        return result;
    }

    const auto *lengthBytes = reinterpret_cast<const unsigned char *>(buffer.constData());
    const quint32 payloadLength =
        (static_cast<quint32>(lengthBytes[0]) << 24) | (static_cast<quint32>(lengthBytes[1]) << 16) |
        (static_cast<quint32>(lengthBytes[2]) << 8) | static_cast<quint32>(lengthBytes[3]);
    if (payloadLength > static_cast<quint32>(kMaxFrameBytes)) {
        result.kind = DecodedFrame::Kind::Invalid;
        return result;
    }
    if (buffer.size() < 4 + static_cast<int>(payloadLength)) {
        result.leftover = buffer;
        return result;
    }

    const QByteArray payload = buffer.mid(4, static_cast<int>(payloadLength));
    result.leftover = buffer.mid(4 + static_cast<int>(payloadLength));

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(payload, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        result.kind = DecodedFrame::Kind::Invalid;
        return result;
    }

    result.payload = doc.object();
    if (result.payload.contains(QStringLiteral("event"))) {
        result.kind = DecodedFrame::Kind::Event;
    } else {
        result.kind = DecodedFrame::Kind::Response;
    }
    return result;
}

QVector<QJsonObject> FrameCodec::extractAllFrames(QByteArray *buffer) {
    QVector<QJsonObject> frames;
    if (buffer == nullptr) {
        return frames;
    }

    while (true) {
        const DecodedFrame decoded = decode(*buffer);
        if (decoded.kind == DecodedFrame::Kind::Incomplete) {
            *buffer = decoded.leftover;
            break;
        }
        if (decoded.kind == DecodedFrame::Kind::Invalid) {
            buffer->clear();
            break;
        }
        frames.push_back(decoded.payload);
        *buffer = decoded.leftover;
    }
    return frames;
}

} // namespace benchtop
