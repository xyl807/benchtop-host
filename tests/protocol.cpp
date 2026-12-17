#include <InstrumentProtocol/FrameCodec.h>
#include <QDebug>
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
    return 0;
}
