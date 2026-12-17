#include "RollingLogSink.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QTextStream>

namespace benchtop {

namespace {

QMutex &sinkMutex() {
    static QMutex mutex;
    return mutex;
}

} // namespace

void RollingLogSink::configure(const QString &directory, const QString &fileName, int maxFileSizeMb,
                               int maxRotatedFiles) {
    QMutexLocker locker(&sinkMutex());
    m_directory = directory.trimmed();
    m_fileName = fileName.trimmed();
    m_maxFileSizeMb = maxFileSizeMb > 0 ? maxFileSizeMb : 10;
    m_maxRotatedFiles = maxRotatedFiles > 0 ? maxRotatedFiles : 2;
    m_enabled = !m_directory.isEmpty() && !m_fileName.isEmpty();
    if (m_enabled)
        QDir().mkpath(m_directory);
}

QString RollingLogSink::logFilePath() const { return QDir(m_directory).absoluteFilePath(m_fileName); }

void RollingLogSink::shiftRotatedFiles() const {
    const QString primaryPath = logFilePath();
    for (int index = m_maxRotatedFiles - 1; index >= 1; --index) {
        const QString source = primaryPath + QLatin1Char('.') + QString::number(index);
        const QString target = primaryPath + QLatin1Char('.') + QString::number(index + 1);
        if (!QFile::exists(source))
            continue;
        if (index == m_maxRotatedFiles - 1)
            QFile::remove(target);
        QFile::remove(target);
        QFile::rename(source, target);
    }

    const QString firstRotated = primaryPath + QStringLiteral(".1");
    if (QFile::exists(primaryPath))
        QFile::rename(primaryPath, firstRotated);
}

void RollingLogSink::rotateIfNeeded() const {
    const QFileInfo info(logFilePath());
    if (!info.exists())
        return;

    const qint64 maxBytes = static_cast<qint64>(m_maxFileSizeMb) * 1024 * 1024;
    if (info.size() < maxBytes)
        return;

    shiftRotatedFiles();
}

void RollingLogSink::appendLine(const QString &line) {
    QMutexLocker locker(&sinkMutex());
    if (!m_enabled)
        return;

    rotateIfNeeded();

    QFile file(logFilePath());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
        return;

    QTextStream stream(&file);
    stream << line << QLatin1Char('\n');
    stream.flush();
}

} // namespace benchtop
