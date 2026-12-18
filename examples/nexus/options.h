#pragma once
#include <InstrumentProtocol/SerialConfig.h>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDebug>

namespace demo {
inline void addTransportOptions(QCommandLineParser &cli) {
    cli.addHelpOption();
    cli.addOption({"port", "TCP control port.", "port", "9000"});
    cli.addOption({"serial", "Use a full-duplex UART or USB serial device.", "device"});
    cli.addOption({"baud", "Serial baud rate.", "rate", "115200"});
}

inline bool parse(QCommandLineParser &cli, quint16 &port, benchtop::SerialConfig &serial) {
    cli.process(*QCoreApplication::instance());
    bool ok = false;
    port = cli.value("port").toUShort(&ok);
    if (!ok || !cli.positionalArguments().isEmpty()) {
        qCritical() << "Invalid arguments. See --help";
        return false;
    }
    serial.portName = cli.value("serial").trimmed();
    serial.baudRate = cli.value("baud").toInt();
    if ((cli.isSet("serial") && serial.portName.isEmpty()) ||
        (cli.isSet("baud") && !cli.isSet("serial")) || serial.baudRate <= 0) {
        qCritical() << "Use --serial <device> with a positive --baud";
        return false;
    }
    if (qEnvironmentVariable("BENCHTOP_DEMO_TOKEN").trimmed().isEmpty()) {
        qCritical() << "Set BENCHTOP_DEMO_TOKEN on both endpoints";
        return false;
    }
    return true;
}
} // namespace demo
