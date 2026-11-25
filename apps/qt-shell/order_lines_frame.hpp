#pragma once
#include "order_lines_channel.hpp"
#include <utility>
// Render-owner service. Freeze numeric data with a completed World image before
// the GUI can stall or the source ring can wrap. One cached World, never history.
class OrderLinesFrameCapture final {
public:
 explicit OrderLinesFrameCapture(QString path):path_(std::move(path)){}
 OrderLinesSnapshot capture(std::uint64_t generation,std::uint64_t nonce,QSize canvas){
  if(!generation||!nonce||canvas.isEmpty()){current_.reset();return {};}
  if(current_&&current_->generation==generation&&current_->nonce==nonce&&current_->canvas==canvas)return current_;
  current_.reset();
  // Startup creates presentation before the optional Menu sidecar. Retry only
  // until that file exists; reads never create, truncate or write its bytes.
  if(!channel_.isOpen()&&!channel_.open(path_))return {};
  auto data=channel_.read(generation,nonce);
  if(data&&data->canvas==canvas)current_=std::make_shared<const OrderLines>(std::move(*data));
  return current_;
 }
private:
 QString path_;OrderLinesChannel channel_;OrderLinesSnapshot current_;
};
