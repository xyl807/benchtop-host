#pragma once

#include "Protocol.h"

#include <QByteArray>
#include <QJsonObject>
#include <QVector>

namespace benchtop {

struct DecodedFrame {
    enum class Kind { Incomplete, Response, Event, Invalid };

    Kind kind = Kind::Incomplete;
    QJsonObject payload;
    QByteArray leftover;
};

class FrameCodec {
  public:
    static QByteArray encode(const QJsonObject &payload);
    static DecodedFrame decode(const QByteArray &buffer);
    static QVector<QJsonObject> extractAllFrames(QByteArray *buffer);
};

} // namespace benchtop
