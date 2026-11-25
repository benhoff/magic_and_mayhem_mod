#pragma once
#include "../../protocols/include/mnm/idle_creatures_v1.h"
#include <QElapsedTimer>
#include <QFile>
#include <cstdint>
#include <optional>
struct IdleCreatures {
    std::uint32_t sequence=0,session=0,owner=0,count=0,ack=0,outcome=0,slot=0,type=0;
    bool ready=false,pending=false;
};
// Session-owned versioned wire. Presentation receives only this semantic value.
class IdleCreaturesChannel {
public:
    ~IdleCreaturesChannel(){close();}
    void close(){
        if(words_){publish(false);file_.unmap(reinterpret_cast<uchar*>(words_));}
        words_=nullptr;file_.close();request_=heartbeat_=sequence_=0;publication_.invalidate();
    }
    bool create(const QString& path){
        close();file_.setFileName(path);
        if(!file_.open(QIODevice::ReadWrite|QIODevice::Truncate))return false;
        const std::uint32_t header[32]={MNM_IDLE_CREATURES_MAGIC0,MNM_IDLE_CREATURES_MAGIC1,1,MNM_IDLE_CREATURES_BYTES};
        if(file_.write(reinterpret_cast<const char*>(header),sizeof(header))!=sizeof(header)||!file_.flush()){close();return false;}
        words_=reinterpret_cast<std::uint32_t*>(file_.map(0,sizeof(header)));
        return words_!=nullptr;
    }
    void heartbeat(bool alive){
        if(!alive){expectedSession_=0;expectedOwner_=80;}
        publish(alive);
    }
    std::optional<IdleCreatures> read() const{
        if(!words_||!mnm_idle_creatures_header(words_))return {};
        const auto seq=__atomic_load_n(words_+16,__ATOMIC_ACQUIRE);
        if(!seq||(seq&1))return {};
        std::uint32_t row[15];for(unsigned i=0;i<15;++i)row[i]=__atomic_load_n(words_+17+i,__ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if(seq!=__atomic_load_n(words_+16,__ATOMIC_ACQUIRE))return {};
        for(unsigned i=8;i<15;++i)if(row[i])return {};
        for(unsigned i=12;i<16;++i)if(words_[i])return {};
        if(row[0]>1||row[3]>256||row[5]>MNM_IDLE_REFUSED||row[6]>256||
           (row[0]&&(!row[1]||row[2]>=80))||
           (row[5]==MNM_IDLE_FOUND&&(!row[6]||row[7]>=27)))return {};
        if(seq!=sequence_){sequence_=seq;publication_.restart();}
        if(!publication_.isValid()||publication_.elapsed()>500)return {};
        return IdleCreatures{seq,row[1],row[2],row[3],row[4],row[5],row[6],row[7],row[0]!=0,request_!=row[4]};
    }
    bool findNext(){
        const auto state=read();
        if(!state||!state->ready||state->pending||request_==UINT32_MAX)return false;
        expectedSession_=state->session;expectedOwner_=state->owner;++request_;publish(true);return true;
    }
private:
    void publish(bool alive){
        if(!words_)return;
        auto seq=__atomic_load_n(words_+4,__ATOMIC_RELAXED);
        __atomic_store_n(words_+4,seq+1,__ATOMIC_SEQ_CST);
        const std::uint32_t row[7]={alive,++heartbeat_,request_,expectedSession_,expectedOwner_,0,0};
        for(unsigned i=0;i<7;++i)__atomic_store_n(words_+5+i,row[i],__ATOMIC_RELAXED);
        __atomic_store_n(words_+4,seq+2,__ATOMIC_RELEASE);
    }
    QFile file_;
    std::uint32_t* words_=nullptr;
    std::uint32_t request_=0,heartbeat_=0,expectedSession_=0,expectedOwner_=80;
    mutable std::uint32_t sequence_=0;
    mutable QElapsedTimer publication_;
};
