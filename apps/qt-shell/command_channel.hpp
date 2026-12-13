#pragma once
#include "../../protocols/include/mnm/render_commands_v1.h"
#include "../../protocols/include/mnm/render_command_ring.h"
#include <QFile>
#include <QByteArray>
// One native reader per launch; mapping survives until producer has exited.
class CommandChannel final {
public:
    quint32 version() const{return version_;}
    ~CommandChannel();
    bool create(const QString& path,quint32 session,quint32 version=1);
    bool open(const QString& path);
    QByteArray poll(quint32 budget=MNM_RENDER_COMMANDS_V1_POLL_BYTES);
    // Copy at most one streaming fragment without advancing decoder input.
    void prefetch(quint32 budget);
    // Observe terminal producer state without consuming/acknowledging bytes.
    void requireProducerHealthy() const;
    void cancel();
    quint32 state() const{return state_;}
    quint32 reason() const{return reason_;}
    // Logical input cursor, excluding ring bytes copied ahead of the decoder.
    quint32 consumed() const{return consumed_-quint32(buffered_.size());}
    bool drained() const{return buffered_.isEmpty() && consumed_==published_;}
    QString error() const{return error_;}
private:
    QByteArray read(quint32 budget,bool ahead);
    QByteArray buffered_;
    bool map();
    void validate() const;
    QFile file_;uchar* mapping_=nullptr;quint32 session_=0,consumed_=0,published_=0,state_=0,reason_=0;
    QString error_;
    quint32 version_=1,size_=MNM_RENDER_COMMANDS_V1_SIZE;
    mnm_ring_reader ring_{};
};
