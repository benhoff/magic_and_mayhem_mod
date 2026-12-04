#include "../../protocols/include/mnm/world_effect_raster_v1.h"
#include "canvas_producers.hpp"
#include "../../protocols/include/mnm/world_terrain_draws_v1.h"
#include "../../protocols/include/mnm/world_terrain_assets_v1.h"
#include "../../protocols/include/mnm/world_body_assets_v2.h"
#include "../../assets/jpeg.hpp"
#include "../../assets/pcx.hpp"
#include "../../renderer/dib.hpp"
#include "../../reconstruction/rendering/fade_span.hpp"
#include "../../protocols/include/mnm/canvas_producers_v2.h"
#include "../../protocols/include/mnm/canvas_producers_v3.h"
#include "../../protocols/include/mnm/canvas_producers_v4.h"
#include <algorithm>
#include <bitset>
#include <cstring>
#include <limits>
#include <stdexcept>
namespace mnm::legacy {
namespace {
bool nativeCopyMetadata(const std::array<std::uint32_t,24>& r,bool extended) {
  if(!r[23])return true;
  if(!extended||r[2]!=MNM_PRODUCER_COPY||r[18])return false;
  if(r[23]==MNM_PRODUCER_NATIVE_COPY_RECT_REFUSED)return r[21]==MNM_PRODUCER_NATIVE_COPY_RECT_HRESULT;
  return r[23]==MNM_PRODUCER_NATIVE_COPY_STRETCH&&r[15]&&r[16]&&r[15]<=2048&&r[16]<=2048&&!(r[21]&0x80000000u);
}
std::uint32_t word(const std::vector<std::uint8_t> &b, std::size_t p) {
  if (p > b.size() || b.size() - p < 4)
    throw std::invalid_argument("Truncated producer input");
  return b[p] | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
         std::uint32_t(b[p + 3]) << 24;
}
void put(std::vector<std::uint8_t> &b, std::size_t p, std::uint32_t v) {
  for (unsigned k = 0; k < 4; ++k)
    b.at(p + k) = std::uint8_t(v >> (8 * k));
}
int signedWord(std::uint32_t v) {
  return int(v <= 0x7fffffff ? v : std::int64_t(v) - 0x100000000LL);
}
render::Rect rect(const CanvasProducer &c) {
  const auto &r = c.fields;
  return {signedWord(r[10]), signedWord(r[11]), signedWord(r[12]),
          signedWord(r[13])};
}
assets::SpriteFrame decodeFrame(const CanvasProducer &c, bool indexed) {
  const auto size = c.fields[19];
  const unsigned base = 24 + (indexed ? 768 : 0) + 4;
  std::vector<std::uint8_t> spr(base + size);
  put(spr, 0, 0x00525053);
  put(spr, 4, spr.size());
  put(spr, 8, 4);
  put(spr, 12, 1);
  put(spr, 16, indexed ? 1 : 0);
  std::copy_n(c.bytes().begin(), size, spr.begin() + base);
  put(spr, base + 28, indexed ? 0 : 0xffffffff);
  auto decoded = assets::decodeSprite(spr);
  if (auto *error = std::get_if<assets::SpriteError>(&decoded))
    throw std::invalid_argument("Producer frame refused: " + error->detail);
  return std::move(std::get<assets::Sprite>(decoded).frames.at(0));
}
void placeDib(render::CanvasSequence &canvas, const CanvasProducer &c, render::Image image,
              int x, int y) {
  for (auto &rgb : image.pixels)
    rgb = ((rgb >> 19) & 31) << 11 | ((rgb >> 10) & 63) << 5 | ((rgb >> 3) & 31);
  const auto &r=c.fields;
  const int left=std::max(0,x),top=std::max(0,y);
  const int right=int(std::min<std::int64_t>(r[5],std::int64_t(x)+image.width));
  const int bottom=int(std::min<std::int64_t>(r[6],std::int64_t(y)+image.height));
  if(right<=left || bottom<=top)return;
  render::Image cropped{right-left,bottom-top,{}};
  cropped.pixels.reserve(std::size_t(cropped.width)*cropped.height);
  for(int row=top;row<bottom;++row)
    for(int col=left;col<right;++col)
      cropped.pixels.push_back(image.pixels.at(std::size_t(row-y)*image.width+col-x));
  canvas.update(r[3],left,top,cropped);
}
} // namespace
CanvasFrameCache::CanvasFrameCache(CanvasFrameCacheLimits limits) : limits_(limits) {
  if (!limits.frames || limits.frames > 4096 || !limits.bytes || limits.bytes > 64 * 1024 * 1024)
    throw std::invalid_argument("Invalid producer decoded-frame cache limits");
}
bool CanvasFrameCache::Less::operator()(View a, View b) const {
  if (a.indexed != b.indexed) return a.indexed < b.indexed;
  if (a.size != b.size) return a.size < b.size;
  return std::lexicographical_compare(a.data, a.data + a.size, b.data, b.data + b.size);
}
std::shared_ptr<const assets::SpriteFrame> CanvasFrameCache::frame(const CanvasProducer &c, bool indexed) {
  const auto size = c.fields[19];
  if (size < 40 || size > 1048576 || size > c.bytes().size() ||
      word(c.bytes(), 0) != size || word(c.bytes(), 28))
    throw std::invalid_argument("Unclosed producer frame cache input");
  const View view{indexed, c.bytes().data(), size};
  if (auto found = entries_.find(view); found != entries_.end()) {
    ++stats_.hits;
    recent_.splice(recent_.begin(), recent_, found->second.recent);
    return found->second.frame;
  }
  // Decode failures neither enter the cache nor evict previously valid frames.
  auto decoded = std::make_shared<const assets::SpriteFrame>(decodeFrame(c, indexed));
  ++stats_.decodes;
  Key key{indexed, {c.bytes().begin(), c.bytes().begin() + size}};
  auto bytes = key.encoded.capacity() + decoded->opaqueMask.capacity() + decoded->opaqueRuns.capacity()*sizeof(assets::SpriteOpaqueRun);
  std::visit([&](const auto &plane) { bytes += plane.capacity() * sizeof(plane[0]); }, decoded->pixels);
  for (const auto &plane : decoded->auxiliaryData) bytes += plane.capacity();
  if (bytes > limits_.bytes) { ++stats_.bypasses; return decoded; }
  while (entries_.size() >= limits_.frames || bytes > limits_.bytes - stats_.bytes) {
    auto victim = entries_.find(*recent_.back());
    stats_.bytes -= victim->second.bytes;
    recent_.pop_back(); entries_.erase(victim); ++stats_.evictions;
  }
  auto inserted = entries_.emplace(std::move(key), Entry{decoded, bytes, {}}).first;
  recent_.push_front(&inserted->first); inserted->second.recent = recent_.begin();
  stats_.bytes += bytes; stats_.frames = entries_.size();
  return decoded;
}
template<bool ownedWorld>
static void appendCanvasProducersImpl(CanvasProducerStream &result,
                                      const std::vector<std::uint8_t> &b,
                                      bool complete, unsigned recordHint,
                                      const TerrainSourceResolver& terrainSource, const TerrainDrawResolver& terrainDraw,
                                      const BodyAssetResolver& bodyAsset, const TerrainOrderResolver& terrainOrder) {
  if (b.size()<64)throw std::invalid_argument("Invalid producer envelope");
  const bool sessionInput=!std::memcmp(b.data(),"MNMPRO05",8);
  const bool wholeUpdate=!std::memcmp(b.data(),MNM_PRODUCER_V4_MAGIC,8);
  const bool ownedMinimap=!std::memcmp(b.data(),"MNMPRO02",8);
  const bool extendedWorld=sessionInput||wholeUpdate||!std::memcmp(b.data(),MNM_PRODUCER_V3_MAGIC,8);
  const unsigned byteBudget=(sessionInput||wholeUpdate||ownedMinimap?512u:128u)*1024*1024;
  if(b.size()>byteBudget||(!wholeUpdate&&!ownedMinimap&&!extendedWorld&&std::memcmp(b.data(),"MNMPRO01",8)))throw std::invalid_argument("Invalid producer envelope");
  if(sessionInput){
    if(word(b,8)!=5||word(b,12)!=64||word(b,16)!=0x40209ca7||word(b,20)!=MNM_PRODUCER_V4_MAX_RECORDS||word(b,24)!=120||word(b,28)!=2||word(b,32)!=MNM_PRODUCER_V4_MAX_BYTES)throw std::invalid_argument("Unsupported session producer envelope");
  }else if(wholeUpdate){
    if(word(b,8)!=4||word(b,12)!=64||word(b,16)!=0x40209ca7||word(b,20)!=MNM_PRODUCER_V4_MAX_RECORDS||word(b,24)<1||word(b,24)>120||word(b,28)!=1||word(b,32)!=MNM_PRODUCER_V4_MAX_BYTES)throw std::invalid_argument("Unsupported whole-update envelope");
  }else if (word(b, 8) != (extendedWorld ? 3u : ownedMinimap ? 2u : 1u) || word(b, 12) != 64 || word(b, 16) != 0x40209ca7 ||
      (extendedWorld ? (word(b,20) != MNM_PRODUCER_V3_MAX_RECORDS && word(b,20) != MNM_PRODUCER_V3_TRACE_MAX_RECORDS) : (word(b, 20) != 32768 && word(b, 20) != 65536 && (!ownedMinimap || (word(b, 20) != 131072 && word(b, 20) != 262144)))) || word(b, 24) < 1 ||
      (extendedWorld ? word(b,24) != MNM_PRODUCER_V3_QUEUES : word(b,24) > 16))
    throw std::invalid_argument("Unsupported producer envelope");
  if (result.version && result.version != word(b, 8)) throw std::invalid_argument("Producer append changed wire version");
  result.version = word(b, 8);
  for (unsigned i = (sessionInput||wholeUpdate)?36:28; i < 64; i += 4)
    if (word(b, i))
      throw std::invalid_argument("Nonzero producer header reserve");
  if(result.queues && result.queues!=word(b,24))throw std::invalid_argument("Producer append changed queue envelope");
  result.queues=word(b,24);
  unsigned entered = 0, returned = 0,ended=0;
  std::size_t sourceCount = result.ownedPayloads.size();
  if constexpr (ownedWorld) {
    if (result.version != 3)
      throw std::invalid_argument("Owned World requires a V3 producer envelope");
    if ((terrainOrder || recordHint <= (b.size() - 64) / (terrainDraw ? MNM_TD_PLACEMENT_BYTES : 96u)) &&
        recordHint <= MNM_PRODUCER_V3_MAX_RECORDS - 2)
      result.operations.reserve(recordHint + 2);
  } else {
    for(const auto& c:result.operations){if(c.fields[2]==11)++entered;if(c.fields[2]==12)++returned;if(c.fields[2]==27)++ended;}
  }
  const auto recordLimit = word(b, 20);
  TerrainDrawContext direct{}, oneWay{};
  std::optional<std::bitset<MNM_TD_MAX_ROWS>> placed;
  for (std::size_t at = 64; at < b.size();) {
    if(ended)throw std::invalid_argument("Producer data after update closure");
    const auto kind=terrainDraw ? word(b,at+8) : 0;
    const bool shortPlacement=(kind&MNM_TD_SHORT_MASK)==MNM_TD_SHORT_TAG;
    const bool shortRun=kind==MNM_TD_SHORT_RUN;
    const bool cellBypass=kind==MNM_TA_BYPASSED_PLACEMENT;
    if (shortPlacement || shortRun || kind==MNM_TD_CONTEXT || kind==MNM_TD_PLACEMENT || kind==MNM_TD_CLIPPED_PLACEMENT ||
        kind==MNM_TD_BLUE_PLACEMENT || kind==MNM_TA_CONTEXT || kind==MNM_TA_PLACEMENT || cellBypass || kind==MNM_TD_RUN) {
      if (result.version!=3 || entered!=1 || returned ||
          result.operations.size()>=recordLimit)
        throw std::invalid_argument("Unnegotiated or misplaced native terrain draw");
      if (kind==MNM_TD_CONTEXT || kind==MNM_TA_CONTEXT) {
        const bool cells=kind==MNM_TA_CONTEXT;
        const auto extent=cells?MNM_TA_CONTEXT_BYTES:MNM_TD_CONTEXT_BYTES;
        auto& context=cells?oneWay:direct;
        if (context.turn || b.size()-at<extent || word(b,at)!=extent || word(b,at+4))
          throw std::invalid_argument("Invalid native terrain draw context");
        context={word(b,at+12),word(b,at+16),
                {word(b,at+20),word(b,at+24),word(b,at+28)},
                {word(b,at+32),word(b,at+36),word(b,at+40),word(b,at+44)},
                {word(b,at+48),word(b,at+52)}};
        const auto [width,height,stride]=context.extent;
        const auto [left,top,right,bottom]=context.clip;
        if (!context.turn || !context.canvas || !width || width>2048 || !height ||
            height>2048 || stride<width || stride>4096 ||
            left>=right || right>width || top>=bottom || bottom>height)
          throw std::invalid_argument("Invalid native terrain clip or extent");
        if (cells) {
          context.grid=context.turn;
          context.start=word(b,at+56);
          std::int32_t x,y;
          if (!mnm_ta_project(context.grid,context.start,0,&x,&y))
            throw std::invalid_argument("Invalid one-way terrain projection");
        } else {
          placed.emplace();
        }
        result.nativeTerrainDirectBytes+=extent;
        at+=extent;
      } else if (kind==MNM_TD_RUN || shortRun) {
        if (!terrainOrder || !placed || b.size()-at<MNM_TD_RUN_BYTES ||
            word(b,at)!=MNM_TD_RUN_BYTES || word(b,at+4)!=result.operations.size()+1)
          throw std::invalid_argument("Invalid native terrain run extent, context or sequence");
        const auto first=word(b,at+12), count=word(b,at+16);
        if (!first || first>MNM_TD_MAX_ROWS || count<2 || count>MNM_TD_MAX_ROWS-first+1 ||
            count>=recordLimit-result.operations.size())
          throw std::invalid_argument("Invalid native terrain run bounds");
        for (unsigned i=0;i<count;++i) {
          const auto id=terrainOrder(direct.turn,first+i);
          if (!id || id>MNM_TD_MAX_ROWS || placed->test(id-1))
            throw std::invalid_argument("Invalid or repeated native terrain run ordinal");
          placed->set(id-1);
          auto draw=terrainDraw(direct,id,word(b,at+4)+i,TerrainPlacement::ordinary);
          if (draw.fields[2]!=MNM_PRODUCER_RASTER || draw.fields[15]!=2 || draw.fields[21])
            throw std::invalid_argument("Native terrain run contains a non-ordinary raster");
          result.operations.push_back(std::move(draw));
        }
        result.nativeTerrainDraws+=count;
        result.nativeTerrainDirectDraws+=count;
        ++result.nativeTerrainRuns;
        result.nativeTerrainRunDraws+=count;
        if (shortRun) result.nativeTerrainBypassedDraws+=count;
        result.nativeTerrainDirectBytes+=MNM_TD_RUN_BYTES;
        at+=MNM_TD_RUN_BYTES;
      } else if (kind==MNM_TA_PLACEMENT || cellBypass) {
        if (!oneWay.grid || b.size()-at<MNM_TA_PLACEMENT_BYTES || word(b,at)!=MNM_TA_PLACEMENT_BYTES ||
            word(b,at+4)!=result.operations.size()+1)
          throw std::invalid_argument("Invalid one-way terrain placement");
        oneWay.cell=word(b,at+16);
        auto draw=terrainDraw(oneWay,word(b,at+12),word(b,at+4),TerrainPlacement::ordinary);
        result.operations.push_back(std::move(draw));
        ++result.nativeTerrainDraws;
        ++result.nativeTerrainDirectDraws;
        ++result.nativeTerrainOneWayDraws;
        if (cellBypass) ++result.nativeTerrainBypassedDraws;
        result.nativeTerrainDirectBytes+=MNM_TA_PLACEMENT_BYTES;
        at+=MNM_TA_PLACEMENT_BYTES;
      } else {
        const auto size=shortPlacement?MNM_TD_SHORT_BYTES:MNM_TD_PLACEMENT_BYTES;
        if (!placed || (shortPlacement && !terrainOrder) || b.size()-at<size ||
            word(b,at)!=size || word(b,at+4)!=result.operations.size()+1)
          throw std::invalid_argument("Invalid native terrain placement extent or sequence");
        const auto id=shortPlacement?kind&~MNM_TD_SHORT_MASK:word(b,at+12);
        if (!id || id>MNM_TD_MAX_ROWS || placed->test(id-1))
          throw std::invalid_argument("Invalid or repeated native terrain plan ordinal");
        placed->set(id-1);
        const bool clipped=kind==MNM_TD_CLIPPED_PLACEMENT;
        const auto placement=clipped?TerrainPlacement::clipped:
            kind==MNM_TD_BLUE_PLACEMENT?TerrainPlacement::blueRefresh:TerrainPlacement::ordinary;
        auto draw=terrainDraw(direct,id,word(b,at+4),placement);
        if (shortPlacement) {
          if (draw.fields[2]!=MNM_PRODUCER_RASTER || draw.fields[15]!=2 || draw.fields[21])
            throw std::invalid_argument("Short terrain placement contains a non-ordinary raster");
          ++result.nativeTerrainBypassedDraws;
          ++result.nativeTerrainShortPlacements;
        }
        if (clipped) {
          const auto& black=result.operations.back();
          const auto& before=black.fields;
          if (before[2]!=MNM_PRODUCER_RASTER || before[15]!=0 || before[22]!=0x5003b9 ||
              before[21]!=1 || before[3]!=draw.fields[3] || before[19]!=draw.fields[19] ||
              !std::equal(before.begin()+5,before.begin()+14,draw.fields.begin()+5) ||
              !std::equal(black.bytes().begin(),black.bytes().begin()+before[19],draw.bytes().begin()))
            throw std::invalid_argument("Native clipped terrain did not follow its refused black draw");
        }
        result.operations.push_back(std::move(draw));
        ++result.nativeTerrainDraws;
        ++result.nativeTerrainDirectDraws;
        if (placement==TerrainPlacement::blueRefresh) ++result.nativeTerrainBlueRefreshDraws;
        result.nativeTerrainDirectBytes+=size;
        at+=size;
      }
      continue;
    }
    CanvasProducer c;
    if constexpr (ownedWorld) {
      if (b.size() - at < 96)
        throw std::invalid_argument("Truncated producer input");
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
      std::memcpy(c.fields.data(), b.data() + at, 96);
#else
      for (unsigned k = 0; k < 24; ++k)
        c.fields[k] = word(b, at + k * 4);
#endif
    } else {
      for (unsigned k = 0; k < 24; ++k)
        c.fields[k] = word(b, at + k * 4);
    }
    auto &r = c.fields;
    if (result.operations.size() >= recordLimit ||
        r[18] > byteBudget - 96 || r[0] != 96 + r[18] ||
        r[0] > b.size() - at || r[1] != result.operations.size() + 1 ||
        r[2] < 1 || r[2] > (wholeUpdate?27u:extendedWorld ? 26u : ownedMinimap ? 24u : 23u) || (r[2]==24 && !ownedMinimap && !extendedWorld) ||
        !nativeCopyMetadata(r,extendedWorld))
      throw std::invalid_argument("Invalid producer record");
    c.payload.assign(b.begin() + at + 96, b.begin() + at + r[0]);
    const auto wireSize = r[0];
    if (r[2]==MNM_PRODUCER_RASTER && (r[4]&MNM_WB_REFERENCE)) {
      const auto id=r[4];
      const bool quarter=r[22]==MNM_WB_QUARTER_CALL && r[14]==2 && r[15]==6;
      const bool half=r[22]==MNM_WB_HALF_CALL && r[14]==1 && r[15]==4;
      const bool threeQuarter=r[22]==MNM_WB_THREE_QUARTER_CALL && r[14]==4 && r[15]==5;
      const bool excalibur=r[22]==MNM_WB_EXCALIBUR_CALL && r[14]==0 && r[15]==1;
      const bool ordinary=quarter || half || threeQuarter;
      const bool effectWrapper=mnm_world_effect_asset_route(MNM_WB_EFFECT_FIRST,r[22],r[14],r[15]);
      const auto allowed=MNM_WB_REFERENCE_MASK|(excalibur?MNM_WB_EXCALIBUR_VIEW_MASK:0);
      if (!bodyAsset || result.version!=3 || entered!=1 || returned || r[18] ||
          (id&~allowed) || (!ordinary && !excalibur && !effectWrapper) || r[17]!=1 || r[21] ||
          r[19]<40 || r[19]>MNM_WB_MAX_FRAME_BYTES || r[20]!=MNM_WB_PALETTE_BYTES)
        throw std::invalid_argument("Invalid resident body asset reference");
      auto asset=bodyAsset(id&MNM_WB_FRAME_MASK,(id&MNM_WB_PALETTE_MASK)>>MNM_WB_PALETTE_SHIFT,r[19]);
      const auto effectRoute=mnm_world_effect_asset_route(asset.family,r[22],r[14],r[15]);
      const bool assetEligible=excalibur ? asset.family==MNM_WB_EXCALIBUR_SLOT :
          effectRoute || (ordinary && asset.family<MNM_WB_EFFECT_FIRST);
      c.ownedPayload=std::move(asset.payload);
      if (!c.ownedPayload || c.bytes().size()!=r[19]+r[20] || !assetEligible)
        throw std::invalid_argument("Unresolved resident sprite asset");
      c.nativeSourceCrc=asset.crc;
      r[4]=0;
      r[18]=c.bytes().size();
      r[0]=96+r[18];
      if (excalibur) ++result.nativeExcaliburAssetDrawsByView[(id&MNM_WB_EXCALIBUR_VIEW_MASK)>>MNM_WB_EXCALIBUR_VIEW_SHIFT];
      else if (effectRoute) {
        ++result.nativeEffectAssetDraws[asset.family-MNM_WB_EFFECT_FIRST][effectRoute-1];
      } else {
        c.ordinaryBody=OrdinaryBodyAssetReference{asset.family,asset.frame,quarter?3u:half?4u:5u};
        ++result.nativeBodyAssetDraws;
        ++result.nativeBodyFamilyDraws[asset.family];
      }
    } else if (extendedWorld && (r[2]==8 || r[2]==9) && r[4]) {
      const CanvasProducer *source = nullptr;
      if constexpr (ownedWorld) {
        // Sequence numbers have already been checked against the record index.
        if (r[4] <= result.operations.size()) {
          const auto &definition = result.operations[r[4] - 1];
          if (definition.fields[2] == MNM_PRODUCER_PAYLOAD_SOURCE)
            source = &definition;
        }
      } else {
        const auto found = result.ownedPayloads.find(r[4]);
        if (found != result.ownedPayloads.end())
          source = &found->second;
      }
      if (r[18] || !source || source->fields[14]!=r[2] ||
          source->fields[17]!=r[17] || source->fields[19]!=r[19] || source->fields[20]!=r[20])
        throw std::invalid_argument("Invalid producer owned-source reference");
      if constexpr (ownedWorld) c.sourceSequence = r[4];
      c.ownedPayload=source->ownedPayload;
      if (source->nativeTerrainSource) ++result.nativeTerrainDraws;
      r[4]=0;r[18]=c.bytes().size();r[0]=96+r[18];
    }
    if (r[2]==MNM_PRODUCER_PAYLOAD_SOURCE) {
      if (r[16]==MNM_TS_REFERENCE) {
        if (!terrainSource || result.version!=3 || !entered || returned || r[18] ||
            r[14]!=MNM_PRODUCER_RASTER || r[17]!=1 || r[19]<40 || r[19]>MNM_TS_FRAME_MAX ||
            r[20]!=MNM_TS_PALETTE || r[3] || r[4] || r[5] || r[6] || r[7] ||
            r[10] || r[11] || r[12] || r[13] || r[15] || r[21] || r[22])
          throw std::invalid_argument("Invalid native terrain source definition");
        c.ownedPayload=terrainSource(r[8],r[9],r[19]);
        if (!c.ownedPayload || c.bytes().size()!=r[19]+r[20])
          throw std::invalid_argument("Unresolved native terrain source definition");
        r[8]=r[9]=r[16]=0;
        r[18]=c.bytes().size(); r[0]=96+r[18];
        c.nativeTerrainSource=true;
        ++result.nativeTerrainDefinitions;
      } else if (r[14]==MNM_PRODUCER_RASTER) {
        result.inlineRasterSourceBytes+=r[18];
      }
      if (!extendedWorld || (r[14]!=8 && r[14]!=9) || r[19]<40 || r[19]>1048576 ||
          r[18]!=r[19]+r[20] || word(c.bytes(),0)!=r[19] || word(c.bytes(),28) ||
          (r[14]==8 ? r[20]!=272 : r[17]>1 || !mnm_world_effect_source(r[17],word(c.bytes(),8),r[20])) ||
          sourceCount>=((sessionInput||wholeUpdate)?MNM_PRODUCER_V4_SOURCES:MNM_PRODUCER_V3_SOURCES) ||
          c.bytes().size()>MNM_PRODUCER_V3_SOURCE_BYTES-result.ownedPayloadBytes)
        throw std::invalid_argument("Invalid producer owned-source definition");
      if (!c.ownedPayload)
        c.ownedPayload=std::make_shared<const std::vector<std::uint8_t>>(std::move(c.payload));
      result.ownedPayloadBytes += c.bytes().size();
      ++sourceCount;
      if constexpr (!ownedWorld)
        result.ownedPayloads.emplace(r[1],c);
    } else if (r[2] == 8 || r[2] == 9) {
      if (r[2]==MNM_PRODUCER_RASTER && !c.ownedPayload) result.inlineRasterSourceBytes+=r[18];
      if (r[19] < 40 || r[19] > 1048576 || r[18] != r[19] + r[20] ||
          word(c.bytes(), 0) != r[19] || word(c.bytes(), 28))
        throw std::invalid_argument("Unclosed producer frame");
      if (r[2] == 8 && r[20] != 272)
        throw std::invalid_argument("Invalid producer font table");
      if (r[2] == 9 &&
          !(extendedWorld && mnm_world_effect_raster(r[14],r[15],r[17],word(c.bytes(),8),r[20])) &&
          (r[14] > 5 || r[15] > 11 || r[17] > 1 ||
           r[20] != (r[14] == 3 ? 64u : r[17] ? 512u : 0u)))
        throw std::invalid_argument("Invalid producer raster table");
    } else if (r[2] == 7 || r[2] == 20) {
      if (c.bytes().empty() || c.bytes().size() > 1024 || c.bytes().back() ||
          std::find(c.bytes().begin(), c.bytes().end() - 1, 0) !=
              c.bytes().end() - 1)
        throw std::invalid_argument("Invalid JPEG source name");
    } else if (r[2] == 24) {
      if (c.bytes().size() < 148 || word(c.bytes(), 0) > 2 || word(c.bytes(), 36) > 3 ||
          word(c.bytes(), 40) > 1 || word(c.bytes(), 44) > 1 || word(c.bytes(), 48) > 1 ||
          word(c.bytes(), 68) > 1024 || c.bytes().size() != 148 + word(c.bytes(), 68) * 12 ||
          (word(c.bytes(), 0) != 1 && word(c.bytes(), 68)) ||
          (word(c.bytes(), 0) == 2 ?
               (r[17] > 3 || word(c.bytes(), MNM_MINIMAP_CAMERA_BORDER_WORD * 4) > 1) :
               r[17] != 0))
        throw std::invalid_argument("Invalid owned minimap overlay packet");
    } else if (r[2] == 23) {
      if (r[14] > 16384 || r[18] != r[14] * 12) throw std::invalid_argument("Invalid point requests");
    } else if (r[2] == 22) {
      if (!r[14] || r[14] > 256 || r[14] % 2 || !r[15] || r[15] > 256 || r[16] > (ownedMinimap || (extendedWorld && r[19]==0xfffffffeu) ? 3u : 0u) || (ownedMinimap && r[19] != 0xfffffffeu) || r[17] > 1 || r[18] != r[14] * r[15] * 3)
        throw std::invalid_argument("Invalid closed minimap terrain input");
    } else if (r[2] == 19) {
      if (r[19] < 40 || r[19] > 1064 || r[20] > 2097152 || r[18] != r[19] + r[20])
        throw std::invalid_argument("Invalid closed DIB input");
    } else if (r[2] == 18) {
      if (r[19] < 128 || r[19] > 1048576 || r[20] != 768 ||
          r[18] != r[19] + 768 || r[17])
        throw std::invalid_argument("Invalid PCX producer input");
    } else if (r[2] == 26) {
      if(!extendedWorld || r[14] || r[15]>3 || !r[19] || r[19]>64 || !r[20] || r[20]>64 || r[18]!=r[19]*r[20]*2)
        throw std::invalid_argument("Invalid owned colour rectangle input");
    } else if (r[2] == 14) {
      if (r[18] != 20 || r[14])
        throw std::invalid_argument("Invalid RGB addition input");
    } else if (!c.bytes().empty())
      throw std::invalid_argument("Unexpected producer payload");
    if (r[2] == 11) {
      if (entered != returned || r[14] != entered + 1)
        throw std::invalid_argument("Noncontiguous producer entry");
      ++entered;
    }
    if (r[2] == 12) {
      if (entered != returned + 1 || r[14] != entered)
        throw std::invalid_argument("Noncontiguous producer return");
      ++returned;
    }
    if(r[2]==MNM_PRODUCER_UPDATE_END){
      bool reserve=false;for(unsigned i=3;i<14;++i)reserve|=r[i]!=0;
      if(!wholeUpdate||entered!=returned||returned!=result.queues||r[14]!=result.queues||r[17]!=r[15]+1u||!r[19]||r[20]>255||!r[21]||r[22]!=3||r[18]||reserve)throw std::invalid_argument("Invalid whole-update closure");
      ++ended;
    }
    if(!nativeCopyMetadata(r,extendedWorld))
      throw std::invalid_argument("Unproven native COPY refusal");
    result.operations.push_back(std::move(c));
    at += wireSize;
  }
  if (direct.turn && !result.nativeTerrainDirectDraws)
    throw std::invalid_argument("Native terrain context without draws");
  if(sessionInput&&(entered!=returned||entered>result.queues))throw std::invalid_argument("Session producer queue boundary");
  if(sessionInput&&complete)throw std::invalid_argument("Session producer requires external closure");
  if (complete && (entered != result.queues || returned != result.queues ||
      result.operations.empty() || result.operations.back().fields[2] != (wholeUpdate?MNM_PRODUCER_UPDATE_END:12u) || (wholeUpdate&&!ended)))
    throw std::invalid_argument("Incomplete producer queue prefix");
}
void appendCanvasProducers(CanvasProducerStream &result, const std::vector<std::uint8_t> &bytes, bool complete) {
  appendCanvasProducersImpl<false>(result, bytes, complete, 0, {}, {}, {}, {});
}
CanvasProducerStream decodeOwnedWorldSources(const std::vector<std::uint8_t> &bytes, unsigned recordHint,
                                              const TerrainSourceResolver& terrainSource, const TerrainDrawResolver& terrainDraw,
                                      const BodyAssetResolver& bodyAsset, const TerrainOrderResolver& terrainOrder) {
  CanvasProducerStream result{0,{}};
  appendCanvasProducersImpl<true>(result, bytes, false, recordHint, terrainSource, terrainDraw, bodyAsset, terrainOrder);
  return result;
}
CanvasProducerStream decodeCanvasProducers(const std::vector<std::uint8_t> &b, bool complete,
                                           const TerrainSourceResolver& terrainSource, const TerrainDrawResolver& terrainDraw,
                                      const BodyAssetResolver& bodyAsset, const TerrainOrderResolver& terrainOrder) {
 CanvasProducerStream result{0,{}};
 appendCanvasProducersImpl<false>(result,b,complete,0,terrainSource,terrainDraw,bodyAsset,terrainOrder);
 return result;
}
void CanvasProducerReplay::apply(const CanvasProducer &c) {
  const auto &r = c.fields;
  const auto id = r[3];
  switch (r[2]) {
  case 1:
    canvases_.create(id, r[5], r[6]);
    break;
  case 2:
    canvases_.release(id);
    break;
  case 3:
  case 4:
  case 10:
  case 11:
  case 12:
  case MNM_PRODUCER_UPDATE_END:
  case MNM_PRODUCER_PAYLOAD_SOURCE:
    break;
  case 5:
    canvases_.fill(id, rect(c), r[14]);
    break;
  case 6:
    if(r[23]==MNM_PRODUCER_NATIVE_COPY_STRETCH){
      if(!nativeCopyMetadata(r,true)||r[8]>2048||r[9]>2048)
        throw std::invalid_argument("Invalid native stretch metadata");
      canvases_.stretchCopy(r[4],id,rect(c),{int(r[8]),int(r[9]),int(r[8]+r[15]),int(r[9]+r[16])},
                           r[14]==0xffffffffu?std::nullopt:std::optional<std::uint16_t>(r[14]));
      break;
    }
    if(r[23]){
      if(r[23]!=MNM_PRODUCER_NATIVE_COPY_RECT_REFUSED||r[21]!=MNM_PRODUCER_NATIVE_COPY_RECT_HRESULT||r[18]||!c.bytes().empty()||
         copyRectRefusals_==std::numeric_limits<std::uint64_t>::max())
        throw std::invalid_argument("Unproven native COPY refusal");
      ++copyRectRefusals_;break;
    }
    canvases_.copy(r[4], id, rect(c), signedWord(r[8]), signedWord(r[9]),
                   r[14] == 0xffffffff ? std::nullopt
                                       : std::optional<std::uint16_t>(r[14]));
    break;
  case 7: {
    if (r[14])
      throw std::invalid_argument("JPEG requires recovered RGB565 format");
    std::string name(c.bytes().begin(), c.bytes().end() - 1);
    auto decoded = assets::decodeJpeg(source_(name));
    if (auto *e = std::get_if<assets::JpegError>(&decoded))
      throw std::invalid_argument("JPEG source refused: " + e->detail);
    const auto &jpg = std::get<assets::JpegImage>(decoded);
    const auto width = std::min(jpg.width, r[5]),
               height = std::min(jpg.height, r[6]);
    render::Image pixels{int(width), int(height), {}};
    pixels.pixels.reserve(std::size_t(width) * height);
    for (unsigned y = 0; y < height; ++y)
      for (unsigned x = 0; x < width; ++x) {
        const auto p = (std::size_t(y) * jpg.width + x) * 3;
        pixels.pixels.push_back((jpg.rgb[p] >> 3) << 11 |
                                (jpg.rgb[p + 1] >> 2) << 5 |
                                (jpg.rgb[p + 2] >> 3));
      }
    canvases_.update(id, 0, 0, pixels);
    break;
  }
  case 8: {
    const auto p = r[19];
    if (word(c.bytes(), p) != 0 || word(c.bytes(), p + 4) != 0xf800 ||
        word(c.bytes(), p + 8) != 0x07e0 || word(c.bytes(), p + 12) != 0x001f)
      throw std::invalid_argument(
          "Font format/masks outside recovered RGB565 scope");
    std::array<float, 64> table;
    for (unsigned k = 0; k < 64; ++k) {
      const auto raw = word(c.bytes(), p + 16 + k * 4);
      std::memcpy(&table[k], &raw, 4);
    }
    canvases_.glyph(id, *frames_.frame(c, true), signedWord(r[8]), signedWord(r[9]),
                    rect(c), {r[15], r[16], r[17]}, table);
    break;
  }
  case 9: {
    std::array<std::uint16_t, 256> colours{};
    std::array<int, 16> offsets{};
    if (r[20] == 512)
      for (unsigned k = 0; k < 256; ++k)
        colours[k] = c.bytes().at(r[19] + k * 2) |
                     unsigned(c.bytes().at(r[19] + k * 2 + 1)) << 8;
    if (r[20] == 64)
      for (unsigned k = 0; k < 16; ++k)
        offsets[k] = signedWord(word(c.bytes(), r[19] + k * 4));
    canvases_.raster(id, *frames_.frame(c, r[17] != 0), signedWord(r[8]),
                     signedWord(r[9]), rect(c), r[14], signedWord(r[15]),
                     colours, offsets, r[20] == 64 ? r[16] : 16, invalidate_);
    break;
  }
  case 26: {
    if(r[14] || r[15]>3 || !r[19] || r[19]>64 || !r[20] || r[20]>64 || c.bytes().size()!=r[19]*r[20]*2)
      throw std::invalid_argument("Invalid owned colour rectangle input");
    assets::SpriteFrame frame{};frame.width=r[19];frame.height=r[20];frame.opaqueMask.assign(r[19]*r[20],1);
    std::vector<std::uint16_t> pixels;pixels.reserve(r[19]*r[20]);
    for(unsigned i=0;i<r[19]*r[20];++i)pixels.push_back(c.bytes()[i*2]|unsigned(c.bytes()[i*2+1])<<8);
    frame.pixels=std::move(pixels);std::array<std::uint16_t,256> colours{};std::array<int,16> offsets{};
    const unsigned mode=r[15]==0?0:r[15]==1?4:r[15]==2?1:2;
    canvases_.raster(id,frame,signedWord(r[8]),signedWord(r[9]),rect(c),mode,8,colours,offsets,16,invalidate_);
    break;
  }
  case 14: {
    if (r[14] || c.bytes().size() != 20)
      throw std::invalid_argument(
          "RGB addition requires recovered RGB565 input");
    const auto width = word(c.bytes(), 0), height = word(c.bytes(), 4);
    const auto x = signedWord(r[8]), y = signedWord(r[9]);
    if (width > 2048 || height > 2048 || std::int64_t(x) + width > 2147483647 ||
        std::int64_t(y) + height > 2147483647)
      throw std::invalid_argument(
          "RGB addition extent outside admitted bounds");
    auto area = rect(c);
    area.left = std::max(area.left, x);
    area.top = std::max(area.top, y);
    area.right = std::min(area.right, int(std::int64_t(x) + width));
    area.bottom = std::min(area.bottom, int(std::int64_t(y) + height));
    canvases_.addRgb(id, area,
                     {word(c.bytes(), 8) & 0xffff, word(c.bytes(), 12) & 0xffff,
                      word(c.bytes(), 16) & 0xffff},invalidate_);
    break;
  }
  case 15:
  case 16:
  case 17:
    if (r[17])
      throw std::invalid_argument(
          "Panel format outside recovered RGB565 scope");
    canvases_.panel(id, rect(c), r[2], r[14], r[15] != 0, r[16] != 0);
    break;
  case 24: {
    const auto m = [&](unsigned i) { return word(c.bytes(), i * 4); };
    render::MinimapOverlayView v{signedWord(m(1)), signedWord(m(2)), signedWord(m(3)), signedWord(m(4)),
        signedWord(m(5)), signedWord(m(6)), signedWord(m(7)), signedWord(m(8)), m(9), m(10) != 0};
    canvases_.minimap(id, int(r[7]), [&](render::MinimapPlane &p) -> std::size_t {
      if (m(0) == 0) {
        std::array<std::uint16_t, 9> palette{};
        for (unsigned i = 0; i < 9; ++i) { if (m(28+i) > 65535) throw std::invalid_argument("Invalid marker palette word"); palette[i] = m(28+i); }
        const auto offset = render::drawMinimapCellMarker(p, v,
            {signedWord(m(13)), signedWord(m(14)), m(15), m(16) != 0}, palette, m(12) != 0);
        if (offset != r[21]) throw std::runtime_error("Minimap cell return offset differs");
        return offset;
      }
      if (m(0) == 1) {
        std::vector<render::MinimapCreatureMarker> markers;
        for (unsigned i = 0; i < m(17); ++i) {
          const auto at = 148 + i * 12; const auto hidden = word(c.bytes(), at+8);
          if (hidden > 1) throw std::invalid_argument("Invalid closed creature visibility");
          markers.push_back({signedWord(word(c.bytes(), at)), signedWord(word(c.bytes(), at+4)), hidden != 0});
        }
        const auto result = render::drawMinimapCreatureMarkers(p, v, markers, m(11) != 0);
        if (unsigned(result.gridWidth) != r[19] || unsigned(result.gridHeight) != r[20])
          throw std::runtime_error("Minimap creature dimension refresh differs");
        return result.drawn;
      }
      v.orientation = r[17]; // Selected outline entry is independent of stored terrain/marker orientation.
      render::MinimapCameraOutline outline{signedWord(m(18)), signedWord(m(19)), {},
                                          m(MNM_MINIMAP_CAMERA_BORDER_WORD) == 0};
      for (unsigned i = 0; i < 4; ++i) outline.corners[i] = {signedWord(m(20+i*2)), signedWord(m(21+i*2))};
      const auto result = render::drawMinimapCameraOutline(p, v, outline);
      if (result.originX != signedWord(r[19]) || result.originY != signedWord(r[20]))
        throw std::runtime_error("Minimap camera origin differs");
      return 0;
    }, true);
    break;
  }
  case 23:
    for (unsigned i = 0; i < r[14]; ++i)
      canvases_.update(id, signedWord(word(c.bytes(), i * 12)), signedWord(word(c.bytes(), i * 12 + 4)), {1, 1, {word(c.bytes(), i * 12 + 8)}});
    break;
  case 22: {
    std::vector<std::uint16_t> colours;
    std::vector<unsigned char> hidden;
    for (std::size_t i = 0; i < c.bytes().size(); i += 3) {
      colours.push_back(unsigned(c.bytes()[i]) | unsigned(c.bytes()[i + 1]) << 8);
      if (c.bytes()[i + 2] > 1 || (!r[17] && c.bytes()[i + 2])) throw std::invalid_argument("Invalid minimap visibility");
      hidden.push_back(c.bytes()[i + 2]);
    }
    // V2 uses the validated four-orientation service and owned prior auxiliary
    // composition. V1 retains its historical orientation-zero contract.
    if (r[19] == 0xfffffffeu) {
      render::MinimapPlane history{};
      if (r[17]) { const auto image = canvases_.read(r[4]); history = {image.width, image.height, image.width, {}}; history.words.reserve(image.pixels.size()); for (auto p : image.pixels) history.words.push_back(std::uint16_t(p)); }
      render::MinimapTerrain terrain{int(r[14]), int(r[15]), signedWord(r[10]), signedWord(r[11]), signedWord(r[8]), signedWord(r[9]), r[16], colours, hidden};
      canvases_.minimap(id, int(r[7]), [&](render::MinimapPlane &plane) { render::drawMinimapTerrain(plane, terrain, r[17] ? &history : nullptr); return 0; }, true);
    } else if (r[16]) throw std::invalid_argument("Minimap invalidation result missing");
    else canvases_.terrainMap(id, signedWord(r[8]), signedWord(r[9]), int(r[14]), int(r[15]), signedWord(r[10]), signedWord(r[11]), colours, hidden, r[17] ? r[4] : 0);
    break;
  }
  case 21:
    canvases_.fade(id,r[7],reconstruction::rendering::fadeWordCount(r[5],r[6],r[7]),r[14] ? 0x7def : 0x7bef);
    break;
  case 20: {
    if (r[14]) throw std::invalid_argument("BMP requires RGB565 destination");
    std::string name(c.bytes().begin(), c.bytes().end() - 1);
    const auto raw = source_(name);
    if (raw.size() < 54 || raw[0] != 'B' || raw[1] != 'M' || word(raw, 14) != 40)
      throw std::invalid_argument("Unsupported bitmap file header");
    const auto bits = unsigned(raw[28]) | unsigned(raw[29]) << 8;
    if (bits != 1 && bits != 4 && bits != 8 && bits != 24)
      throw std::invalid_argument("Unsupported bitmap source depth");
    const auto palette = bits == 24 ? 0 : (1u << bits) * 4;
    const auto offset = word(raw, 10);
    if (raw.size() < 54 + palette || offset < 54 + palette || offset > raw.size())
      throw std::invalid_argument("Unclosed bitmap source extent");
    render::DibInput dib;
    std::copy_n(raw.begin() + 14, 40, dib.header.begin());
    dib.palette.assign(raw.begin() + 54, raw.begin() + 54 + palette);
    dib.pixels.assign(raw.begin() + offset, raw.end());
    dib.usage = bits == 24 ? 1 : 0;
    placeDib(canvases_,c,render::decodeDibRgb(dib),signedWord(r[8]),signedWord(r[9]));
    break;
  }
  case 19: {
    render::DibInput dib;
    std::copy_n(c.bytes().begin(), 40, dib.header.begin());
    dib.palette.assign(c.bytes().begin() + 40, c.bytes().begin() + r[19]);
    dib.pixels.assign(c.bytes().begin() + r[19], c.bytes().end());
    dib.usage = r[14];
    placeDib(canvases_,c,render::decodeDibRgb(dib),signedWord(r[8]),signedWord(r[9]));
    break;
  }
  case 18: {
    std::vector<std::uint8_t> raw(c.bytes().begin(), c.bytes().begin() + r[19]);
    if (raw.size() < 897 || raw[raw.size() - 769] != 12)
      throw std::invalid_argument("PCX producer source lacks terminal palette");
    std::copy_n(c.bytes().begin() + r[19], 768, raw.end() - 768);
    auto decoded = assets::decodePcx(raw);
    if (auto *e = std::get_if<assets::PcxError>(&decoded))
      throw std::invalid_argument("PCX producer refused: " + e->detail);
    const auto &pcx = std::get<assets::PcxImage>(decoded);
    if (pcx.width != r[14] || pcx.height != r[15] ||
        pcx.bytesPerLine != pcx.width)
      throw std::invalid_argument(
          "PCX producer requires recovered unpadded source rows");
    render::Image pixels{int(pcx.width), int(pcx.height), {}};
    for (auto index : pcx.indices) {
      const auto &rgb = pcx.palette[index];
      pixels.pixels.push_back((rgb[0] >> 3) << 11 | (rgb[1] >> 2) << 5 |
                              (rgb[2] >> 3));
    }
    canvases_.update(id, 0, 0, pixels);
    break;
  }
  case 13:
    throw std::runtime_error("Original producer capture refused input, code " +
                             std::to_string(r[14]));
  default:
    throw std::invalid_argument("Unknown producer operation");
  }
  if (!mirrored_)canvases_.publishWrites();
}
void CanvasProducerReplay::invalidateWorld(const CanvasProducer &c) {
  if (!mirrored_ || (c.fields[2] != 9 && c.fields[2] != 14 && c.fields[2] != 26))
    throw std::invalid_argument("GPU invalidation requires a mirrored World raster");
  invalidate_ = true;
  try { apply(c); } catch (...) { invalidate_ = false; throw; }
  invalidate_ = false;
}
} // namespace mnm::legacy
