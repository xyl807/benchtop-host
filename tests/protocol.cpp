#include <InstrumentProtocol/FrameCodec.h>
#include <QDebug>
#include <InstrumentProtocol/SerialFrameCodec.h>
using namespace benchtop;

#define CHECK(expr)                                                                                     \
    do {                                                                                                \
        if (!(expr)) {                                                                                  \
            qCritical() << "failed at" << __LINE__ << #expr;                                            \
            return 1;                                                                                   \
        }                                                                                               \
    } while (false)
int main() {
    auto msg = buildRequest("1", "test", {{"text", QStringLiteral("八波长")}});
    auto frame = FrameCodec::encode(msg);
    for (int n = 0; n < frame.size(); n++)
        CHECK(FrameCodec::decode(frame.left(n)).kind == DecodedFrame::Kind::Incomplete);
    QByteArray batch = frame + frame + frame.left(3);
    CHECK(FrameCodec::extractAllFrames(&batch) == QVector<QJsonObject>({msg, msg}));
    CHECK(batch == frame.left(3));
    CHECK(FrameCodec::decode(QByteArray::fromHex("00100001")).kind == DecodedFrame::Kind::Invalid);
    CHECK(SerialFrameCodec::crc16("123456789", 9) == 0x4b37);
    const auto uart = SerialFrameCodec::encode(msg, true, 4096);
    CHECK(!uart.isEmpty() && SerialFrameCodec::encode(msg, true, 1).isEmpty());
    QJsonObject out;
    bool data = false;
    for (int i = 0; i < uart.size(); ++i) {
        auto part = uart.left(i);
        CHECK(!SerialFrameCodec::take(part, 4096, out, data));
        part.append(uart.mid(i));
        CHECK(SerialFrameCodec::take(part, 4096, out, data) && data && out == msg && part.isEmpty());
    }
    auto bad = uart;
    bad[bad.size() - 1] = char(bad.at(bad.size() - 1) ^ 1);
    auto mix = QByteArray::fromHex("1234aa550101ffffffff") + bad +
               QByteArray::fromHex("aa55010100000f00") + uart +
               SerialFrameCodec::encode(msg, false, 4096);
    CHECK(SerialFrameCodec::take(mix, 4096, out, data) && data && out == msg);
    CHECK(SerialFrameCodec::take(mix, 4096, out, data) && !data && out == msg && mix.isEmpty());
    return 0;
}
