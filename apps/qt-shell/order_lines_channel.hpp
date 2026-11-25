#pragma once
#include "../../protocols/include/mnm/order_lines_v3.h"
#include <QFile>
#include <QPoint>
#include <QRect>
#include <array>
#include <cstdint>
#include <optional>
#include <memory>
#include <vector>
struct OrderLine {std::uint32_t slot=0,kind=0;QPoint from,to;};
struct CreatureStatus {std::uint32_t slot=0,kind=0,type=0,targetType=0;QPoint point;bool selected=false;};
struct OrderLines {std::uint32_t sequence=0,tick=0;std::uint64_t generation=0,nonce=0;QSize canvas;QRect viewport;std::array<std::uint32_t,14> camera{};std::vector<OrderLine> lines;std::vector<CreatureStatus> statuses;};
using OrderLinesSnapshot=std::shared_ptr<const OrderLines>;
// Exact-frame wire decoder. Time is not a validity condition for immutable frames.
class OrderLinesChannel {
public:
 ~OrderLinesChannel(){close();}
 void close(){if(words_)file_.unmap(reinterpret_cast<uchar*>(words_));words_=nullptr;file_.close();}
 bool isOpen() const{return words_!=nullptr;}
 bool open(const QString& path){
  close();file_.setFileName(path);
  if(!file_.open(QIODevice::ReadOnly)||file_.size()!=MNM_ORDER_PRESENT_BYTES){close();return false;}
  words_=reinterpret_cast<std::uint32_t*>(file_.map(0,MNM_ORDER_PRESENT_BYTES));
  if(!words_||!mnm_order_present_header(words_)){close();return false;}return true;
 }
 bool create(const QString& path){
  close();file_.setFileName(path);if(!file_.open(QIODevice::ReadWrite|QIODevice::Truncate))return false;
  std::array<std::uint32_t,MNM_ORDER_PRESENT_WORDS> initial{};
  initial[0]=MNM_ORDER_LINES_MAGIC0;initial[1]=MNM_ORDER_PRESENT_MAGIC1;initial[2]=3;initial[3]=MNM_ORDER_PRESENT_BYTES;
  initial[4]=MNM_ORDER_PRESENT_SLOTS;initial[5]=MNM_ORDER_PRESENT_FRAME_BYTES;
  for(unsigned slot=0;slot<MNM_ORDER_PRESENT_SLOTS;++slot){auto* f=initial.data()+MNM_ORDER_PRESENT_HEADER+slot*MNM_ORDER_PRESENT_FRAME_WORDS;
   f[0]=MNM_ORDER_LINES_MAGIC0;f[1]=MNM_ORDER_PRESENT_FRAME_MAGIC1;f[2]=3;f[3]=MNM_ORDER_PRESENT_FRAME_BYTES;
  }
  if(file_.write(reinterpret_cast<const char*>(initial.data()),MNM_ORDER_PRESENT_BYTES)!=MNM_ORDER_PRESENT_BYTES||!file_.flush()){close();return false;}
  words_=reinterpret_cast<std::uint32_t*>(file_.map(0,MNM_ORDER_PRESENT_BYTES));return words_!=nullptr;
 }
 std::optional<OrderLines> read(std::uint64_t generation,std::uint64_t nonce) const{
  if(!words_||!generation||!nonce||!mnm_order_present_header(words_))return {};
  for(unsigned i=6;i<MNM_ORDER_PRESENT_HEADER;++i)if(words_[i])return {};
  const unsigned slot=unsigned(generation%MNM_ORDER_PRESENT_SLOTS);
  const auto* frame=words_+MNM_ORDER_PRESENT_HEADER+slot*MNM_ORDER_PRESENT_FRAME_WORDS;
  if(!mnm_order_present_frame_header(frame))return {};
  const auto seq=__atomic_load_n(frame+4,__ATOMIC_ACQUIRE);if(!seq||(seq&1))return {};
  std::array<std::uint32_t,MNM_ORDER_PRESENT_FRAME_WORDS-5> data;
  for(unsigned i=0;i<data.size();++i)data[i]=__atomic_load_n(frame+5+i,__ATOMIC_RELAXED);
  __atomic_thread_fence(__ATOMIC_ACQUIRE);if(seq!=__atomic_load_n(frame+4,__ATOMIC_ACQUIRE))return {};
  if(data[0]!=1||data[2]>256||data[28]>256||!((data[3]==800&&data[4]==600)||(data[3]==640&&data[4]==480))||data[23]>=8)return {};
  if(data[5]>=data[7]||data[6]>=data[8]||data[7]>data[3]||data[8]>data[4])return {};
  if((std::uint64_t(data[25])<<32|data[24])!=generation||(std::uint64_t(data[27])<<32|data[26])!=nonce)return {};
  for(unsigned i=29;i<35;++i)if(data[i])return {};
  for(unsigned i=0;i<4;++i)if(data[5+i]!=data[9+i])return {};
  if(data[13]>3||data[20]!=data[7]-data[5]||data[21]!=data[8]-data[6])return {};
  OrderLines out;out.generation=generation;out.nonce=nonce;out.sequence=seq;out.tick=data[1];out.canvas=QSize(int(data[3]),int(data[4]));
  out.viewport=QRect(int(data[5]),int(data[6]),int(data[7]-data[5]),int(data[8]-data[6]));
  for(unsigned i=0;i<14;++i)out.camera[i]=data[9+i];
  std::array<bool,256> seen{};
  const auto signedWord=[](std::uint32_t n){return n<=0x7fffffffu?int(n):-1-int(~n);};
  for(unsigned i=0;i<data[2];++i){
   const auto* r=data.data()+35+i*6;
   if(!r[0]||r[0]>256||seen[r[0]-1]||r[1]<1||r[1]>3)return {};
   for(unsigned j=2;j<6;++j)if(signedWord(r[j]) < -65536||signedWord(r[j])>65536)return {};
   seen[r[0]-1]=true;out.lines.push_back({r[0],r[1],{signedWord(r[2]),signedWord(r[3])},{signedWord(r[4]),signedWord(r[5])}});
  }
  const unsigned statusStart=MNM_ORDER_PRESENT_STATUS_OFFSET-5;
  for(unsigned i=35+data[2]*6;i<statusStart;++i)if(data[i])return {};
  std::array<bool,256> statusSeen{};
  for(unsigned i=0;i<data[28];++i){const auto* r=data.data()+statusStart+i*8;
   if(!r[0]||r[0]>256||statusSeen[r[0]-1]||seen[r[0]-1]||r[1]<1||r[1]>3||r[4]>1||r[5]>=27||r[6]>27||r[7]||(r[1]!=1&&r[6]))return {};
   for(unsigned j=2;j<4;++j)if(signedWord(r[j]) < -65536||signedWord(r[j])>65536)return {};
   statusSeen[r[0]-1]=true;
   out.statuses.push_back({r[0],r[1],r[5],r[6],{signedWord(r[2]),signedWord(r[3])},r[4]!=0});
  }
  for(unsigned i=statusStart+data[28]*8;i<data.size();++i)if(data[i])return {};
  return out;
 }
private:
 QFile file_;std::uint32_t* words_=nullptr;
};
