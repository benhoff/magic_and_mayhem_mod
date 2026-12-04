#include "world_continuous.hpp"
#include "../../protocols/include/mnm/world_continuous_checksum.h"
#include "../../protocols/include/mnm/world_reply_wake_v1.h"
#include "../../protocols/include/mnm/world_descriptor_capability_v1.h"
#include "../../protocols/include/mnm/world_body_assets_v2.h"
#include "../../assets/sprite_loader.hpp"
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include "../../protocols/include/mnm/world_terrain_draws_v1.h"
#include "../../protocols/include/mnm/world_terrain_assets_v1.h"
#include "../../protocols/include/mnm/canvas_producers_v3.h"
#include <algorithm>
#include <cerrno>
#include <unistd.h>
#include <cstring>
#include <limits>
#include <stdexcept>
namespace mnm::legacy {
namespace {
unsigned word(const std::uint8_t *p, unsigned n) {
  p += n * 4;
  return p[0] | unsigned(p[1]) << 8 | unsigned(p[2]) << 16 |
         unsigned(p[3]) << 24;
}
void put(std::uint8_t *p, unsigned n, unsigned v) {
  p += n * 4;
  for (unsigned i = 0; i < 4; ++i)
    p[i] = std::uint8_t(v >> (i * 8));
}
std::uint64_t wide(const std::uint8_t *p, unsigned n) {
  return word(p, n) | (std::uint64_t(word(p, n + 1)) << 32);
}
unsigned load(const std::uint8_t *p, unsigned n) {
  return __atomic_load_n(reinterpret_cast<const unsigned *>(p + n * 4),
                         __ATOMIC_ACQUIRE);
}
void store(std::uint8_t *p, unsigned n, unsigned v) {
  __atomic_store_n(reinterpret_cast<unsigned *>(p + n * 4), v,
                   __ATOMIC_RELEASE);
}
unsigned checksum(const std::uint8_t *p, std::size_t n) {
  return mnm_cont_crc32c(p, unsigned(n));
}
void require(bool b, const char *s) {
  if (!b)
    throw std::invalid_argument(s);
}
constexpr unsigned requestAt = MNM_CONT_SLOT_HEADER + MNM_CONT_SOURCE_BYTES;
constexpr unsigned replyAt = requestAt + MNM_CONT_REQUEST_BYTES;
} // namespace
void WorldContinuousChannel::create(const QString &path, std::uint64_t nonce,
                                    std::uint64_t target, bool resident, bool snapshot, bool prefixes) {
  require(!prefixes || resident, "Source chunks require resident delivery");
  require(!snapshot || resident,"Owned snapshot requires resident delivery");
  require(nonce != 0, "Zero continuous session nonce");
  QFile f(path);
  require(f.open(QIODevice::ReadWrite | QIODevice::NewOnly),
          "Existing continuous session");
  require(f.resize(MNM_CONT_BYTES), "Cannot bound continuous channel");
  auto *p = f.map(0, MNM_CONT_BYTES);
  require(p, "Cannot map continuous channel");
  std::memset(p, 0, MNM_CONT_HEADER);
  std::memcpy(p, prefixes && snapshot ? MNM_CONT_OWNED_PREFIX_MAGIC : prefixes ? MNM_CONT_PREFIX_MAGIC : snapshot ? MNM_CONT_SNAPSHOT_MAGIC : resident ? MNM_CONT_RESIDENT_MAGIC : MNM_CONT_MAGIC, 8);
  put(p, 2, prefixes && snapshot ? MNM_CONT_OWNED_PREFIX_VERSION : prefixes ? MNM_CONT_PREFIX_VERSION : snapshot ? MNM_CONT_SNAPSHOT_VERSION : resident ? MNM_CONT_RESIDENT_VERSION : MNM_CONT_VERSION);
  put(p, 5, prefixes && snapshot ? MNM_CONT_OWNED_PREFIX_MODE : prefixes ? MNM_CONT_PREFIX_MODE : snapshot ? MNM_CONT_SNAPSHOT_MODE : resident ? MNM_CONT_RESIDENT_MODE : 0);
  put(p, 3, MNM_CONT_HEADER);
  put(p, 4, MNM_CONT_BYTES);
  put(p, 6, unsigned(nonce));
  put(p, 7, unsigned(nonce >> 32));
  put(p, 12, unsigned(target));
  put(p, 13, unsigned(target >> 32));
  require(f.unmap(p), "Cannot release initialized mapping");
  if (snapshot && mnm_cont_crc32c_accelerated()) {
    // The offer is complete before the constructor publishes the native role.
    // A pre-existing path or a failed write leaves the older selection usable.
    QFile offer(path + MNM_WORLD_DESCRIPTOR_CAP_SUFFIX);
    if (offer.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
      unsigned char bytes[MNM_WORLD_DESCRIPTOR_CAP_BYTES];
      mnm_world_descriptor_cap_encode(bytes, unsigned(nonce), unsigned(nonce >> 32));
      if (offer.write(reinterpret_cast<const char *>(bytes), sizeof(bytes)) != qint64(sizeof(bytes)) ||
          !offer.flush())
        offer.remove();
    }
  }
}
WorldContinuousChannel::WorldContinuousChannel(const QString &path, bool replyWake, bool terrainSources,
                                               const QString &bodyAssets)
    : file_(path) {
  require(file_.open(QIODevice::ReadWrite) && file_.size() == MNM_CONT_BYTES,
          "Continuous channel extent");
  map_ = file_.map(0, MNM_CONT_BYTES);
  require(map_, "Continuous channel mapping");
  try {
    const bool ownedPrefixes=!std::memcmp(map_, MNM_CONT_OWNED_PREFIX_MAGIC, 8);
    prefixes_ = ownedPrefixes || !std::memcmp(map_, MNM_CONT_PREFIX_MAGIC, 8);
    snapshot_ = ownedPrefixes || !std::memcmp(map_, MNM_CONT_SNAPSHOT_MAGIC, 8);
    resident_ = prefixes_ || snapshot_ || !std::memcmp(map_, MNM_CONT_RESIDENT_MAGIC, 8);
    nonce_ = nonce();
    target_ = target();
    require(!std::memcmp(map_, prefixes_ && snapshot_ ? MNM_CONT_OWNED_PREFIX_MAGIC : prefixes_ ? MNM_CONT_PREFIX_MAGIC : snapshot_ ? MNM_CONT_SNAPSHOT_MAGIC : resident_ ? MNM_CONT_RESIDENT_MAGIC : MNM_CONT_MAGIC, 8) &&
                word(map_, 2) == (prefixes_ && snapshot_ ? MNM_CONT_OWNED_PREFIX_VERSION : prefixes_ ? MNM_CONT_PREFIX_VERSION : snapshot_ ? MNM_CONT_SNAPSHOT_VERSION : resident_ ? MNM_CONT_RESIDENT_VERSION : MNM_CONT_VERSION) &&
                word(map_, 3) == MNM_CONT_HEADER &&
                word(map_, 4) == MNM_CONT_BYTES && word(map_, 5) == (prefixes_ && snapshot_ ? MNM_CONT_OWNED_PREFIX_MODE : prefixes_ ? MNM_CONT_PREFIX_MODE : snapshot_ ? MNM_CONT_SNAPSHOT_MODE : resident_ ? MNM_CONT_RESIDENT_MODE : 0) &&
                nonce() != 0,
            "Continuous channel header");
    for (unsigned i = 14; i < 32; ++i)
      require(word(map_, i) == 0, "Continuous header reserved");
    require(!cancelled() && !finished(), "Terminal continuous session");
    unsigned expected = 0;
    require(__atomic_compare_exchange_n(reinterpret_cast<unsigned *>(map_ + 32),
                                        &expected, 1, false, __ATOMIC_ACQ_REL,
                                        __ATOMIC_ACQUIRE),
            "Continuous native role already owned");
    if (replyWake && resident_)
      openReplyWake(path);
    if (terrainSources) openTerrainCatalog(path);
    if (resident_ && !bodyAssets.isEmpty()) openBodyCatalog(path,bodyAssets);
  } catch (...) {
    file_.unmap(map_);
    map_ = nullptr;
    throw;
  }
}
namespace {
constexpr char referenceMagic[] = "MNMREF01";
constexpr unsigned referenceHeader = 56;
const std::uint8_t* captureBytes(const QByteArray& bytes) {
  return reinterpret_cast<const std::uint8_t*>(bytes.constData());
}
QByteArray catalogDigest(const QByteArray& terrain,const QByteArray& body) {
  QCryptographicHash hash(QCryptographicHash::Sha256);
  hash.addData(terrain);
  hash.addData(body);
  return hash.result();
}
}

WorldContinuousChannel::WorldContinuousChannel(const ReferenceCapture& capture) : nonce_(capture.nonce) {
  QFile file(capture.path);
  require(nonce_ && file.open(QIODevice::ReadOnly),"Resident reference catalog unavailable");
  const auto header=file.read(referenceHeader);
  const auto* h=captureBytes(header);
  require(header.size()==referenceHeader && !std::memcmp(h,referenceMagic,8) &&
          wide(h,2)==nonce_,"Resident reference catalog identity");
  const auto terrainSize=word(h,4),bodySize=word(h,5);
  require((!terrainSize || (terrainSize>=MNM_TS_DATA && terrainSize<=MNM_TS_BYTES)) &&
          (!bodySize || (bodySize>=MNM_WB_DATA && bodySize<=MNM_WB_BYTES)) &&
          file.size()==referenceHeader+terrainSize+bodySize,"Resident reference catalog extent");
  capturedTerrain_=file.read(terrainSize);
  capturedBody_=file.read(bodySize);
  require(capturedTerrain_.size()==terrainSize && capturedBody_.size()==bodySize &&
          catalogDigest(capturedTerrain_,capturedBody_)==header.mid(24),
          "Resident reference catalog checksum");

  if (terrainSize) {
    terrainMap_=reinterpret_cast<std::uint8_t*>(capturedTerrain_.data());
    require(load(terrainMap_,MNM_TS_USED/4)==terrainSize,"Resident captured terrain extent");
    terrainCells_=true;
  }
  if (bodySize) {
    bodyMap_=reinterpret_cast<std::uint8_t*>(capturedBody_.data());
    bodyCatalogUsed_=bodySize;
    bodyFrameCount_=word(bodyMap_,5);
    require(!std::memcmp(bodyMap_,MNM_WB_MAGIC,8) &&
            word(bodyMap_,2)==MNM_WB_BYTES && wide(bodyMap_,3)==nonce_ &&
            bodyFrameCount_ && bodyFrameCount_<=MNM_WB_MAX_FRAMES &&
            nativeBodyPalettes()<=MNM_WB_MAX_PALETTES,"Resident captured body directory");
    bodyFrameFamilies_.fill(MNM_WB_MAX_FAMILIES);
    for (unsigned family=0;family<MNM_WB_MAX_FAMILIES;++family) {
      const auto* entry=bodyMap_+MNM_WB_FAMILIES+family*MNM_WB_FAMILY_BYTES;
      const auto first=word(entry,0),count=word(entry,1);
      require(first<=bodyFrameCount_ && count<=bodyFrameCount_-first,"Resident captured body family extent");
      for (unsigned frame=first;frame<first+count;++frame) {
        require(bodyFrameFamilies_[frame]==MNM_WB_MAX_FAMILIES,"Resident captured body family overlap");
        bodyFrameFamilies_[frame]=std::uint8_t(family);
      }
    }
    require(std::none_of(bodyFrameFamilies_.begin(),bodyFrameFamilies_.begin()+bodyFrameCount_,
                         [](unsigned family){return family==MNM_WB_MAX_FAMILIES;}),
            "Resident captured body family gaps");
  }
}

qint64 WorldContinuousChannel::saveReferenceCapture(const QString& path) const {
  require(map_ && snapshot_ && prefixes_ && cancelled() && referenceCaptureSupported(),
          "Resident reference capture requires retired one-way delivery");
  QByteArray terrain,body;
  if (terrainMap_) {
    const auto size=load(terrainMap_,MNM_TS_USED/4);
    require(size>=MNM_TS_DATA && size<=MNM_TS_BYTES,"Resident terrain capture extent");
    terrain=QByteArray(size,0);
    auto* data=reinterpret_cast<std::uint8_t*>(terrain.data());
    put(data,MNM_TS_USED/4,size);
    // Only entries beneath the published extent are immutable.
    std::memcpy(data+MNM_TS_DATA,terrainMap_+MNM_TS_DATA,size-MNM_TS_DATA);
  }
  if (bodyMap_) {
    const auto palettes=nativeBodyPalettes();
    require(palettes<=MNM_WB_MAX_PALETTES,"Resident body capture palette extent");
    body=QByteArray(bodyCatalogUsed_,0);
    auto* data=reinterpret_cast<std::uint8_t*>(body.data());
    // Copy immutable spans. The published palette count is a separate word.
    std::memcpy(data,bodyMap_,MNM_WB_PALETTE_COUNT);
    std::memcpy(data+MNM_WB_READY,bodyMap_+MNM_WB_READY,
                MNM_WB_PALETTES-MNM_WB_READY+palettes*MNM_WB_PALETTE_BYTES);
    put(data,MNM_WB_PALETTE_COUNT/4,palettes);
    std::memcpy(data+MNM_WB_DATA,bodyMap_+MNM_WB_DATA,bodyCatalogUsed_-MNM_WB_DATA);
  }
  QByteArray header(referenceHeader,0);
  auto* h=reinterpret_cast<std::uint8_t*>(header.data());
  std::memcpy(h,referenceMagic,8);
  put(h,2,unsigned(nonce_));
  put(h,3,unsigned(nonce_>>32));
  put(h,4,unsigned(terrain.size()));
  put(h,5,unsigned(body.size()));
  header.replace(24,32,catalogDigest(terrain,body));
  QFile file(path);
  require(file.open(QIODevice::WriteOnly|QIODevice::NewOnly),"Cannot create resident reference catalog");
  if (file.write(header)!=header.size() || file.write(terrain)!=terrain.size() ||
      file.write(body)!=body.size() || !file.flush()) {
    file.remove();
    throw std::runtime_error("Cannot publish resident reference catalog");
  }
  return header.size()+terrain.size()+body.size();
}

void WorldContinuousChannel::openTerrainCatalog(const QString& path) {
  const auto name=QFileInfo(path).dir().filePath("terrain-handoff/" MNM_TS_FILE);
  if (QFileInfo(name).isSymLink()) return;
  terrainCatalog_.setFileName(name);
  if (!terrainCatalog_.open(QIODevice::ReadWrite|QIODevice::ExistingOnly)) return;
  const auto extent=terrainCatalog_.size();
  const bool forward=extent==MNM_TD_FORWARD_BYTES;
  const bool assembled=forward || extent==MNM_TD_ASSEMBLED_BYTES;
  const bool ready=extent==MNM_TA_PLAN_BYTES;
  const bool planReferences=assembled || extent==MNM_TD_PLAN_BYTES;
  const bool cells=ready || extent==MNM_TA_BYTES;
  if (extent!=MNM_TS_BYTES && extent!=MNM_TD_BYTES && !planReferences && !cells) return;
  auto* map=terrainCatalog_.map(0,extent);
  if (!map) return;
  if (std::memcmp(map,MNM_TS_MAGIC,8) || word(map,2)!=extent ||
      (cells && std::memcmp(map+MNM_TS_BYTES,MNM_TA_MAGIC,8)) ||
      (ready && std::memcmp(map+MNM_TA_PLAN_OFFSET,MNM_TA_PLAN_MAGIC,8)) ||
      ((extent==MNM_TD_BYTES || planReferences) &&
       std::memcmp(map+MNM_TD_OFFSET,forward?MNM_TD_FORWARD_MAGIC:assembled?MNM_TD_ASSEMBLED_MAGIC:
                   planReferences?MNM_TD_PLAN_MAGIC:MNM_TD_MAGIC,8)) ||
      load(map,MNM_TS_READY/4) || load(map,MNM_TS_USED/4)!=MNM_TS_DATA) {
    terrainCatalog_.unmap(map);
    return;
  }
  terrainMap_=map;
  terrainCells_=cells;
  terrainAssembled_=assembled || ready;
  if (forward) terrainForward_=map+MNM_TF_OFFSET;
  if (extent==MNM_TD_BYTES || planReferences || ready) {
    terrainDraws_=map+(ready?MNM_TA_PLAN_OFFSET:MNM_TD_OFFSET);
    terrainDrawStride_=(planReferences || ready)?MNM_TD_PLAN_ROW_BYTES:MNM_TD_ROW_BYTES;
  }
  put(map,MNM_TS_NONCE/4,unsigned(nonce_));
  put(map,MNM_TS_NONCE/4+1,unsigned(nonce_>>32));
  store(map,MNM_TS_READY/4,1);
}

std::shared_ptr<const std::vector<std::uint8_t>> WorldContinuousChannel::terrainSource(
    std::uint32_t id, std::uint32_t crc, std::uint32_t frameSize) {
  const auto seen=terrainEntries_.find(id);
  if (seen!=terrainEntries_.end()) {
    require(seen->second.crc==crc && seen->second.size==frameSize,"Native terrain source identity changed");
    ++terrainCacheHits_;
    return seen->second.payload;
  }
  const auto used=load(terrainMap_,MNM_TS_USED/4);
  const auto size=frameSize+MNM_TS_PALETTE;
  require(terrainEntries_.size()<MNM_TS_MAX_DEFINITIONS && frameSize>=40 &&
          frameSize<=MNM_TS_FRAME_MAX && id>=MNM_TS_DATA && !(id&3) &&
          used<=MNM_TS_BYTES && id<used && used-id>=MNM_TS_ENTRY &&
          size<=used-id-MNM_TS_ENTRY,"Native terrain source extent");
  const auto* entry=terrainMap_+id;
  const auto* bytes=entry+MNM_TS_ENTRY;
  require(word(entry,0)==frameSize && word(entry,1)==crc && checksum(bytes,size)==crc,
          "Native terrain source checksum");
  auto payload=std::make_shared<const std::vector<std::uint8_t>>(bytes,bytes+size);
  terrainEntries_.emplace(id,TerrainEntry{crc,frameSize,payload});
  return payload;
}

CanvasProducer WorldContinuousChannel::terrainDraw(const TerrainDrawContext& context,
                                                    unsigned id, unsigned sequence, TerrainPlacement placement) {
  const bool clipped=placement==TerrainPlacement::clipped;
  const bool refreshed=placement==TerrainPlacement::blueRefresh;
  const bool cells=context.grid!=0;
  require(cells?terrainCells_:terrainDraws_!=nullptr,"Unnegotiated native terrain placement");
  const auto used=load(terrainMap_,MNM_TS_USED/4);
  const bool planReferences=!cells && terrainDrawStride_==MNM_TD_PLAN_ROW_BYTES;
  require(!(clipped || refreshed) || (!cells && planReferences),"Native terrain variant plan layout");
  const std::uint8_t* row=nullptr;
  unsigned handle=id,x,y;
  if (cells) {
    std::int32_t localX,localY;
    require(mnm_ta_project(context.grid,context.start,context.cell,&localX,&localY),
            "One-way terrain placement outside projection bounds");
    x=static_cast<unsigned>(localX);
    y=static_cast<unsigned>(localY);
  } else {
    require(load(terrainDraws_,MNM_TD_TURN/4)==context.turn,"Stale native terrain draw turn");
    const auto count=word(terrainDraws_,MNM_TD_COUNT/4);
    require(id && id<=count && count<=MNM_TD_MAX_ROWS,"Native terrain draw ordinal");
    row=terrainDraws_+MNM_TD_ROWS+(id-1)*terrainDrawStride_;
    handle=word(row,clipped || refreshed?MNM_TD_PLAN_CLIPPED/4:0);
    x=word(row,1);
    y=word(row,2);
  }
  require(used<=MNM_TS_BYTES && handle>=MNM_TS_DATA && !(handle&3) &&
          handle<used && used-handle>=MNM_TS_ENTRY,"Native terrain draw source handle");
  const auto* entry=terrainMap_+handle;
  const auto size=word(entry,0), crc=word(entry,1), shade=word(entry,3)&0xffffu;
  const bool black=planReferences && placement==TerrainPlacement::ordinary && word(entry,3)==MNM_TD_BLACK_STYLE;
  if (planReferences) {
    const auto style=word(row,MNM_TD_PLAN_STYLE/4);
    const auto catalogStyle=clipped?style:black?MNM_TD_BLACK_STYLE:
        (style+(2u<<16))|(refreshed?MNM_TS_BLUE_STYLE:0u);
    require(!refreshed || (word(terrainMap_,MNM_TS_BLUE_TAG/4)==MNM_TS_BLUE_MAGIC &&
                            (style>>16)==1 && (style&0xffff)!=MNM_TD_BLACK_SHADE),
            "Native blue refresh terrain placement");
    require(word(entry,2)==word(row,MNM_TD_PLAN_FRAME/4) && word(entry,3)==catalogStyle &&
            (style&0xffffu)==shade && (!clipped || shade==MNM_TD_BLACK_SHADE),
            "Native terrain draw plan source identity");
  }
  if (cells) {
    const auto style=word(entry,3);
    const auto ordinal=(style&~MNM_TS_BLUE_STYLE)>>16;
    require((ordinal==2 || ordinal==3) && shade!=MNM_TD_BLACK_SHADE &&
            (!(style&MNM_TS_BLUE_STYLE) || ordinal==3),"Invalid one-way terrain source style");
  }
  CanvasProducer draw{};
  draw.ownedPayload=terrainSource(handle,crc,size);
  require(word(draw.bytes().data(),0)==size && !word(draw.bytes().data(),7),
          "Invalid native terrain draw frame");
  draw.nativeSourceCrc=crc;
  if (cells)
    draw.oneWayTerrain=OneWayTerrainPlacement{context.cell,word(entry,2),word(entry,3),context.translation};
  auto& r=draw.fields;
  r[0]=96+size+MNM_TS_PALETTE;
  r[1]=sequence;
  r[2]=MNM_PRODUCER_RASTER;
  r[3]=context.canvas;
  std::copy(context.extent.begin(),context.extent.end(),r.begin()+5);
  r[8]=x+context.translation[0];
  r[9]=y+context.translation[1];
  std::copy(context.clip.begin(),context.clip.end(),r.begin()+10);
  r[15]=black?0:clipped?3:2;
  r[16]=black?0:shade&0x8000u ? shade|0xffff0000u : shade;
  r[17]=1;
  r[18]=size+MNM_TS_PALETTE;
  r[19]=size;
  r[20]=MNM_TS_PALETTE;
  r[22]=black?0x5003b9:clipped?0x5003eb:0x5003c9;
  if (!cells) require(load(terrainDraws_,MNM_TD_TURN/4)==context.turn,"Native terrain draw turn changed");
  if (black) directTerrainBlackDraws_.fetch_add(1,std::memory_order_relaxed);
  if (clipped) directTerrainClippedDraws_.fetch_add(1,std::memory_order_relaxed);
  return draw;
}

void WorldContinuousChannel::openBodyCatalog(const QString& path,const QString& game) {
  QFile manifest(QFileInfo(game).dir().filePath("manifest.json"));
  if (!manifest.open(QIODevice::ReadOnly) || manifest.size()>1024*1024) return;
  const auto proof=QJsonDocument::fromJson(manifest.read(1024*1024+1)).object()
      .value("live_terrain_handoff").toObject().value("redcap_cache").toObject();
  const auto paths=proof.value("asset_paths").toObject();
  const auto hashes=proof.value("sprites").toObject();
  const auto effectHashes=proof.value("effect_sprites").toObject();
  if (paths.isEmpty() && effectHashes.isEmpty()) return;
  bodyCatalog_.setFileName(path+MNM_WB_SUFFIX);
  if (!bodyCatalog_.open(QIODevice::ReadWrite|QIODevice::NewOnly)) return;
  if (bodyCatalog_.resize(MNM_WB_BYTES)) bodyMap_=bodyCatalog_.map(0,MNM_WB_BYTES);
  if (!bodyMap_) {
    bodyCatalog_.remove();
    return;
  }

  std::memset(bodyMap_,0,MNM_WB_DATA);
  std::memcpy(bodyMap_,MNM_WB_MAGIC,8);
  put(bodyMap_,2,MNM_WB_BYTES);
  put(bodyMap_,3,unsigned(nonce_));
  put(bodyMap_,4,unsigned(nonce_>>32));
  unsigned used=MNM_WB_DATA;
  const bool excaliburEnabled=qgetenv("MNM_EXCALIBUR_ASSET")!="0";
  // Admit the preexisting roster before spending capacity on effect sheets.
  for (unsigned index=0;index<MNM_WB_EFFECT_FIRST+1+MNM_WB_EFFECT_SHEETS;++index) {
    const unsigned family=index<MNM_WB_EFFECT_FIRST ? index :
        index==MNM_WB_EFFECT_FIRST ? MNM_WB_EXCALIBUR_SLOT : index-1;
    const auto key=QString::number(family);
    const bool excalibur=family==MNM_WB_EXCALIBUR_SLOT;
    const bool effect=family>=MNM_WB_EFFECT_FIRST && family<=MNM_WB_EFFECT_LAST;
    if (excalibur && !excaliburEnabled) continue;
    QString name=paths.value(key).toString();
    auto hash=hashes.value(key).toString().toLatin1();
    if (effect) {
      const auto sheet=QString::number(family-MNM_WB_EFFECT_FIRST+1);
      name=QStringLiteral("Sprites/effects%1.spr").arg(sheet);
      hash=effectHashes.value(sheet).toString().toLatin1();
    } else if (excalibur) {
      name=QStringLiteral(MNM_WB_EXCALIBUR_PATH);
      hash=proof.value("excalibur_sprite_sha256").toString().toLatin1();
    } else if (!name.startsWith("Creatures/") || name.mid(10).contains('/') ||
               !name.endsWith(".spr",Qt::CaseInsensitive)) {
      continue;
    }
    if (hash.size()!=64) continue;
    QFile spr(QDir(game).filePath(name));
    constexpr qint64 maxSpriteSize=8*1024*1024;
    if (!spr.open(QIODevice::ReadOnly) || spr.size()<24 || spr.size()>maxSpriteSize) continue;
    const auto input=spr.read(maxSpriteSize+1);
    if (input.size()>maxSpriteSize || QCryptographicHash::hash(input,QCryptographicHash::Sha256).toHex()!=hash)
      continue;
    const std::vector<std::uint8_t> bytes(input.begin(),input.end());
    const auto decoded=assets::decodeSprite(bytes);
    const auto* sprite=std::get_if<assets::Sprite>(&decoded);
    if (!sprite || sprite->version!=4 || sprite->storage!=assets::SpriteStorage::indexed8 ||
        sprite->frames.empty() || sprite->frames.size()>MNM_WB_MAX_FRAMES-bodyFrameCount_) continue;
    auto* familyEntry=bodyMap_+MNM_WB_FAMILIES+family*MNM_WB_FAMILY_BYTES;
    put(familyEntry,0,bodyFrameCount_);
    put(familyEntry,1,unsigned(sprite->frames.size()));
    for (const auto& frame : sprite->frames) {
      const unsigned id=bodyFrameCount_++;
      bodyFrameFamilies_[id]=std::uint8_t(family);
      const auto size=frame.encodedSize;
      if (!frame.paletteIndex || size<40 || size>MNM_WB_MAX_FRAME_BYTES || size>MNM_WB_BYTES-used)
        continue;
      auto* canonical=bodyMap_+used;
      std::memcpy(canonical,bytes.data()+frame.sourceOffset,size);
      put(canonical,7,0);
      auto* entry=bodyMap_+MNM_WB_FRAMES+id*MNM_WB_FRAME_BYTES;
      put(entry,0,used);
      put(entry,1,size);
      put(entry,2,mnm_world_body_shift_crc(checksum(canonical,size)));
      used+=size;
    }
  }
  if (!bodyFrameCount_) {
    bodyCatalog_.unmap(bodyMap_);
    bodyMap_=nullptr;
    bodyCatalog_.remove();
    return;
  }
  bodyCatalogUsed_=used;
  put(bodyMap_,5,bodyFrameCount_);
  store(bodyMap_,MNM_WB_READY/4,1);
}

std::array<std::uint64_t,MNM_WB_MAX_FAMILIES> WorldContinuousChannel::nativeBodyFamilyDraws() const {
  std::array<std::uint64_t,MNM_WB_MAX_FAMILIES> result{};
  for (unsigned family=0;family<result.size();++family)
    result[family]=nativeBodyFamilyDraws_[family].load(std::memory_order_relaxed);
  return result;
}

decltype(CanvasProducerStream::nativeEffectAssetDraws) WorldContinuousChannel::nativeEffectAssetDraws() const {
  decltype(CanvasProducerStream::nativeEffectAssetDraws) result{};
  for (unsigned sheet=0;sheet<result.size();++sheet)
    for (unsigned route=0;route<result[sheet].size();++route)
      result[sheet][route]=nativeEffectAssetDraws_[sheet][route].load(std::memory_order_relaxed);
  return result;
}

std::array<std::uint64_t,4> WorldContinuousChannel::nativeExcaliburAssetDrawsByView() const {
  std::array<std::uint64_t,4> result{};
  for (unsigned view=0;view<result.size();++view)
    result[view]=nativeExcaliburAssetDrawsByView_[view].load(std::memory_order_relaxed);
  return result;
}

unsigned WorldContinuousChannel::nativeBodyPalettes() const {
  return bodyMap_?load(bodyMap_,MNM_WB_PALETTE_COUNT/4):0;
}

BodyRasterAsset WorldContinuousChannel::bodyAsset(unsigned frame,unsigned palette,unsigned size) {
  const auto paletteCount=nativeBodyPalettes();
  require(frame<bodyFrameCount_ && palette<paletteCount && paletteCount<=MNM_WB_MAX_PALETTES,
          "Resident body asset ordinal");
  const auto* entry=bodyMap_+MNM_WB_FRAMES+frame*MNM_WB_FRAME_BYTES;
  const auto offset=word(entry,0);
  require(size>=40 && size<=MNM_WB_MAX_FRAME_BYTES && size==word(entry,1) &&
          offset>=MNM_WB_DATA && bodyCatalogUsed_>=size && offset<=bodyCatalogUsed_-size,"Resident body asset extent");
  const unsigned id=(palette<<MNM_WB_PALETTE_SHIFT)|frame;
  const auto found=bodyEntries_.find(id);
  if (found!=bodyEntries_.end()) return found->second;
  const auto* source=bodyMap_+offset;
  const auto* colours=bodyMap_+MNM_WB_PALETTES+palette*MNM_WB_PALETTE_BYTES;
  auto payload=std::make_shared<std::vector<std::uint8_t>>(source,source+size);
  payload->insert(payload->end(),colours,colours+MNM_WB_PALETTE_BYTES);
  const unsigned family=bodyFrameFamilies_[frame];
  const auto* familyEntry=bodyMap_+MNM_WB_FAMILIES+family*MNM_WB_FAMILY_BYTES;
  const BodyRasterAsset asset{payload,checksum(payload->data(),unsigned(payload->size())),
                              family,frame-word(familyEntry,0)};
  if (bodyEntries_.size()<1024) bodyEntries_.emplace(id,asset);
  return asset;
}

CanvasProducerStream WorldContinuousChannel::decode(const Block& block, bool optimized, unsigned recordHint) {
  TerrainSourceResolver resolver;
  TerrainDrawResolver draw;
  if (terrainMap_) resolver=[this](auto id,auto crc,auto size){return terrainSource(id,crc,size);};
  unsigned forwardTurn=0,forwardDraws=0;
  bool forwardReady=false;
  if (terrainDraws_ || terrainCells_) {
    draw=[&](const auto& context,auto id,auto sequence,TerrainPlacement placement) {
      if (terrainForward_ && forwardTurn==0) {
        forwardTurn=context.turn;
        if (forwardTurn && load(terrainDraws_,MNM_TD_TURN/4)==forwardTurn &&
            load(terrainForward_,MNM_TF_HOST_TURN/4)==forwardTurn &&
            load(terrainForward_,MNM_TF_GUEST_TURN/4)==forwardTurn) {
          const auto rows=word(terrainForward_,MNM_TF_HOST_ROWS/4);
          const auto bodies=word(terrainDraws_,MNM_TD_COUNT/4);
          if (bodies && bodies<=rows && rows<=MNM_TD_MAX_ROWS &&
              rows==word(terrainForward_,MNM_TF_GUEST_ROWS/4)) {
            forwardReady=true;
            for (unsigned ordinal=1;ordinal<=bodies;++ordinal) {
              const auto slot=word(terrainForward_+MNM_TF_GUEST_SLOTS,ordinal-1);
              if (!slot || slot>rows || word(terrainForward_+MNM_TF_HOST_ORDER,slot-1)!=ordinal) {
                forwardReady=false;
                break;
              }
            }
          }
        }
      }
      if (forwardReady && context.turn==forwardTurn) {
        const auto count=word(terrainDraws_,MNM_TD_COUNT/4);
        require(id && id<=count,"Forward terrain draw ordinal");
        const auto slot=word(terrainForward_+MNM_TF_GUEST_SLOTS,id-1);
        id=word(terrainForward_+MNM_TF_HOST_ORDER,slot-1);
        ++forwardDraws;
      }
      return terrainDraw(context,id,sequence,placement);
    };
  }
  BodyAssetResolver body;
  if (bodyMap_) body=[this](auto frame,auto palette,auto size){return bodyAsset(frame,palette,size);};
  TerrainOrderResolver order;
  if (terrainAssembled_) order=[this](auto turn,auto rank) {
    require(load(terrainDraws_,MNM_TD_TURN/4)==turn,"Stale native terrain run turn");
    const auto count=word(terrainDraws_,MNM_TD_COUNT/4);
    require(rank && rank<=count && count<=MNM_TD_MAX_ROWS,"Native terrain run rank");
    const auto id=word(terrainDraws_+MNM_TD_ORDER,rank-1);
    require(id && id<=count && word(terrainDraws_+MNM_TD_RANK,id-1)==rank,
            "Invalid native terrain rank permutation");
    return id;
  };
  auto result=optimized?decodeOwnedWorldSources(block.source,recordHint,resolver,draw,body,order)
                       :decodeCanvasProducers(block.source,false,resolver,draw,body,order);
  if (forwardDraws) {
    forwardedTerrainWorlds_.fetch_add(1,std::memory_order_relaxed);
    forwardedTerrainDraws_.fetch_add(forwardDraws,std::memory_order_relaxed);
  }
  if (result.nativeTerrainBypassedDraws) {
    bypassedTerrainDraws_.fetch_add(result.nativeTerrainBypassedDraws,std::memory_order_relaxed);
    shortTerrainPlacements_.fetch_add(result.nativeTerrainShortPlacements,std::memory_order_relaxed);
  }
  if (result.nativeTerrainRuns) {
    terrainRuns_.fetch_add(result.nativeTerrainRuns,std::memory_order_relaxed);
    terrainRunDraws_.fetch_add(result.nativeTerrainRunDraws,std::memory_order_relaxed);
  }
  if (result.nativeTerrainDirectDraws)
    directTerrainDraws_.fetch_add(result.nativeTerrainDirectDraws,std::memory_order_relaxed);
  if (result.nativeTerrainDirectDraws > result.nativeTerrainOneWayDraws)
    plannedTerrainWorlds_.fetch_add(1,std::memory_order_relaxed);
  if (result.nativeTerrainOneWayDraws)
    oneWayTerrainDraws_.fetch_add(result.nativeTerrainOneWayDraws,std::memory_order_relaxed);
  if (result.nativeTerrainBlueRefreshDraws)
    directTerrainBlueRefreshDraws_.fetch_add(result.nativeTerrainBlueRefreshDraws,std::memory_order_relaxed);
  if (result.nativeBodyAssetDraws) {
    nativeBodyAssetDraws_.fetch_add(result.nativeBodyAssetDraws,std::memory_order_relaxed);
    for (unsigned family=0;family<result.nativeBodyFamilyDraws.size();++family)
      if (result.nativeBodyFamilyDraws[family])
        nativeBodyFamilyDraws_[family].fetch_add(result.nativeBodyFamilyDraws[family],std::memory_order_relaxed);
  }
  for (unsigned sheet=0;sheet<result.nativeEffectAssetDraws.size();++sheet)
    for (unsigned route=0;route<result.nativeEffectAssetDraws[sheet].size();++route)
      if (const auto count=result.nativeEffectAssetDraws[sheet][route])
        nativeEffectAssetDraws_[sheet][route].fetch_add(count,std::memory_order_relaxed);
  for (unsigned view=0;view<result.nativeExcaliburAssetDrawsByView.size();++view)
    if (result.nativeExcaliburAssetDrawsByView[view])
      nativeExcaliburAssetDrawsByView_[view].fetch_add(result.nativeExcaliburAssetDrawsByView[view],std::memory_order_relaxed);
  return result;
}
WorldContinuousChannel::~WorldContinuousChannel() {
  if (bodyMap_ && bodyCatalog_.isOpen()) bodyCatalog_.unmap(bodyMap_);
  if (terrainMap_ && terrainCatalog_.isOpen()) terrainCatalog_.unmap(terrainMap_);
  if (replyWakeMode_)
    replyWake_.unmap(replyWakeMode_ - MNM_REPLY_WAKE_MODE);
  if (map_)
    file_.unmap(map_);
}
std::uint8_t *WorldContinuousChannel::slot(std::uint64_t g) const {
  require(g && g == expected_, "Continuous generation identity");
  return map_ + MNM_CONT_HEADER + ((g - 1) & 1) * MNM_CONT_SLOT_BYTES;
}
bool WorldContinuousChannel::cancelled() const { return load(map_, 10) != 0; }
bool WorldContinuousChannel::finished() const { return load(map_, 11) != 0; }
std::uint64_t WorldContinuousChannel::target() const { return wide(map_, 12); }
std::uint64_t WorldContinuousChannel::nonce() const { return wide(map_, 6); }
void WorldContinuousChannel::openReplyWake(const QString &path) {
  const QString directory = path + MNM_REPLY_WAKE_SUFFIX;
  if (!QDir().mkdir(directory))
    return;
  replyWake_.setFileName(QDir(directory).filePath(MNM_REPLY_WAKE_FILE));
  if (!replyWake_.open(QIODevice::ReadWrite | QIODevice::NewOnly | QIODevice::Unbuffered))
    return;
  std::uint8_t header[MNM_REPLY_WAKE_BYTES] = {};
  std::memcpy(header, MNM_REPLY_WAKE_MAGIC, 8);
  put(header, MNM_REPLY_WAKE_MODE / 4, MNM_REPLY_WAKE_BLOCK);
  if (replyWake_.write(reinterpret_cast<const char *>(header), sizeof(header)) == qint64(sizeof(header))) {
    if (auto *view = replyWake_.map(0, sizeof(header))) {
      replyWakeMode_ = view + MNM_REPLY_WAKE_MODE;
      replyWakeFd_ = replyWake_.handle();
      return;
    }
  }
  // Don't advertise an optional transport that couldn't be initialized.
  replyWake_.remove();
}

void WorldContinuousChannel::notifyReply() noexcept {
  if (replyWakeFd_ < 0 || replyWakeFailed_.load(std::memory_order_relaxed))
    return;
  const char notification = 1;
  ssize_t size;
  do {
    size = ::pwrite(replyWakeFd_, &notification, 1, MNM_REPLY_WAKE_BYTE);
  } while (size < 0 && errno == EINTR);
  if (size != 1) {
    replyWakeFailed_.store(true, std::memory_order_relaxed);
    // The published reply stays valid. A sleeping guest rechecks this mode
    // within one wait slice, then uses the original polling path.
    store(replyWakeMode_, 0, MNM_REPLY_WAKE_POLL);
  }
}
void WorldContinuousChannel::cancel() {
  store(map_, 10, 1);
  notifyReply();
}
bool WorldContinuousChannel::poll(Block &b) {
  validate();
  require(!cancelled(), "Continuous session cancelled");
  auto *s = slot(expected_);
  const auto state = load(s, 0);
  require(state <= (prefixes_ ? MNM_CONT_SOURCE_ACK : MNM_CONT_RETURNED), "Unknown continuous state");
  if (state != MNM_CONT_REQUEST)
    return false;
  require(load(map_, 9) == 1, "Missing original producer role");
  require(wide(s, 2) == expected_, "Stale continuous request");
  for (unsigned i : {1u, 9u})
    require(word(s, i) == 0, "Continuous slot reserved");
  for (unsigned i = 22; i < 32; ++i)
    require(word(s, i) == 0, "Continuous slot reserved");
  require(word(s,18)==0||word(s,18)==3,"Incomplete original pacer observation");
  require(word(s,18)!=0||(!word(s,16)&&!word(s,17)),"Unexpected original pacer timestamps");
  const unsigned n = word(s, 4), r = word(s, 5);
  require(n >= 64 && n <= MNM_CONT_SOURCE_BYTES && r >= 64 &&
              r <= MNM_CONT_REQUEST_BYTES && !word(s, 8) && !word(s, 10) &&
              !word(s, 11) && !word(s, 14) && !word(s, 15),
          "Continuous request extent or stale completion");
  unsigned expected = MNM_CONT_REQUEST;
  require(__atomic_compare_exchange_n(reinterpret_cast<unsigned *>(s),
                                      &expected, MNM_CONT_PROCESSING, false,
                                      __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE),
          "Continuous request lease changed");
  b = {expected_,
       {s + MNM_CONT_SLOT_HEADER, s + MNM_CONT_SLOT_HEADER + n},
       {s + requestAt, s + requestAt + r}};
  require(checksum(b.source.data(), b.source.size()) == word(s, 6) &&
              checksum(b.request.data(), b.request.size()) == word(s, 7),
          "Continuous owned source checksum");
  return true;
}
void WorldContinuousChannel::reply(std::uint64_t g,
                                   const std::vector<std::uint8_t> &bytes) {
  validate();
  require(!cancelled(), "Continuous session cancelled");
  auto *s = slot(g);
  require(load(s, 0) == MNM_CONT_PROCESSING && wide(s, 2) == g &&
              bytes.size() == (resident_ ? MNM_CONT_ACK_BYTES : MNM_CONT_REPLY_BYTES),
          "Continuous reply lease/extent");
  if (resident_)
    require((snapshot_ ? mnm_snapshot_ack_valid : mnm_ack_valid)(bytes.data(), unsigned(bytes.size()), s + requestAt,
                          unsigned(g), unsigned(g >> 32), unsigned(nonce_),
                          unsigned(nonce_ >> 32)), "Continuous acknowledgement identity");
  std::memcpy(s + replyAt, bytes.data(), bytes.size());
  put(s, 10, unsigned(bytes.size()));
  put(s, 11, checksum(bytes.data(), bytes.size()));
  store(s, 0, MNM_CONT_REPLY);
  notifyReply();
}
bool WorldContinuousChannel::returned(std::uint64_t g,
                                      std::vector<std::uint8_t> &bytes) {
  validate();
  require(!cancelled(), "Continuous session cancelled");
  auto *s = slot(g);
  if (load(s, 0) != MNM_CONT_RETURNED)
    return false;
  require(wide(s, 2) == g && word(s, 8) == word(s, 4) + 192 &&
              word(s, 8) <= MNM_CONT_SOURCE_BYTES,
          "Continuous actual return extent");
  bytes.assign(s + MNM_CONT_SLOT_HEADER, s + MNM_CONT_SLOT_HEADER + word(s, 8));
  return true;
}
void WorldContinuousChannel::release(std::uint64_t g) {
  validate();
  auto *s = slot(g);
  require(load(s, 0) == MNM_CONT_RETURNED && wide(s, 2) == g,
          "Continuous release lease");
  require(expected_ != std::numeric_limits<std::uint64_t>::max(),
          "Continuous generation exhausted");
  store(s, 0, MNM_CONT_FREE);
  ++expected_;
}
} // namespace mnm::legacy

void mnm::legacy::WorldContinuousChannel::validate() const {
  require(!std::memcmp(map_, prefixes_ && snapshot_ ? MNM_CONT_OWNED_PREFIX_MAGIC : prefixes_ ? MNM_CONT_PREFIX_MAGIC : snapshot_ ? MNM_CONT_SNAPSHOT_MAGIC : resident_ ? MNM_CONT_RESIDENT_MAGIC : MNM_CONT_MAGIC, 8) &&
              word(map_, 2) == (prefixes_ && snapshot_ ? MNM_CONT_OWNED_PREFIX_VERSION : prefixes_ ? MNM_CONT_PREFIX_VERSION : snapshot_ ? MNM_CONT_SNAPSHOT_VERSION : resident_ ? MNM_CONT_RESIDENT_VERSION : MNM_CONT_VERSION) &&
              word(map_, 3) == MNM_CONT_HEADER &&
              word(map_, 4) == MNM_CONT_BYTES && word(map_, 5) == (prefixes_ && snapshot_ ? MNM_CONT_OWNED_PREFIX_MODE : prefixes_ ? MNM_CONT_PREFIX_MODE : snapshot_ ? MNM_CONT_SNAPSHOT_MODE : resident_ ? MNM_CONT_RESIDENT_MODE : 0) &&
              nonce() == nonce_ && target() == target_ && load(map_, 8) == 1 &&
              load(map_, 9) <= 1 && load(map_, 10) <= 1 && load(map_, 11) <= 1,
          "Continuous immutable envelope changed");
  for (unsigned i = 14; i < 32; ++i)
    require(word(map_, i) == 0, "Continuous header reserved changed");
}

std::array<std::uint32_t, 10>
mnm::legacy::WorldContinuousChannel::ticks(std::uint64_t g) const {
  validate();
  auto *s = slot(g);
  require(load(s, 0) == MNM_CONT_RETURNED && wide(s, 2) == g,
          "Continuous timing lease");
  return {word(s,12),word(s,13),word(s,14),word(s,15),word(s,16),word(s,17),word(s,18),word(s,19),word(s,20),word(s,21)};
}

bool mnm::legacy::WorldContinuousChannel::returnRecords(
    std::uint64_t g, const std::vector<std::uint8_t> &prefix,
    std::array<std::uint8_t, 192> &records) {
  validate();
  require(!cancelled(), "Continuous session cancelled");
  auto *s = slot(g);
  if (load(s, 0) != MNM_CONT_RETURNED)
    return false;
  require(wide(s, 2) == g && word(s, 4) == prefix.size() &&
              word(s, 8) == prefix.size() + 192 &&
              word(s, 8) <= MNM_CONT_SOURCE_BYTES,
          "Continuous returned record extent");
  const auto *source = s + MNM_CONT_SLOT_HEADER;
  require(std::equal(prefix.begin(), prefix.end(), source),
          "Continuous original changed published source");
  std::copy(source + prefix.size(), source + prefix.size() + 192,
            records.begin());
  return true;
}

// Source chunks retain the current World generation. They never authorize a
// World import, framebuffer reply, original return or generation advance.
bool mnm::legacy::WorldContinuousChannel::pollSource(Block &b) {
  validate();require(!cancelled(), "Source chunk session cancelled");
  auto *s=slot(expected_);const auto state=load(s,0);
  require(state <= (prefixes_ ? MNM_CONT_SOURCE_ACK : MNM_CONT_RETURNED), "Unknown source chunk state");
  if(state!=MNM_CONT_SOURCE_REQUEST)return false;
  require(prefixes_ && load(map_,9)==1 && wide(s,2)==expected_ &&
          wide(s,22)==sourceExpected_ && sourceExpected_!=std::numeric_limits<std::uint64_t>::max(),
          "Source chunk identity/order");
  for(unsigned i=0;i<32;++i)
    if(i!=0 && i!=2 && i!=3 && i!=4 && i!=6 && i!=22 && i!=23)
      require(!word(s,i), "Source chunk reserved/completion field");
  const auto n=word(s,4);
  require(n>64 && n<=MNM_CONT_SOURCE_BYTES,"Source chunk extent");
  unsigned wanted=MNM_CONT_SOURCE_REQUEST;
  require(__atomic_compare_exchange_n(reinterpret_cast<unsigned*>(s),&wanted,
          MNM_CONT_SOURCE_PROCESSING,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE),"Source chunk lease changed");
  b={expected_,{s+MNM_CONT_SLOT_HEADER,s+MNM_CONT_SLOT_HEADER+n},{},sourceExpected_};
  require(checksum(b.source.data(),b.source.size())==word(s,6),"Source chunk checksum");
  return true;
}
void mnm::legacy::WorldContinuousChannel::acknowledgeSource(const Block &b) {
  validate();require(prefixes_ && !cancelled(),"Source chunk acknowledgement mode/cancellation");
  auto *s=slot(b.generation);
  require(load(s,0)==MNM_CONT_SOURCE_PROCESSING && wide(s,2)==b.generation &&
          wide(s,22)==sourceExpected_ && b.sourceOrdinal==sourceExpected_ && b.request.empty() && word(s,4)==b.source.size() &&
          checksum(b.source.data(),b.source.size())==word(s,6) &&
          std::equal(b.source.begin(),b.source.end(),s+MNM_CONT_SLOT_HEADER),"Source chunk acknowledgement identity/immutability");
  ++sourceExpected_;store(s,0,MNM_CONT_SOURCE_ACK);
}
