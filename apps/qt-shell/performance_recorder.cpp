#include "performance_recorder.hpp"
#include "performance_store.hpp"
#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <memory>

namespace {
QString id(const char* prefix){return QString::fromLatin1(prefix)+QUuid::createUuid().toString(QUuid::Id128);}
QString utc(){return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);}
QString kindName(PerformanceSample::Kind k){return k==PerformanceSample::Turn?"Owner turn":k==PerformanceSample::Paint?"Paint gap":k==PerformanceSample::Heartbeat?"GUI lateness":"Manual marker";}
constexpr std::array<qint64,10> bins{{1000,2000,4000,8000,16667,33334,50000,100000,250000,1000000}};
constexpr qint64 Budget=16667;
struct Metric {
    qint64 count=0,bad=0,total=0,maximum=0;std::array<qint64,11> hist{};
    void add(qint64 value){++count;if(value>Budget)++bad;total+=value;maximum=std::max(maximum,value);std::size_t i=0;while(i<bins.size()&&value>bins[i])++i;++hist[i];}
};
struct Episode {
    PerformanceSample::Kind kind=PerformanceSample::Turn;
    QString id,context,action,symptom;
    qint64 begin=0,end=0,last=0,peak=0,bad=0,excess=0;
    bool clipped=false;
    QVector<PerformanceSample> samples;
    QVector<std::pair<qint64,qint64>> delays;
};
QJsonArray sampleRow(const PerformanceSample& s,qint64 origin){
    QJsonArray stages;for(auto ms:s.stages)stages.append(ms);
    QJsonArray delivery;for(auto count:s.delivery)delivery.append(QString::number(count));
    QJsonArray world,work;
    if(s.world.generation){
        world.append(QString::number(s.world.generation));
        for(auto ms:s.world.milliseconds)world.append(ms);
        for(auto count:s.world.work)work.append(QString::number(count));
    }
    return QJsonArray{int(s.kind),QString::number(s.begin-origin),QString::number(s.end-origin),QString::number(s.generation),s.context,s.action,stages,delivery,s.reason,s.exportBlocked,world,work};
}
QString symptom(const PerformanceSample& s){
    if(s.kind!=PerformanceSample::Turn)return kindName(s.kind);
    static const char* names[]={"World processing","Command processing","Extra UI","Export","Status publication","Owner wait"};
    return QString::fromLatin1(names[std::distance(s.stages.begin(),std::max_element(s.stages.begin(),s.stages.begin()+5))]);
}
}
qint64 PerformanceRecorder::now(){return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();}
PerformanceRecorder::PerformanceRecorder(QString path,QJsonObject meta):database_(std::move(path)),sessionId_(id("S-")),origin_(now()),metadata_(std::move(meta)),enabled_(metadata_["recording_enabled"].toBool(true)),thread_([this]{run();}){}
PerformanceRecorder::~PerformanceRecorder(){finish();}
void PerformanceRecorder::finish(){
    {std::lock_guard<std::mutex> lock(mutex_);stopping_=true;}wake_.notify_one();if(thread_.joinable())thread_.join();
}
void PerformanceRecorder::context(const QString& scene,const QString& action){
    if(!enabled_)return;
    std::lock_guard<std::mutex> lock(mutex_);scene_=scene.left(128);
    if(!action.isEmpty()){action_=action.left(128);actionUntil_=now()+2000000;}
}
void PerformanceRecorder::mark(){const auto t=now();PerformanceSample s;s.kind=PerformanceSample::Marker;s.begin=t;s.end=t;s.active=true;record(std::move(s));}
void PerformanceRecorder::record(PerformanceSample s){
    if(!enabled_)return;
    if(s.end<s.begin||s.begin<0||s.end-s.begin>3600000000ll)return;
    for(auto v:s.stages)if(!std::isfinite(v)||v<0)return;
    for(auto v:s.world.milliseconds)if(!std::isfinite(v)||v<0)return;
    std::lock_guard<std::mutex> lock(mutex_);
    if(stopping_||!error_.isEmpty())return;
    if(queue_.size()==QueueLimit){++dropped_;return;}
    s.context=reviewers_?QString("Performance review"):scene_;s.action=s.end<=actionUntil_?action_:QString{};
    if(reviewers_||s.begin<resumeAt_)s.active=false;
    queue_.push_back(std::move(s));wake_.notify_one();
}
QString PerformanceRecorder::error() const{std::lock_guard<std::mutex> lock(mutex_);return error_;}
void PerformanceRecorder::renderer(const QString& name){std::lock_guard<std::mutex> lock(mutex_);renderer_=name;}
void PerformanceRecorder::reviewing(bool active){std::lock_guard<std::mutex> lock(mutex_);if(active)++reviewers_;else if(reviewers_)--reviewers_;resumeAt_=now();}
void PerformanceRecorder::run(){
    std::unique_ptr<PerformanceStore> store;
    try{
        store=std::make_unique<PerformanceStore>(database_,true);
        const qint64 origin=origin_;const auto started=utc();
        metadata_["recording_enabled"]=enabled_;metadata_["schema"]=1;
        metadata_["pre_seconds"]=5;metadata_["post_seconds"]=2;metadata_["detail_limit"]=int(DetailLimit);
        metadata_["queue_limit"]=int(QueueLimit);metadata_["detail_samples_per_problem_session"]=3;
        metadata_["clock"]="host steady microseconds";metadata_["origin_us"]=QString::number(origin);
        metadata_["scope"]="Host wall timing and provisional symptom groups. No GPU busy, scanout, input-to-photon or root-cause claim. Timing windows contain no replay instructions or pixels.";
        store->execute("INSERT INTO sessions(id,started_utc,updated_utc,metadata) VALUES(?,?,?,?)",{sessionId_,started,started,QString::fromUtf8(QJsonDocument(metadata_).toJson(QJsonDocument::Compact))});
        std::deque<PerformanceSample> history;
        std::map<std::pair<QString,QString>,Metric> metrics;
        std::unique_ptr<Episode> episode;
        qint64 active=0,omitted=0,lastFlush=origin,incidentCount=0,lastTurnEnd=0;
        qint64 bucketBegin=0,bucketCount=0,bucketBad=0;
        std::uint64_t seenDropped=0;bool previousActive=false;
        const auto append=[&](Episode& e,const PerformanceSample& s){if(e.samples.size()<int(DetailLimit))e.samples.append(s);else e.clipped=true;};
        const auto close=[&](bool postComplete){
            if(!episode)return;
            auto e=std::move(episode);
            if(incidentCount++>=4096){++omitted;return;}
            std::sort(e->delays.begin(),e->delays.end());qint64 covered=0;
            for(const auto& span:e->delays){e->excess+=std::max<qint64>(0,span.second-std::max(span.first,covered));covered=std::max(covered,span.second);}
            const auto signature=e->context+"|"+e->action+"|"+e->symptom;
            const auto digest=QCryptographicHash::hash(signature.toUtf8(),QCryptographicHash::Sha256).toHex();
            auto problem="P-"+QString::fromLatin1(digest.left(24));
            store->execute("INSERT OR IGNORE INTO problems(id,signature,label) VALUES(?,?,?)",{problem,signature,e->context+" · "+e->symptom+(e->action.isEmpty()?QString{}:" · "+e->action)});
            for(int depth=0;depth<32;++depth){const auto row=store->query("SELECT status FROM problems WHERE id=?",{problem});if(row.isEmpty())break;const auto status=row.front()["status"].toString();if(!status.startsWith("Merged into "))break;problem=status.mid(12);}
            QJsonArray rows;for(const auto& s:e->samples)rows.append(sampleRow(s,origin));
            const auto plain=QJsonDocument(QJsonObject{{"schema",1},{"columns",QJsonArray{"kind","begin_us","end_us","generation","context","action","stages_ms","delivery_counters","deadline_reason","export_blocked","world_processing","world_work"}},{"stage_names",QJsonArray{"world","commands","extra_ui","export","status","wait"}},
                {"world_processing_columns",QJsonArray{"generation","total_ms","producer_ms","resources_ms","scene_submission_ms","other_ms"}},
                {"world_work_columns",QJsonArray{"source_records","visible_draws","gl_draws","upload_bytes","cache_evictions","snapshot_pixels"}},{"rows",rows}}).toJson(QJsonDocument::Compact);
            const auto sha=QString::fromLatin1(QCryptographicHash::hash(plain,QCryptographicHash::Sha256).toHex());
            store->execute("INSERT INTO incidents VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)",{e->id,problem,sessionId_,e->begin-origin,e->end-origin,e->last-origin,e->peak,e->bad,e->excess,e->context,e->action,e->symptom,e->clipped?1:0,postComplete?1:0,e->samples.size(),qCompress(plain,1),sha});
            // One first, one worst and one most recent detailed example. Episode
            // summaries remain; selection never supplies an unbiased hitch rate.
            const auto details=store->query("SELECT id FROM incidents WHERE problem_id=? AND session_id=? AND details IS NOT NULL ORDER BY begin_us",{problem,sessionId_});
            if(details.size()>3){
                const auto worst=store->query("SELECT id FROM incidents WHERE problem_id=? AND session_id=? AND details IS NOT NULL ORDER BY peak_us DESC,begin_us LIMIT 1",{problem,sessionId_}).front()["id"].toString();
                int remaining=details.size();
                for(int i=1;i<details.size()-1&&remaining>3;++i)if(details[i]["id"].toString()!=worst){store->execute("UPDATE incidents SET details=NULL WHERE id=?",{details[i]["id"]});--remaining;}
            }
        };
        const auto flush=[&](bool finished){
            store->begin();
            try{
                for(const auto& entry:metrics){const auto& m=entry.second;QJsonArray h;for(auto x:m.hist)h.append(QString::number(x));
                    store->execute("INSERT OR REPLACE INTO metrics VALUES(?,?,?,?,?,?,?,?)",{sessionId_,entry.first.first,entry.first.second,m.count,m.bad,m.total,m.maximum,QString::fromUtf8(QJsonDocument(h).toJson(QJsonDocument::Compact))});}
                std::uint64_t dropped;{std::lock_guard<std::mutex> lock(mutex_);dropped=dropped_;if(!renderer_.isEmpty())metadata_["renderer"]=renderer_;}
                store->execute("UPDATE sessions SET updated_utc=?,finished=?,dropped=?,omitted=?,active_us=?,metadata=? WHERE id=?",{utc(),finished?1:0,qulonglong(dropped),omitted,active,QString::fromUtf8(QJsonDocument(metadata_).toJson(QJsonDocument::Compact)),sessionId_});store->commit();
            }catch(...){store->rollback();throw;}
        };
        for(;;){
            std::deque<PerformanceSample> batch;bool stop;std::uint64_t dropped;
            {std::unique_lock<std::mutex> lock(mutex_);wake_.wait_for(lock,std::chrono::milliseconds(250),[&]{return stopping_||!queue_.empty();});batch.swap(queue_);stop=stopping_;dropped=dropped_;}
            if(dropped!=seenDropped){if(episode)episode->clipped=true;history.clear();seenDropped=dropped;}
            for(const auto& s:batch){
                // Producers can enqueue overlapping intervals in different order;
                // interval values never depend on cross-thread arrival ordering.
                const qint64 duration=s.end-s.begin;
                const bool spike=s.kind==PerformanceSample::Marker||(s.kind==PerformanceSample::Turn&&duration>33334)||(s.kind==PerformanceSample::Paint&&duration>=50000)||(s.kind==PerformanceSample::Heartbeat&&duration>=50000);
                if(episode&&s.context!=episode->context)close(false);
                if(episode&&s.active&&!spike&&(s.kind==episode->kind||episode->kind==PerformanceSample::Marker)&&s.end>episode->last+AfterUs)close(true);
                if(episode){append(*episode,s);episode->end=std::max(episode->end,s.end);}
                if(s.kind==PerformanceSample::Turn){if(s.active)active+=previousActive?std::max<qint64>(0,s.end-lastTurnEnd):duration;lastTurnEnd=std::max<qint64>(lastTurnEnd,s.end);previousActive=s.active;}
                if(!s.active){if(s.kind==PerformanceSample::Turn){bucketBegin=0;bucketCount=bucketBad=0;}continue;}
                if(s.kind!=PerformanceSample::Marker)metrics[{s.context,kindName(s.kind)}].add(duration);
                if(s.kind==PerformanceSample::Turn&&s.progressed)metrics[{s.context,"World update"}].add(duration);
                bool sustained=false;
                if(s.kind==PerformanceSample::Turn&&s.progressed){
                    if(!bucketBegin)bucketBegin=s.begin;
                    ++bucketCount;if(duration>Budget)++bucketBad;
                    if(s.end-bucketBegin>=1000000){sustained=bucketCount>=10&&bucketBad*5>=bucketCount;bucketBegin=s.end;bucketCount=bucketBad=0;}
                }
                const bool issue=s.kind==PerformanceSample::Marker||(s.kind==PerformanceSample::Turn&&(duration>33334||sustained))||(s.kind==PerformanceSample::Paint&&duration>=50000)||(s.kind==PerformanceSample::Heartbeat&&duration>=50000);
                if(issue){
                    if(!episode){
                        episode=std::make_unique<Episode>();auto& e=*episode;e.kind=s.kind;e.id=::id("I-");e.context=s.context;e.action=s.action;e.symptom=sustained?"Sustained owner slowdown":symptom(s);e.begin=std::max(origin,s.begin-BeforeUs);
                        if(!history.empty()&&history.front().begin>e.begin)e.clipped=true;
                        for(const auto& prior:history)if(prior.end>=e.begin&&prior.context==e.context)append(e,prior);
                        append(e,s);e.end=s.end;
                    }
                    episode->last=std::max(episode->last,s.end);episode->peak=std::max(episode->peak,duration);++episode->bad;
                    if(duration>Budget){if(episode->delays.size()<int(DetailLimit))episode->delays.append({s.begin+Budget,s.end});else episode->clipped=true;}
                }
                history.push_back(s);
                while(history.size()>HistoryLimit||(!history.empty()&&history.front().end<s.end-BeforeUs))history.pop_front();
            }
            const auto time=now();
            if(stop){close(false);flush(true);break;}
            if(time-lastFlush>=1000000){flush(false);lastFlush=time;}
        }
    }catch(const std::exception& e){
        {std::lock_guard<std::mutex> lock(mutex_);error_=QString::fromUtf8(e.what());}
        if(store)try{store->execute("UPDATE sessions SET error=?,updated_utc=? WHERE id=?",{error(),utc(),sessionId_});}catch(...){}
    }
}
