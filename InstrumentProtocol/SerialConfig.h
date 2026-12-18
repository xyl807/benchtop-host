#pragma once
#include <QString>

namespace benchtop {
enum class TransportType { Tcp, Serial };

// Common to native UARTs, USB bridges and CDC ACM. No QtSerialPort headers
// required by applications that only use TCP.
struct SerialConfig {
    QString portName;
    int baudRate = 115200;
    int dataBits = 8;
    int stopBits = 1;
    QString parity = "none";
    QString flowControl = "none";
    int maxFrameBytes = 4096;
    int reopenIntervalMs = 3000; // server, after loss of an open port
    int vendorId = -1;
    int productId = -1;
    QString serialNumber;
};
} // namespace benchtop
