/**
 * @file DataStore.cpp
 * @brief 数据面 pull 缓冲实现。
 * @date 2026-07-13
 */
#include "DataStore.h"

#include "InstrumentProtocol/Protocol.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>

namespace benchtop {
void DataStore::reset() {
    QMutexLocker lock(&mutex_);
    samplingStream_.clear();
    taskStreams_.clear();
    samplingDropped_ = 0;
    nextSeq_ = 0;
}
namespace {

constexpr int kPayloadSafetyMarginBytes = 64 * 1024;

bool EventMatchesFilter(const QString &eventName, const QStringList &filters) {
    if (filters.isEmpty()) {
        return true;
    }
    return filters.contains(eventName);
}

} // namespace

DataStoreRecord DataStore::MakeRecord(const QString &eventName, const QJsonObject &data) const {
    DataStoreRecord record;
    record.event = eventName;
    record.data = data;
    record.timestampMs = QDateTime::currentMSecsSinceEpoch();
    return record;
}

void DataStore::AppendSamplingEvent(const QString &eventName, const QJsonObject &data) {
    QMutexLocker locker(&mutex_);
    DataStoreRecord record = MakeRecord(eventName, data);
    record.seq = ++nextSeq_;
    samplingStream_.enqueue(record);
    TrimSamplingLocked();
}

void DataStore::AppendTaskEvent(const QString &taskId, const QString &eventName,
                                const QJsonObject &data) {
    if (taskId.isEmpty() || eventName.isEmpty()) {
        return;
    }
    QMutexLocker locker(&mutex_);
    TaskStream &stream = taskStreams_[taskId];
    DataStoreRecord record = MakeRecord(eventName, data);
    record.seq = ++nextSeq_;
    stream.records.push_back(record);
    TrimTaskLocked(&stream);
}

void DataStore::ClearTask(const QString &taskId) {
    QMutexLocker locker(&mutex_);
    taskStreams_.remove(taskId);
}

void DataStore::TrimSamplingLocked() {
    while (samplingStream_.size() > kMaxSamplingRecords) {
        samplingStream_.dequeue();
        ++samplingDropped_;
    }
}

void DataStore::TrimTaskLocked(TaskStream *stream) {
    if (stream == nullptr) {
        return;
    }
    while (stream->records.size() > kMaxTaskRecords) {
        stream->records.removeFirst();
        ++stream->dropped;
    }
}

DataPullResult DataStore::Pull(const DataPullRequest &request, int byteBudget) const {
    DataPullResult pull;
    const int offset = qMax(0, request.offset);
    const int limit = qBound(1, request.limit, 5000);

    QMutexLocker locker(&mutex_);
    QVector<DataStoreRecord> source;
    int dropped = 0;

    if (!request.taskId.isEmpty()) {
        const TaskStream stream = taskStreams_.value(request.taskId);
        dropped = stream.dropped;
        for (const DataStoreRecord &record : stream.records) {
            if (EventMatchesFilter(record.event, request.events)) {
                source.push_back(record);
            }
        }
    } else {
        dropped = samplingDropped_;
        for (const DataStoreRecord &record : samplingStream_) {
            if (EventMatchesFilter(record.event, request.events)) {
                source.push_back(record);
            }
        }
    }

    const int total = source.size() + dropped;
    if (offset < dropped) {
        pull.ok = false;
        pull.error =
            makeErrorObject(QStringLiteral("INVALID_PARAM"), QStringLiteral("offset has expired"), false,
                            QStringLiteral("use_next_available_offset"));
        pull.error.insert("nextOffset", dropped);
        return pull;
    }

    const int localOffset = offset - dropped;
    QJsonArray items;
    int remaining = byteBudget;
    const int end = localOffset + qMin(limit, qMax(0, total - offset));
    for (int i = localOffset; i < end; ++i) {
        const DataStoreRecord &record = source.at(i);
        QJsonObject item = record.data;
        item.insert(QStringLiteral("event"), record.event);
        item.insert(QStringLiteral("seq"), record.seq);
        item.insert(QStringLiteral("time"),
                    QDateTime::fromMSecsSinceEpoch(record.timestampMs).toString(Qt::ISODateWithMs));
        if (byteBudget) {
            const int cost = int(QJsonDocument(item).toJson(QJsonDocument::Compact).size()) + 1;
            if (cost > remaining && !items.isEmpty())
                break;
            remaining -= cost;
        }
        items.append(item);
    }

    QJsonObject result;
    result.insert(QStringLiteral("offset"), offset);
    result.insert(QStringLiteral("limit"), limit);
    result.insert(QStringLiteral("total"), total);
    result.insert(QStringLiteral("dropped"), dropped);
    result.insert(QStringLiteral("items"), items);
    const int nextOffset = qMin(total, offset + int(items.size()));
    result.insert(QStringLiteral("nextOffset"), nextOffset);
    result.insert(QStringLiteral("hasMore"), nextOffset < total);
    if (!request.taskId.isEmpty()) {
        result.insert(QStringLiteral("taskId"), request.taskId);
    }

    const int payloadBytes = QJsonDocument(result).toJson(QJsonDocument::Compact).size();
    if ((byteBudget && remaining < 0) || payloadBytes > kMaxFrameBytes - kPayloadSafetyMarginBytes) {
        pull.ok = false;
        pull.error = makeErrorObject(QStringLiteral("PAYLOAD_TOO_LARGE"),
                                     QStringLiteral("pull page payload too large"), false,
                                     QStringLiteral("reduce_limit"));
        return pull;
    }

    pull.ok = true;
    pull.result = result;
    return pull;
}

} // namespace benchtop
