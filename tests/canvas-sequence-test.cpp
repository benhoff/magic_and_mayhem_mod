#include "../compat/legacy/canvas_producers.hpp"
#include "../renderer/canvas_sequence.hpp"
#include "../protocols/include/mnm/canvas_producers_v2.h"
#include <iostream>
#include <algorithm>
#include <stdexcept>
#include <fstream>
#include "clipped-word-grayscale-cases.hpp"
namespace {
void expect(bool b) {
  if (!b)
    throw std::runtime_error("Canvas sequence assertion failed");
}
template <class F> void refuses(F f) {
  bool failed = false;
  try {
    f();
  } catch (const std::exception &) {
    failed = true;
  }
  expect(failed);
}
mnm::legacy::CanvasProducer encodedFrame(bool indexed = false) {
  mnm::legacy::CanvasProducer c{};
  c.payload.resize(indexed ? 52 : 54);
  auto put = [&](unsigned at, unsigned value) {
    for (unsigned k = 0; k < 4; ++k) c.payload[at+k] = std::uint8_t(value >> (k*8));
  };
  c.fields[19] = c.payload.size();
  put(0, c.payload.size()); put(4, 2); put(8, 1);
  put(40, 48); put(44, 50); c.payload[48] = 0; c.payload[49] = 2;
  if (indexed) { c.payload[50] = 1; c.payload[51] = 2; }
  else { c.payload[50] = 0; c.payload[51] = 0xf8; c.payload[52] = 0x1f; c.payload[53] = 0; }
  return c;
}
void decodedFrameCache() {
  using namespace mnm;
  legacy::CanvasFrameCache cache({2, 4096});
  auto a = encodedFrame(); const auto first = cache.frame(a, false);
  expect(cache.frame(a, false) == first && cache.stats().decodes == 1 && cache.stats().hits == 1);
  legacy::CanvasFrameCache callerOwned;
  const auto retained = callerOwned.frame(a, false);
  a.payload[50] = 0x99;
  expect(callerOwned.frame(a, false) != retained);
  a.payload[50] = 0;
  expect(callerOwned.frame(a, false) == retained && callerOwned.stats().decodes == 2);
  // Caller mutation changes the exact key; both key and decoded output own data.
  auto b = a; b.payload[50] = 0x34;
  auto second = cache.frame(b, false);
  expect(second != first && std::get<std::vector<std::uint16_t>>(first->pixels)[0] == 0xf800);
  cache.frame(a, false); // A becomes most recent: C must evict B, not A.
  auto c = a; c.payload[50] = 0x56; cache.frame(c, false);
  expect(cache.stats().evictions == 1 && cache.stats().frames == 2);
  expect(cache.frame(a, false) == first);
  expect(cache.frame(b, false) != second && cache.stats().decodes == 4);
  expect(std::get<std::vector<std::uint16_t>>(second->pixels)[0] == 0xf834); // survives eviction
  auto malformed = a; malformed.payload[40] = 39;
  const auto before = cache.stats();
  refuses([&] { cache.frame(malformed, false); });
  refuses([&] { cache.frame(malformed, false); });
  expect(cache.stats().decodes == before.decodes && cache.stats().evictions == before.evictions);
  malformed = a; malformed.payload.pop_back(); refuses([&] { cache.frame(malformed, false); });
  malformed = a; malformed.fields[19]++; refuses([&] { cache.frame(malformed, false); });
  malformed = a; malformed.payload[28] = 1; refuses([&] { cache.frame(malformed, false); });
  legacy::CanvasFrameCache measure;
  measure.frame(a, false); const auto bytes = measure.stats().bytes;
  legacy::CanvasFrameCache bounded({4, bytes}); bounded.frame(a, false); bounded.frame(b, false);
  expect(bounded.stats().frames == 1 && bounded.stats().bytes == bytes && bounded.stats().evictions == 1);
  legacy::CanvasFrameCache bypass({1, bytes-1}); bypass.frame(a, false); bypass.frame(a, false);
  expect(bypass.stats().decodes == 2 && bypass.stats().bypasses == 2 && !bypass.stats().frames && !bypass.stats().bytes);
  // One zero-sized encoded frame is valid with either storage tag.
  legacy::CanvasProducer empty{}; empty.payload.resize(40); empty.payload[0] = 40; empty.fields[19] = 40;
  legacy::CanvasFrameCache tagged;
  const auto direct = tagged.frame(empty, false), indexed = tagged.frame(empty, true);
  expect(direct != indexed && tagged.stats().decodes == 2);
  expect(std::holds_alternative<std::vector<std::uint16_t>>(direct->pixels));
  expect(std::holds_alternative<std::vector<std::uint8_t>>(indexed->pixels));
  refuses([] { legacy::CanvasFrameCache invalid({0, 1}); });
  refuses([] { legacy::CanvasFrameCache invalid({4097, 1}); });
  refuses([] { legacy::CanvasFrameCache invalid({1, 64 * 1024 * 1024 + 1}); });
  // Effect palettes are draw state, not part of the decoded-source cache.
  legacy::CanvasProducerReplay replay([](const auto &) -> std::vector<std::uint8_t> { throw std::runtime_error("Unexpected asset"); });
  legacy::CanvasProducer create{}; create.fields[2]=1; create.fields[3]=7; create.fields[5]=2; create.fields[6]=1; replay.apply(create);
  auto draw=encodedFrame(true); auto &r=draw.fields;
  r[2]=9; r[3]=7; r[12]=2; r[13]=1; r[15]=1; r[17]=1; r[20]=512; draw.payload.resize(r[19]+512);
  draw.payload[r[19]+2]=0x34; draw.payload[r[19]+3]=0x12; replay.apply(draw);
  expect(replay.read(7).pixels[0]==0x1234);
  draw.payload[r[19]+2]=0x78; draw.payload[r[19]+3]=0x56; replay.apply(draw);
  expect(replay.read(7).pixels[0]==0x5678 && replay.frameCacheStats().decodes==1 && replay.frameCacheStats().hits==1);
}
void ownedPacketReferences() {
  using namespace mnm;
  const auto source=encodedFrame();
  std::vector<std::uint8_t> wire(64+96+source.payload.size()+192,0);
  auto put=[&](unsigned p,unsigned v){for(unsigned k=0;k<4;++k)wire[p+k]=std::uint8_t(v>>(k*8));};
  std::copy_n("MNMPRO03",8,wire.begin());put(8,3);put(12,64);put(16,0x40209ca7);put(20,131072);put(24,32);
  put(64,96+source.payload.size());put(68,1);put(72,25);put(120,9);put(140,source.payload.size());put(136,source.payload.size());
  std::copy(source.payload.begin(),source.payload.end(),wire.begin()+160);
  const unsigned start=160+source.payload.size();
  for(unsigned i=0;i<2;++i){auto p=start+i*96;put(p,96);put(p+4,2+i);put(p+8,9);put(p+12,7);put(p+16,1);put(p+20,2);put(p+24,1);put(p+28,2);put(p+48,2);put(p+52,1);put(p+60,1);put(p+76,source.payload.size());}
  legacy::CanvasProducerStream stream{0,{}};
  legacy::appendCanvasProducers(stream,{wire.begin(),wire.begin()+start});
  std::vector<std::uint8_t> tail(wire.begin(),wire.begin()+64);tail.insert(tail.end(),wire.begin()+start,wire.end());
  legacy::appendCanvasProducers(stream,tail);
  expect(stream.operations.size()==3 && stream.ownedPayloads.size()==1 && stream.ownedPayloadBytes==source.payload.size());
  const auto &first=stream.operations[1], &second=stream.operations[2];
  expect(first.payload.empty() && first.ownedPayload==second.ownedPayload && first.ownedPayload==stream.operations[0].ownedPayload);
  expect(first.bytes()==source.payload && first.fields[4]==0 && first.fields[18]==source.payload.size() && first.fields[0]==96+source.payload.size());
  wire[160+50]^=1;expect(first.bytes()==source.payload);wire[160+50]^=1; // owns its snapshot
  legacy::CanvasProducerReplay replay([](const auto &) -> std::vector<std::uint8_t> { throw std::runtime_error("Unexpected asset"); });
  legacy::CanvasProducer create{};create.fields[2]=1;create.fields[3]=7;create.fields[5]=2;create.fields[6]=1;replay.apply(create);
  for(const auto &c:stream.operations)replay.apply(c);
  expect(replay.read(7).pixels[0]==0xf800 && replay.read(7).pixels[1]==0x001f);
  put(start+16,999);refuses([&]{legacy::decodeCanvasProducers(wire,false);});put(start+16,1);
  put(start+68,1);refuses([&]{legacy::decodeCanvasProducers(wire,false);});put(start+68,0);
  put(140,39);refuses([&]{legacy::decodeCanvasProducers(wire,false);});put(140,source.payload.size());
  legacy::CanvasProducerStream bounded{0,{}};bounded.ownedPayloadBytes=16*1024*1024;
  refuses([&]{legacy::appendCanvasProducers(bounded,{wire.begin(),wire.begin()+start});});
  bounded.ownedPayloadBytes=0;for(unsigned i=0;i<2048;++i)bounded.ownedPayloads.emplace(i,create);
  refuses([&]{legacy::appendCanvasProducers(bounded,{wire.begin(),wire.begin()+start});});
}
void rectangularMinimapBorder() {
  using namespace mnm;
  constexpr unsigned width = 256, height = 128, originX = 112, originY = 6;
  constexpr unsigned record = MNM_PRODUCER_HEADER;
  constexpr unsigned meta = record + MNM_PRODUCER_RECORD;
  std::vector<std::uint8_t> wire(meta + MNM_MINIMAP_META_WORDS * 4);
  auto put = [&](unsigned at, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) wire.at(at + i) = std::uint8_t(value >> (i * 8));
  };
  std::copy_n(MNM_PRODUCER_V2_MAGIC, 8, wire.begin());
  put(8, 2); put(12, MNM_PRODUCER_HEADER); put(16, MNM_PRODUCER_BUILD);
  put(20, MNM_PRODUCER_V2_MAX_RECORDS); put(24, 1);
  put(record, wire.size() - record); put(record + 4, 1);
  put(record + 8, MNM_PRODUCER_OWNED_MINIMAP); put(record + 12, 7);
  put(record + 20, width); put(record + 24, height); put(record + 28, width);
  put(record + 72, MNM_MINIMAP_META_WORDS * 4);
  put(record + 76, originX); put(record + 80, originY);
  const int inputs[]{2, 80, 100, 40, 50, 80, 100, originX, originY, 0, 0, 0, 0,
                     0, 0, 0, 0, 0, 800, 600, -1, -1, 1, -1, 1, 1, -1, 1};
  for (unsigned i = 0; i < sizeof(inputs) / sizeof(inputs[0]); ++i)
    put(meta + i * 4, inputs[i]);

  auto pixel = [&](unsigned border) {
    put(meta + MNM_MINIMAP_CAMERA_BORDER_WORD * 4, border);
    const auto stream = legacy::decodeCanvasProducers(wire, false);
    legacy::CanvasProducerReplay replay([](const auto &) -> std::vector<std::uint8_t> {
      throw std::runtime_error("Unexpected asset");
    });
    legacy::CanvasProducer create{};
    create.fields[2] = MNM_PRODUCER_CREATE;
    create.fields[3] = 7;
    create.fields[5] = width;
    create.fields[6] = height;
    replay.apply(create);
    auto fill = create;
    fill.fields[2] = MNM_PRODUCER_FILL;
    fill.fields[12] = width;
    fill.fields[13] = height;
    fill.fields[14] = 0x1234;
    replay.apply(fill);
    replay.apply(stream.operations.at(0));
    return replay.read(7).pixels.at((originY - 1) * width + originX);
  };
  expect(pixel(0) == 0x1234 && pixel(1) == 0xc4c0);
  refuses([&] { pixel(2); });
}
void rasterInvalidation() {
  using namespace mnm;
  assets::SpriteFrame frame;frame.width=6;frame.height=5;frame.originX=2;frame.originY=1;
  frame.pixels=std::vector<std::uint16_t>(30,0xffff);
  for(unsigned i=0;i<30;++i)frame.opaqueMask.push_back(i%4==0?0:i%4==1?1:i%4==2?2:255);
  std::array<std::uint16_t,256> colours{};unsigned cases=0;
  for(unsigned mode=0;mode<5;++mode)for(int backend:{0,8,9})
    for(int x:{INT32_MIN,-9,-2,0,3,9,INT32_MAX})for(int y:{INT32_MIN,-7,-1,0,2,7,INT32_MAX})
      for(render::Rect clip: {render::Rect{0,0,9,7},{1,2,7,5},{-2,-1,12,9},{7,5,1,2}}) {
        render::CanvasSequence canvas;canvas.create(1,9,7);canvas.create(2,1,1);
        canvas.fill(1,{0,0,9,7},0x1234);canvas.fill(2,{0,0,1,1},0x1234);
        // Independent source-coordinate oracle; no production crop helper.
        std::vector<unsigned char> known(63,1);
        const auto left=std::int64_t(x)-2,top=std::int64_t(y)-1;
        if(!((backend==0||backend==9)&&(left<clip.left||left+6>=clip.right)))
          for(unsigned row=0;row<5;++row)for(unsigned col=0;col<6;++col) {
            auto dx=left+col,dy=top+row;
            if(dx>=0&&dy>=0&&dx<9&&dy<7&&dx>=clip.left&&dx<clip.right&&dy>=clip.top&&dy<clip.bottom&&frame.opaqueMask[row*6+col])known[std::size_t(dy)*9+dx]=0;
          }
        canvas.raster(1,frame,x,y,clip,mode,backend,colours,{},16,true);
        for(int row=0;row<7;++row)for(int col=0;col<9;++col) {
          bool admitted=true;try{canvas.copy(1,2,{col,row,col+1,row+1},0,0);}catch(const std::runtime_error&){admitted=false;}
          expect(admitted==bool(known[row*9+col]));expect(canvas.read(2).pixels[0]==0x1234);
        }
        ++cases;
      }
  expect(cases==2940);
}
void rasterSampling() {
  using namespace mnm;
  const render::Image initial{6, 2, {0xffff,0xf800,0x07e0,0x001f,0x1234,0x5678,
                                    0x0101,0x0202,0x0303,0x0404,0x0505,0x0606}};
  assets::SpriteFrame sprite; sprite.width=4; sprite.height=2;
  sprite.opaqueMask={1,1,0,1,1,0,1,1}; sprite.pixels=std::vector<std::uint16_t>(8,0x4210);
  std::array<std::uint16_t,256> palette{}; std::array<int,16> shifts{}; shifts[0]=1; shifts[1]=0;
  for (unsigned mode : {0u,1u,2u,3u,4u}) {
    render::CanvasSequence canvas; canvas.create(1,6,2); canvas.update(1,0,0,initial);
    // Independent pre-draw snapshot oracle, including transparent and clipped samples.
    auto expected=initial;
    for (unsigned draw=0; draw<2; ++draw) {
    const auto snapshot=expected;
    for (unsigned y=0;y<2;++y) for(unsigned x=0;x<4;++x) {
      const unsigned dx=x+1, at=y*6+dx;
      if(dx>=4 || !sprite.opaqueMask[y*4+x]) continue;
      const auto source=0x4210u, destination=snapshot.pixels[at], mask=0x7befu;
      auto value=source;
      if(mode==1)value=((source>>1)&mask)+((destination>>1)&mask);
      if(mode==2)value=((destination>>1)&mask)+((destination>>2)&(mask>>1)&mask)+((source>>2)&(mask>>1)&mask);
      if(mode==4)value=((source>>1)&mask)+((source>>2)&(mask>>1)&mask)+((destination>>2)&(mask>>1)&mask);
      if(mode==3)value=snapshot.pixels[at+shifts[y]];
      expected.pixels[at]=value;
    }
    canvas.raster(1,sprite,1,0,{1,0,4,2},mode,1,palette,shifts,2);
    expect(canvas.read(1).pixels==expected.pixels);
    }
  }
  render::CanvasSequence canvas; canvas.create(1,6,2); canvas.update(1,0,0,initial);
  shifts[0]=-1; refuses([&] { canvas.raster(1,sprite,1,0,{0,0,6,2},3,1,palette,shifts,2); });
  expect(canvas.read(1).pixels==initial.pixels);
  shifts[0]=16; refuses([&] { canvas.raster(1,sprite,1,0,{0,0,6,2},3,1,palette,shifts,2); });
  // An undefined destination remains refused even when its displacement source is defined.
  render::CanvasSequence undefined; undefined.create(1,6,2); undefined.fill(1,{2,0,6,2},123);
  shifts[0]=1; refuses([&] { undefined.raster(1,sprite,1,0,{0,0,6,2},3,1,palette,shifts,2); });
  render::CanvasSequence missingSample; missingSample.create(1,6,2); missingSample.fill(1,{1,0,2,1},123);
  refuses([&] { missingSample.raster(1,sprite,1,0,{0,0,6,2},3,1,palette,shifts,2); });
  // Largest admitted offset still reads untouched pixels in the same row.
  render::CanvasSequence wide; wide.create(1,20,1);
  render::Image row{20,1,{}}; for(unsigned i=0;i<20;++i)row.pixels.push_back(i);
  wide.update(1,0,0,row); sprite.width=2; sprite.height=1; sprite.opaqueMask={1,1}; sprite.pixels=std::vector<std::uint16_t>{0,0};
  shifts.fill(16); wide.raster(1,sprite,1,0,{0,0,20,1},3,1,palette,shifts,1);
  row.pixels[1]=17; row.pixels[2]=18; expect(wide.read(1).pixels==row.pixels);
}
} // namespace
void clippedGrayscale() {
  using namespace mnm;
  assets::SpriteFrame sprite; sprite.width=256; sprite.height=256;
  sprite.opaqueMask.assign(65536,1);
  std::vector<std::uint16_t> words(65536);
  for(unsigned i=0;i<65536;++i)words[i]=std::uint16_t(i);
  sprite.pixels=words;
  render::CanvasSequence canvas; canvas.create(1,256,256);
  canvas.fill(1,{0,0,256,256},0x1234);
  canvas.raster(1,sprite,0,0,{0,0,256,256},0,11,{},{});
  const auto actual=canvas.read(1);
  // Independently enumerate unpacked RGB channel combinations, including both
  // green low-bit values, rather than deriving expected values from outputs.
  for(unsigned red=0;red<32;++red)for(unsigned green=0;green<64;++green)for(unsigned blue=0;blue<32;++blue){
    const auto mean=(red+green/2+blue)/3;
    expect(actual.pixels[red*2048+green*32+blue]==mean*2113);
  }
  canvas.fill(1,{0,0,256,256},0x1234);
  sprite.opaqueMask[257]=0;
  canvas.raster(1,sprite,0,0,{1,1,3,3},0,11,{},{});
  const auto clipped=canvas.read(1);
  expect(clipped.pixels[0]==0x1234 && clipped.pixels[257]==0x1234 && clipped.pixels[259]==0x1234);
  expect(clipped.pixels[258]==258);
  canvas.raster(1,sprite,0,0,{0,1,256,3},0,11,{},{});
  expect(canvas.read(1).pixels[258]==((0+8/2+2)/3)*2113);
  const auto before=canvas.read(1).pixels;
  refuses([&]{canvas.raster(1,sprite,0,0,{0,0,256,256},1,11,{},{});});
  sprite.pixels=std::vector<std::uint8_t>(65536,1);
  refuses([&]{canvas.raster(1,sprite,0,0,{0,0,256,256},0,11,{},{});});
  expect(canvas.read(1).pixels==before);
}
void grayscaleBoundaryOutputs(const char* prefix){
  for(unsigned index=0;index<grayscale_fixture::count;++index){
    const auto c=grayscale_fixture::cases[index];mnm::assets::SpriteFrame f;
    f.width=c.width;f.height=c.height;f.originX=c.originX;f.originY=c.originY;
    std::vector<std::uint16_t> words(unsigned(c.width*c.height));f.opaqueMask.resize(words.size());
    for(unsigned i=0;i<words.size();++i){words[i]=index?std::uint16_t(i*739+31):std::uint16_t(i);f.opaqueMask[i]=!c.transparent||(i%7!=0&&i%11!=0);}
    f.pixels=std::move(words);mnm::render::CanvasSequence canvas;canvas.create(1,259,256);canvas.fill(1,{0,0,259,256},0x1234);
    canvas.raster(1,f,c.x,c.y,{c.left,c.top,c.right,c.bottom},0,11,{},{});
    const auto image=canvas.read(1);std::ofstream out(std::string(prefix)+"-case-"+std::to_string(index)+".native.565",std::ios::binary);
    for(auto word:image.pixels){out.put(char(word));out.put(char(word>>8));}expect(bool(out));
  }
}
void nativeStretchCopies() {
  using namespace mnm;
  render::CanvasSequence c;c.create(1,2,2);c.create(2,5,5);
  c.update(1,0,0,render::Image{2,2,{1,31,3,4}});c.fill(2,{0,0,5,5},0x7777);
  c.stretchCopy(1,2,{0,0,2,2},{1,1,4,4},31);
  const auto image=c.read(2);
  const unsigned rows[3][3]={{1,1,0x7777},{1,1,0x7777},{3,3,4}};
  for(int y=0;y<5;++y)for(int x=0;x<5;++x)
    expect(image.pixels[y*5+x]==(x>=1&&x<4&&y>=1&&y<4?rows[y-1][x-1]:0x7777));
  c.create(3,6,2);c.update(3,0,0,render::Image{6,2,{1,2,3,4,5,6,7,8,9,10,11,12}});
  c.stretchCopy(3,3,{0,0,4,2},{1,0,6,2});
  expect(c.read(3).pixels==std::vector<std::uint32_t>({1,1,1,2,3,4,7,7,7,8,9,10}));
  c.create(4,2,2);c.fill(4,{0,0,1,2},9);
  const auto before=c.read(2).pixels;
  refuses([&]{c.stretchCopy(4,2,{0,0,2,2},{0,0,3,3});});
  expect(c.read(2).pixels==before);
  refuses([&]{c.stretchCopy(1,2,{0,0,2,2},{0,0,0,3});});
  refuses([&]{c.stretchCopy(1,2,{0,0,3,2},{0,0,3,3});});
  refuses([&]{c.stretchCopy(1,2,{0,0,2,2},{4,0,6,3});});
  expect(c.read(2).pixels==before);
  // The additive V3 marker must fail closed for old streams, unknown markers,
  // failed HRESULTs, missing dimensions and dimensions outside owned storage.
  std::vector<std::uint8_t> wire(160);auto put=[&](unsigned at,unsigned v){for(unsigned i=0;i<4;++i)wire[at+i]=v>>(8*i);};
  const char magic[]="MNMPRO03";std::copy_n(magic,8,wire.begin());
  put(8,3);put(12,64);put(16,0x40209ca7);put(20,131072);put(24,32);
  put(64,96);put(68,1);put(72,6);put(76,2);put(80,1);
  put(64+12*4,2);put(64+13*4,2);put(64+14*4,31);
  put(64+15*4,3);put(64+16*4,3);put(64+23*4,0x4e435331);
  expect(legacy::decodeCanvasProducers(wire,false).operations.size()==1);
  for(auto change:std::vector<std::pair<unsigned,unsigned>>{{15,0},{16,2049},{21,0x88760096},{23,0x12345678},{2,5}}){
    auto bad=wire;for(unsigned i=0;i<4;++i)bad[64+change.first*4+i]=change.second>>(8*i);
    refuses([&]{legacy::decodeCanvasProducers(bad,false);});
  }
}
int main(int argc,char** argv) {
  if(argc==2)grayscaleBoundaryOutputs(argv[1]);
  clippedGrayscale();
  try {
    using namespace mnm;
    nativeStretchCopies();
    decodedFrameCache();
    ownedPacketReferences(); rectangularMinimapBorder(); rasterSampling(); rasterInvalidation();
    render::CanvasSequence canvases;
    canvases.create(1, 4, 2);
    refuses([&] { canvases.read(1); });
    canvases.fill(1, {0, 0, 4, 2}, 0xffff);
    canvases.update(1, 0, 0, {2, 1, {1, 2}});
    canvases.copy(1, 1, {0, 0, 3, 1}, 1, 0);
    expect(canvases.read(1).pixels ==
           std::vector<std::uint32_t>(
               {1, 1, 2, 65535, 65535, 65535, 65535, 65535}));
    canvases.create(2, 4, 2);
    canvases.fill(2, {0, 0, 4, 2}, 123);
    canvases.copy(1, 2, {0, 0, 4, 2}, 0, 0, 65535);
    expect(canvases.read(2).pixels ==
           std::vector<std::uint32_t>({1, 1, 2, 123, 123, 123, 123, 123}));
    assets::SpriteFrame glyph;
    glyph.width = 2;
    glyph.height = 1;
    glyph.opaqueMask = {1, 1};
    glyph.pixels = std::vector<std::uint8_t>{0, 32};
    std::array<float, 64> coverage{};
    for (unsigned i = 0; i < 64; ++i)
      coverage[i] = float(i) / 63;
    canvases.fill(1, {0, 0, 4, 2}, 0xffff);
    canvases.glyph(1, glyph, -1, 0, {0, 0, 4, 2}, {0, 0, 0}, coverage);
    expect(canvases.read(1).pixels[0] == 65535);
    canvases.glyph(1, glyph, 0, 0, {0, 0, 4, 2}, {0, 0, 0}, coverage);
    expect(canvases.read(1).pixels[0] == 65535);
    expect(canvases.read(1).pixels[1] == ((15u << 11) | (30u << 5) | 15));
    canvases.create(3, 4, 2);
    refuses([&] { canvases.copy(3, 1, {0, 0, 4, 2}, 0, 0); });
    refuses([&] {
      canvases.glyph(3, glyph, 0, 0, {0, 0, 4, 2}, {0, 0, 0}, coverage);
    });
    // Recovered direct WORD grayscale uses five-bit channel units; clipped
    // horizontal geometry takes the original unconverted WORD-copy branch.
    assets::SpriteFrame greyFrame;greyFrame.width=2;greyFrame.height=1;greyFrame.opaqueMask={1,1};greyFrame.pixels=std::vector<std::uint16_t>{0xf800,0x07e0};
    render::CanvasSequence grey;grey.create(1,2,1);std::array<std::uint16_t,256> greyPalette{};
    grey.raster(1,greyFrame,0,0,{0,0,2,1},0,11,greyPalette);
    expect(grey.read(1).pixels==std::vector<std::uint32_t>({0x528a,0x528a}));
    auto indexedGrey=greyFrame;indexedGrey.pixels=std::vector<std::uint8_t>{1,2};refuses([&]{grey.raster(1,indexedGrey,0,0,{0,0,2,1},0,11,greyPalette);});
    grey.fill(1,{0,0,2,1},123);grey.raster(1,greyFrame,-1,0,{0,0,2,1},0,11,greyPalette);
    expect(grey.read(1).pixels==std::vector<std::uint32_t>({0x07e0,123}));
    // Hidden initialization copies retain undefined state in snapshot mode.
    // Opaque and keyed copies cannot turn unknown source values into evidence.
    render::CanvasSequence deferred(nullptr,true);
    deferred.create(1,2,1);deferred.create(2,2,1);
    deferred.fill(2,{0,0,2,1},123);deferred.copy(1,2,{0,0,2,1},0,0);
    refuses([&]{deferred.read(2);});
    deferred.fill(2,{0,0,2,1},123);deferred.copy(1,2,{0,0,2,1},0,0,31);
    refuses([&]{deferred.read(2);});
    deferred.fill(1,{0,0,2,1},456);deferred.copy(1,2,{0,0,2,1},0,0);
    expect(deferred.read(2).pixels==std::vector<std::uint32_t>({456,456}));
    deferred.copy(2,2,{0,0,1,1},1,0);expect(deferred.read(2).pixels[1]==456);
    canvases.release(3);
    refuses([&] { canvases.read(3); });
    refuses(
        [&] { legacy::decodeCanvasProducers(std::vector<std::uint8_t>(64)); });
    // Incremental queue boundaries must match full decoding across arbitrary
    // batches, and duplicate sequence/changed envelope must be rejected.
    std::vector<std::uint8_t> wire(64+192,0);
    auto put=[&](unsigned p,unsigned v){for(unsigned k=0;k<4;++k)wire[p+k]=std::uint8_t(v>>(k*8));};
    const char magic[]="MNMPRO01";std::copy_n(magic,8,wire.begin());put(8,1);put(12,64);put(16,0x40209ca7);put(20,65536);put(24,1);
    for(unsigned i=0;i<2;++i){put(64+i*96,96);put(68+i*96,i+1);put(72+i*96,i?12:11);put(120+i*96,1);}
    auto full=legacy::decodeCanvasProducers(wire);legacy::CanvasProducerStream incremental{0,{}};
    std::vector<std::uint8_t> first(wire.begin(),wire.begin()+160),last(wire.begin(),wire.begin()+64);last.insert(last.end(),wire.begin()+160,wire.end());
    legacy::appendCanvasProducers(incremental,first);legacy::appendCanvasProducers(incremental,last,true);
    expect(incremental.operations.size()==full.operations.size());expect(incremental.operations.back().fields==full.operations.back().fields);
    refuses([&]{legacy::appendCanvasProducers(incremental,last);});
    first[24]=2;refuses([&]{legacy::appendCanvasProducers(incremental,first);});
    // V3 extends only the queue envelope: old versions still reject queue32.
    put(24,32);refuses([&]{legacy::decodeCanvasProducers(wire,false);});
    std::copy_n("MNMPRO03",8,wire.begin());put(8,3);put(20,131072);
    auto extended=legacy::decodeCanvasProducers(wire,false);expect(extended.version==3 && extended.queues==32);
    put(24,33);refuses([&]{legacy::decodeCanvasProducers(wire,false);});
    put(24,16);refuses([&]{legacy::decodeCanvasProducers(wire,false);});
    put(24,32);put(20,262144);expect(legacy::decodeCanvasProducers(wire,false).queues==32);put(20,131072);
    wire.resize(64+32*192,0);
    for(unsigned q=0;q<32;++q)for(unsigned i=0;i<2;++i){unsigned at=64+q*192+i*96;put(at,96);put(at+4,q*2+i+1);put(at+8,i?12:11);put(at+56,q+1);}
    extended=legacy::decodeCanvasProducers(wire);expect(extended.operations.size()==64 && extended.queues==32);
    auto truncated=wire;truncated.resize(truncated.size()-96);refuses([&]{legacy::decodeCanvasProducers(truncated);});
    std::cout << "Bounded decoded-frame reuse, raster sample ordering, undefined input, retained self-copy, colour key, font "
                 "clipping/truncation and malformed stream checks passed\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
