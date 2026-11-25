#pragma once
#include "creature_hover.hpp"
#include "../../protocols/include/mnm/creature_hover_v1.h"
#include <QFile>
class CreatureHoverChannel {
public:
    ~CreatureHoverChannel(){close();}
    void close(){if(words_)file_.unmap(reinterpret_cast<uchar*>(words_));words_=nullptr;file_.close();}
    bool create(const QString& path){
        close();file_.setFileName(path);
        if(!file_.open(QIODevice::ReadWrite|QIODevice::Truncate))return false;
        const std::uint32_t header[16]={MNM_CREATURE_HOVER_MAGIC0,MNM_CREATURE_HOVER_MAGIC1,1,MNM_CREATURE_HOVER_BYTES};
        if(file_.write(reinterpret_cast<const char*>(header),sizeof(header))!=sizeof(header)||!file_.flush()){close();return false;}
        words_=reinterpret_cast<std::uint32_t*>(file_.map(0,sizeof(header)));return words_!=nullptr;
    }
    std::optional<CreatureHover> read() const{
        if(!words_||!mnm_creature_hover_header(words_))return {};
        const auto sequence=__atomic_load_n(words_+4,__ATOMIC_ACQUIRE);
        if(sequence&1)return {};
        std::uint32_t row[11];for(int i=0;i<11;++i)row[i]=__atomic_load_n(words_+5+i,__ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if(sequence!=__atomic_load_n(words_+4,__ATOMIC_ACQUIRE)||row[0]!=1||!row[1]||!row[2]||row[2]>256||row[3]>=27||row[5]>1600||row[6]>1200||row[7]>3)return {};
        return CreatureHover{sequence,row[1],row[2],row[3],row[4],QPoint(int(row[5]),int(row[6])),{row[7],row[8],row[9],row[10]}};
    }
private:
    QFile file_;
    std::uint32_t* words_=nullptr;
};
