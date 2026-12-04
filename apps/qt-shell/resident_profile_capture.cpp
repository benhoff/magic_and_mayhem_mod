#include "resident_profile_capture.hpp"
#include "profile_capture_codec.hpp"
#include <QByteArray>
#include <QElapsedTimer>
#include <QFile>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <stdexcept>
#include <algorithm>
struct ResidentProfileCapture::State {
    struct Job {std::uint64_t generation,chunk;unsigned source,request;QByteArray bytes;};
    QString path,error;unsigned codecVersion=0;
    mutable std::mutex mutex;std::condition_variable ready;
    std::deque<Job> jobs;std::thread worker;
    std::uint64_t limit,queued=0,peakQueued=0,accepted=0,written=0,rawBytes=8,fileBytes=8,acceptedChunks=0,writtenChunks=0;
    const std::uint64_t referenceNonce;
    const std::uint64_t storedLimit,rawLimit;
    double workerMs=0;const bool sources,prefix;bool stopping=false,opened=false,truncated=false,finished=false,worldLimitReached=false;
    std::uint64_t worldLimit=0;
    unsigned headerSize()const{return prefix?mnm::profile::HeaderSize:sources?32:20;}
    explicit State(QString p,std::uint64_t bytes,bool chunks,std::uint64_t nonce)
        :path(std::move(p)),limit(bytes),referenceNonce(nonce),
         storedLimit(nonce?64ull*1024*1024:16ull*1024*1024*1024),
         rawLimit(nonce?512ull*1024*1024:16ull*1024*1024*1024),
         sources(chunks),prefix(nonce || (chunks&&qEnvironmentVariableIntValue("MNM_ACCEPTANCE_CAMPAIGN")==1)
                                || qEnvironmentVariableIntValue("MNM_RESIDENT_CAPTURE_PREFIX")==1){
        if(bytes<128 || bytes>256ull*1024*1024)throw std::runtime_error("Resident capture queue bound");
        const auto configured=qEnvironmentVariable("MNM_RESIDENT_CAPTURE_MAX_WORLDS");
        if(!configured.isEmpty()){
            bool okay=false;worldLimit=configured.toULongLong(&okay);
            if(!okay||worldLimit<1||worldLimit>8192)throw std::runtime_error("Resident capture World limit outside1..8192");
        }
        if(referenceNonce){
            if(!sources || !worldLimit || worldLimit>256)
                throw std::invalid_argument("Resident reference capture requires source chunks and a World limit in 1..256");
            rawBytes=fileBytes=16;
        }
        worker=std::thread([this]{run();});
        std::unique_lock<std::mutex> lock(mutex);ready.wait(lock,[&]{return opened || !error.isEmpty();});
    }
    void run(){
        try {
            auto codec=prefix?std::make_unique<mnm::profile::Encoder>():nullptr;
            QByteArray preamble(referenceNonce?"MNMPROF5":prefix?"MNMPROF4":sources?"MNMPROF3":"MNMPROF2",8);
            if(referenceNonce){
                preamble.resize(16);
                qToLittleEndian<quint64>(referenceNonce,preamble.data()+8);
            }
            QFile file(path);
            if(!file.open(QIODevice::WriteOnly|QIODevice::NewOnly) || file.write(preamble)!=preamble.size())
                throw std::runtime_error("Cannot create compressed resident corpus");
            {std::lock_guard<std::mutex> lock(mutex);codecVersion=codec?codec->version():0;opened=true;ready.notify_all();}
            for(;;){
                Job job;
                {std::unique_lock<std::mutex> lock(mutex);ready.wait(lock,[&]{return stopping || !jobs.empty();});
                    if(jobs.empty()){break;}
                    job=std::move(jobs.front());jobs.pop_front();}
                QElapsedTimer timer;timer.start();QByteArray compressed,header;
                if(codec){auto encoded=codec->encode(job.bytes);header=mnm::profile::header(job.generation,job.chunk,job.source,job.request,encoded);compressed=std::move(encoded.packed);}
                else compressed=qCompress(job.bytes,1);
                const auto overhead=prefix?std::uint64_t(job.bytes.size())/128+1024:std::uint64_t(job.bytes.size())/1000+128;
                if(compressed.isEmpty() || std::uint64_t(compressed.size())>std::uint64_t(job.bytes.size())+overhead)
                    throw std::runtime_error("Resident capture compression extent");
                {std::lock_guard<std::mutex> lock(mutex);if(headerSize()+std::uint64_t(compressed.size())>storedLimit-fileBytes){truncated=true;jobs.clear();queued=0;break;}}
                if(!codec){header=QByteArray(headerSize(),0);for(unsigned i=0;i<8;++i)header[int(i)]=char(job.generation>>(i*8));
                const unsigned fields[]={job.source,job.request,unsigned(compressed.size())};
                if(sources)for(unsigned i=0;i<8;++i)header[int(8+i)]=char(job.chunk>>(i*8));
                for(unsigned k=0;k<3;++k)for(unsigned i=0;i<4;++i)header[int((sources?16:8)+k*4+i)]=char(fields[k]>>(i*8));}
                if(file.write(header)!=header.size() || file.write(compressed)!=compressed.size())throw std::runtime_error("Resident capture worker write");
                {std::lock_guard<std::mutex> lock(mutex);queued-=std::uint64_t(job.bytes.size());if(job.chunk)++writtenChunks;else ++written;fileBytes+=header.size()+std::uint64_t(compressed.size());workerMs+=double(timer.nsecsElapsed())/1000000.;}
            }
            if(!file.flush())throw std::runtime_error("Resident capture worker flush");
            {std::lock_guard<std::mutex> lock(mutex);finished=true;ready.notify_all();}
        }catch(const std::exception& e){std::lock_guard<std::mutex> lock(mutex);error=e.what();jobs.clear();queued=0;finished=true;ready.notify_all();}
    }
    void finish(){ {std::lock_guard<std::mutex> lock(mutex);stopping=true;ready.notify_all();}if(worker.joinable())worker.join(); }
    ~State(){finish();}
};
ResidentProfileCapture::ResidentProfileCapture(const QString& path,std::uint64_t queueBytes,bool sourceChunks,
                                                std::uint64_t referenceNonce)
    :state_(std::make_unique<State>(path,queueBytes,sourceChunks,referenceNonce)){}
ResidentProfileCapture::~ResidentProfileCapture()=default;
bool ResidentProfileCapture::enqueue(std::uint64_t generation,const std::vector<std::uint8_t>& source,const std::vector<std::uint8_t>& request){
    return append(generation,source,request,false);
}
bool ResidentProfileCapture::enqueueSource(std::uint64_t generation,const std::vector<std::uint8_t>& source){return append(generation,source,{},true);}
bool ResidentProfileCapture::append(std::uint64_t generation,const std::vector<std::uint8_t>& source,const std::vector<std::uint8_t>& request,bool prefix){
    auto& s=*state_;const auto size=std::uint64_t(source.size())+request.size();
    std::lock_guard<std::mutex> lock(s.mutex);
    if(s.stopping || s.truncated || !s.error.isEmpty())return false;
    // An explicit recording prefix is an I/O limit, never an engine limit.
    // Stop accepting complete subsequent Worlds without truncating the prefix.
    if(s.worldLimit && s.accepted>=s.worldLimit){
        // Reference captures also keep source-only draws after the final World.
        if(!s.referenceNonce || !prefix) s.worldLimitReached=true;
        if(s.worldLimitReached) return false;
    }
    if(generation!=s.accepted+1 || source.size()<16 || source.size()>16*1024*1024 || (prefix?(!s.sources || !request.empty()):request.size()<64) || request.size()>197184){s.error="Resident capture generation/extent";return false;}
    if(s.accepted+s.acceptedChunks>=8192 || size+s.headerSize()>s.rawLimit-s.rawBytes || size>s.limit-s.queued){s.truncated=true;return false;}
    State::Job job{generation,prefix?s.acceptedChunks+1:0,unsigned(source.size()),unsigned(request.size()),{}};
    job.bytes.reserve(qsizetype(size));job.bytes.append(reinterpret_cast<const char*>(source.data()),qsizetype(source.size()));job.bytes.append(reinterpret_cast<const char*>(request.data()),qsizetype(request.size()));
    s.jobs.push_back(std::move(job));if(prefix)++s.acceptedChunks;else ++s.accepted;s.rawBytes+=size+s.headerSize();s.queued+=size;s.peakQueued=std::max(s.peakQueued,s.queued);s.ready.notify_all();return true;
}
void ResidentProfileCapture::finish(){state_->finish();}
QJsonObject ResidentProfileCapture::report() const {
    const auto& s=*state_;std::lock_guard<std::mutex> lock(s.mutex);
    return {{"path",s.path},{"format",s.referenceNonce?5:s.prefix?4:s.sources?3:2},{"codec",s.prefix?"zstd-prefix-sha256-v1":"qcompress-v1"},{"codec_version",int(s.codecVersion)},{"codec_level",s.prefix?3:1},{"accepted_source_chunks",double(s.acceptedChunks)},{"written_source_chunks",double(s.writtenChunks)},{"error",s.error},{"accepted_worlds",double(s.accepted)},{"written_worlds",double(s.written)},
        {"raw_bytes",double(s.rawBytes)},{"file_bytes",double(s.fileBytes)},{"queue_bytes",double(s.queued)},
        {"peak_queue_bytes",double(s.peakQueued)},{"queue_limit_bytes",double(s.limit)},{"truncated",s.truncated},
        {"finished",s.finished},{"complete",s.finished && s.error.isEmpty() && !s.truncated && s.accepted==s.written && s.acceptedChunks==s.writtenChunks},
        {"world_limit",double(s.worldLimit)},{"world_limit_reached",s.worldLimitReached},{"bounded_prefix",s.worldLimit!=0},
        {"compression_write_cpu_wall_ms",s.workerMs}};
}
