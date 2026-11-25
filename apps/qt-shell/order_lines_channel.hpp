#pragma once
#include "../../protocols/include/mnm/order_lines_v1.h"
#include <QElapsedTimer>
#include <QFile>
#include <QPoint>
#include <QRect>
#include <array>
#include <cstdint>
#include <optional>
#include <vector>
struct OrderLine {std::uint32_t slot=0,kind=0;QPoint from,to;};
struct OrderLines {std::uint32_t sequence=0,tick=0;QSize canvas;QRect viewport;std::array<std::uint32_t,14> camera{};std::vector<OrderLine> lines;};
// Session-side wire decoder. Presentation sees only owned coordinates/kinds.
class OrderLinesChannel {
public:
 ~OrderLinesChannel(){close();}
 void close(){if(words_)file_.unmap(reinterpret_cast<uchar*>(words_));words_=nullptr;file_.close();sequence_=0;publication_.invalidate();}
 bool create(const QString& path){
  close();file_.setFileName(path);if(!file_.open(QIODevice::ReadWrite|QIODevice::Truncate))return false;
  std::array<std::uint32_t,MNM_ORDER_LINES_WORDS> initial{};
  initial[0]=MNM_ORDER_LINES_MAGIC0;initial[1]=MNM_ORDER_LINES_MAGIC1;initial[2]=1;initial[3]=MNM_ORDER_LINES_BYTES;
  if(file_.write(reinterpret_cast<const char*>(initial.data()),MNM_ORDER_LINES_BYTES)!=MNM_ORDER_LINES_BYTES||!file_.flush()){close();return false;}
  words_=reinterpret_cast<std::uint32_t*>(file_.map(0,MNM_ORDER_LINES_BYTES));return words_!=nullptr;
 }
 std::optional<OrderLines> read() const{
  if(!words_||!mnm_order_lines_header(words_))return {};
  const auto seq=__atomic_load_n(words_+4,__ATOMIC_ACQUIRE);if(!seq||(seq&1))return {};
  std::array<std::uint32_t,MNM_ORDER_LINES_WORDS-5> data;
  for(unsigned i=0;i<data.size();++i)data[i]=__atomic_load_n(words_+5+i,__ATOMIC_RELAXED);
  __atomic_thread_fence(__ATOMIC_ACQUIRE);if(seq!=__atomic_load_n(words_+4,__ATOMIC_ACQUIRE))return {};
  if(data[0]!=1||data[2]>256||!((data[3]==800&&data[4]==600)||(data[3]==640&&data[4]==480))||data[23]>=8)return {};
  if(data[5]>=data[7]||data[6]>=data[8]||data[7]>data[3]||data[8]>data[4])return {};
  for(unsigned i=24;i<27;++i)if(data[i])return {};
  for(unsigned i=0;i<4;++i)if(data[5+i]!=data[9+i])return {};
  if(data[13]>3||data[20]!=data[7]-data[5]||data[21]!=data[8]-data[6])return {};
  OrderLines out;out.sequence=seq;out.tick=data[1];out.canvas=QSize(int(data[3]),int(data[4]));
  out.viewport=QRect(int(data[5]),int(data[6]),int(data[7]-data[5]),int(data[8]-data[6]));
  for(unsigned i=0;i<14;++i)out.camera[i]=data[9+i];
  std::array<bool,256> seen{};
  const auto signedWord=[](std::uint32_t n){return n<=0x7fffffffu?int(n):-1-int(~n);};
  for(unsigned i=0;i<data[2];++i){
   const auto* r=data.data()+27+i*6;
   if(!r[0]||r[0]>256||seen[r[0]-1]||r[1]<1||r[1]>3)return {};
   for(unsigned j=2;j<6;++j)if(signedWord(r[j]) < -65536||signedWord(r[j])>65536)return {};
   seen[r[0]-1]=true;out.lines.push_back({r[0],r[1],{signedWord(r[2]),signedWord(r[3])},{signedWord(r[4]),signedWord(r[5])}});
  }
  for(unsigned i=27+data[2]*6;i<data.size();++i)if(data[i])return {};
  if(seq!=sequence_){sequence_=seq;publication_.restart();}
  if(!publication_.isValid()||publication_.elapsed()>250)return {};
  return out;
 }
private:
 QFile file_;std::uint32_t* words_=nullptr;
 mutable std::uint32_t sequence_=0;mutable QElapsedTimer publication_;
};
