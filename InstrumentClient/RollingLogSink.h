#pragma once
#include "ClientExport.h"

#include <QString>

namespace benchtop {

class BENCHTOP_CLIENT_API RollingLogSink {
  public:
    void configure(const QString &directory, const QString &fileName, int maxFileSizeMb,
                   int maxRotatedFiles);

    void appendLine(const QString &line);

  private:
    void rotateIfNeeded() const;
    void shiftRotatedFiles() const;
    QString logFilePath() const;

    QString m_directory;
    QString m_fileName;
    int m_maxFileSizeMb = 10;
    int m_maxRotatedFiles = 2;
    bool m_enabled = false;
};

} // namespace benchtop
