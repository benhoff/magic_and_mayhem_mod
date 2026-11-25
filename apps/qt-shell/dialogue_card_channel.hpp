#pragma once
#include "dialogue_card.hpp"
#include "../../protocols/include/mnm/dialogue_card_v1.h"
#include <QFile>
class DialogueCardChannel {
public:
    ~DialogueCardChannel(){close();}
    void close(){if(words_)file_.unmap(reinterpret_cast<uchar*>(words_));words_=nullptr;file_.close();}
    bool create(const QString& path){
        close();file_.setFileName(path);
        if(!file_.open(QIODevice::ReadWrite|QIODevice::Truncate))return false;
        const std::uint32_t header[16]={MNM_DIALOGUE_CARD_MAGIC0,MNM_DIALOGUE_CARD_MAGIC1,1,MNM_DIALOGUE_CARD_BYTES};
        if(file_.write(reinterpret_cast<const char*>(header),sizeof(header))!=sizeof(header)||!file_.flush()){close();return false;}
        words_=reinterpret_cast<std::uint32_t*>(file_.map(0,sizeof(header)));return words_!=nullptr;
    }
    std::optional<DialogueCard> read() const{
        if(!words_||!mnm_dialogue_card_header(words_))return {};
        const auto sequence=__atomic_load_n(words_+4,__ATOMIC_ACQUIRE);
        if(sequence&1)return {};
        std::uint32_t row[11];for(int i=0;i<11;++i)row[i]=__atomic_load_n(words_+5+i,__ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if(sequence!=__atomic_load_n(words_+4,__ATOMIC_ACQUIRE)||row[0]!=1||!row[1]||row[2]<1||row[2]>2||row[9]||row[10])return {};
        const auto w=row[7],h=row[8];
        if(!((w==800&&h==600)||(w==640&&h==480))||!row[5]||!row[6]||row[5]>w||row[6]>h||row[3]>w-row[5]||row[4]>h-row[6])return {};
        return DialogueCard{sequence,row[1],row[2],QRect(int(row[3]),int(row[4]),int(row[5]),int(row[6])),QSize(int(w),int(h))};
    }
private:
    QFile file_;
    std::uint32_t* words_=nullptr;
};
