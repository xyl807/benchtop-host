/**
 * @file DataStore.h
 * @brief 数据面 pull 缓冲：扫描帧与高频采样流（线程安全）。
 * @date 2026-07-13
 */
#pragma once
#include "ServerExport.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QMutex>
#include <QQueue>
#include <QString>
#include <QStringList>
#include <QVector>

namespace benchtop {

struct DataStoreRecord {
    QString event;
    QJsonObject data;
    qint64 seq = 0;
    qint64 timestampMs = 0;
};

struct DataPullRequest {
    QString taskId;
    QStringList events;
    int offset = 0;
    int limit = 500;
};

struct DataPullResult {
    bool ok = false;
    QJsonObject result;
    QJsonObject error;
};

class BENCHTOP_SERVER_API DataStore {
  public:
    void reset();
    void AppendSamplingEvent(const QString &eventName, const QJsonObject &data);
    void AppendTaskEvent(const QString &taskId, const QString &eventName, const QJsonObject &data);
    DataPullResult Pull(const DataPullRequest &request, int byteBudget = 0) const;
    void ClearTask(const QString &taskId);

  private:
    struct TaskStream {
        QVector<DataStoreRecord> records;
        int dropped = 0;
    };

    static constexpr int kMaxSamplingRecords = 4096;
    static constexpr int kMaxTaskRecords = 20000;

    DataStoreRecord MakeRecord(const QString &eventName, const QJsonObject &data) const;
    void TrimSamplingLocked();
    void TrimTaskLocked(TaskStream *stream);

    mutable QMutex mutex_;
    QQueue<DataStoreRecord> samplingStream_;
    int samplingDropped_ = 0;
    qint64 nextSeq_ = 0;
    QHash<QString, TaskStream> taskStreams_;
};

} // namespace benchtop
