#pragma once
#include "world_processing_timing.hpp"
#include <QJsonObject>
#include <QString>
#include <array>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>

struct PerformanceSample {
    enum Kind {Turn,Paint,Heartbeat,Marker};
    Kind kind=Turn;
    qint64 begin=0,end=0;
    std::uint64_t generation=0;
    // Disjoint host wall stages. They include waits, never imply GPU busy time.
    std::array<double,6> stages{}; // world, commands, extra UI, export, status, wait
    std::array<std::uint64_t,8> delivery{}; // source accepted/returned/outstanding/ready; GPU submitted/produced/taken/outstanding
    WorldProcessingTiming world;
    int reason=-1;
    bool exportBlocked=false;
    bool active=false,progressed=false;
    QString context,action;
};

// Producer calls only enqueue bounded scalar records. SQLite, grouping and
// compression run on a dedicated consumer, never on a rendering/GUI thread.
class PerformanceRecorder {
public:
    static constexpr std::size_t QueueLimit=8192,HistoryLimit=8192,DetailLimit=8192;
    static constexpr qint64 BeforeUs=5000000,AfterUs=2000000;
    PerformanceRecorder(QString database,QJsonObject metadata);
    ~PerformanceRecorder();
    void record(PerformanceSample sample);
    void context(const QString& scene,const QString& action={});
    void mark();
    void renderer(const QString& name);
    void reviewing(bool active);
    void finish();
    QString error() const;
    QString sessionId() const{return sessionId_;}
    bool enabled() const{return enabled_;}
    static qint64 now();
private:
    void run();
    QString database_,sessionId_;
    qint64 origin_;
    QJsonObject metadata_;
    const bool enabled_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<PerformanceSample> queue_;
    QString scene_="Starting",action_,error_,renderer_;
    qint64 actionUntil_=0;
    qint64 resumeAt_=0;
    unsigned reviewers_=0;
    std::uint64_t dropped_=0;
    bool stopping_=false;
    std::thread thread_;
};
