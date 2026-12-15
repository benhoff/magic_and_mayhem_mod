#pragma once
#include "../../protocols/include/mnm/cursor_shape_v1.h"
#include <QFile>
#include <cstdint>
#include <optional>

struct CursorShapeState {
    std::uint32_t sequence=0;
    std::uint32_t cursorId=MNM_CURSOR_ID_DEFAULT;
    std::uint32_t tick=0;
    bool softwareMode=false;
    bool hidden=false;
};

class CursorShapeChannel {
public:
    ~CursorShapeChannel(){close();}
    void close(){if(words_)file_.unmap(reinterpret_cast<uchar*>(words_));words_=nullptr;file_.close();}
    bool create(const QString& path){
        close();file_.setFileName(path);
        if(!file_.open(QIODevice::ReadWrite|QIODevice::Truncate))return false;
        const std::uint32_t header[16]={MNM_CURSOR_SHAPE_MAGIC0,MNM_CURSOR_SHAPE_MAGIC1,1u,MNM_CURSOR_SHAPE_BYTES};
        if(file_.write(reinterpret_cast<const char*>(header),sizeof(header))!=sizeof(header)||!file_.flush()){close();return false;}
        words_=reinterpret_cast<std::uint32_t*>(file_.map(0,sizeof(header)));return words_!=nullptr;
    }
    std::optional<CursorShapeState> read() const{
        if(!words_||!mnm_cursor_shape_header(words_))return {};
        const auto sequence=__atomic_load_n(words_+4,__ATOMIC_ACQUIRE);
        if(sequence&1u)return {};
        std::uint32_t row[11];
        for(int i=0;i<11;++i)row[i]=__atomic_load_n(words_+5+i,__ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if(sequence!=__atomic_load_n(words_+4,__ATOMIC_ACQUIRE))return {};
        if(row[0]!=1u||row[1]>MNM_CURSOR_ID_MAX||row[2]>1u||row[3]>1u)return {};
        for(int i=5;i<11;++i)if(row[i]!=0u)return {};
        return CursorShapeState{sequence,row[1],row[4],row[2]!=0u,row[3]!=0u||row[1]==MNM_CURSOR_ID_HIDDEN};
    }
private:
    QFile file_;
    std::uint32_t* words_=nullptr;
};
