#pragma once
#include <QString>
namespace benchtop {
struct StreamEvents {
    QString sample = QStringLiteral("spec.sample.changed");
    QString task = QStringLiteral("spec.scan.frame");
};
} // namespace benchtop
