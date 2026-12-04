#include "../compat/legacy/world_continuous.hpp"
#include "../compat/legacy/world_rolling_session.hpp"
#include "../protocols/include/mnm/world_continuous_checksum.h"
#include "../protocols/include/mnm/world_terrain_draws_v1.h"
#include "../protocols/include/mnm/world_terrain_assets_v1.h"
#include "../reconstruction/rendering/blue_palette_refresh.hpp"
#include "../protocols/include/mnm/world_body_assets_v2.h"
#include "resource-fixtures.hpp"
#include "../protocols/include/mnm/canvas_producers_v3.h"
#include "../protocols/include/mnm/world_reply_wake_v1.h"
#include "../protocols/include/mnm/world_descriptor_capability_v1.h"
#include <QCryptographicHash>
#include <QDir>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <cassert>
#include <cstring>
#include <csignal>
#include <iostream>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
using namespace mnm::legacy;
namespace {
void put(unsigned char *p, unsigned n, unsigned v) {
  std::memcpy(p + n * 4, &v, 4);
}
unsigned fnv(const unsigned char *p, unsigned n) {
  return mnm_cont_crc32c_portable(p, n);
}
void state(unsigned char *p, unsigned v) {
  __atomic_store_n(reinterpret_cast<unsigned *>(p), v, __ATOMIC_RELEASE);
}
unsigned load(unsigned char *p) {
  return __atomic_load_n(reinterpret_cast<unsigned *>(p), __ATOMIC_ACQUIRE);
}
template <class F> void refuses(F f) {
  bool rejected = false;
  try {
    f();
  } catch (const std::exception &) {
    rejected = true;
  }
  assert(rejected);
}
void bodyCatalog(const QTemporaryDir& dir) {
  const auto root=dir.filePath("creature-assets");
  const auto game=root+"/game";
  assert(QDir().mkpath(game+"/Creatures"));
  assert(QDir().mkpath(game+"/Sprites"));
  const auto path=root+"/world";
  constexpr std::uint64_t nonce=0x7654321012345678;
  const auto sprite=resource_test::sprite(true);
  auto other=sprite;
  constexpr unsigned firstFrame=36+768;
  other[firstFrame+52]=3;
  const auto digest=[](const auto& image) {
    return QString::fromLatin1(QCryptographicHash::hash(
        QByteArrayView(reinterpret_cast<const char*>(image.data()),image.size()),
        QCryptographicHash::Sha256).toHex());
  };
  QJsonObject proof{{"excalibur_sprite_sha256",digest(sprite)},
                    {"asset_paths",QJsonObject{{"1","Creatures/Brownie.spr"},{"10","Creatures/RedCap.spr"},
                                               {"13","Creatures/Wraith.spr"},{"18","Creatures/Dragon.spr"},{"19","Creatures/faun.spr"}}},
                    {"sprites",QJsonObject{{"1",digest(sprite)},{"10",digest(other)},
                                            {"13",digest(sprite)},{"18",digest(sprite)},{"19",digest(sprite)}}}};
  const auto manifest=QJsonDocument(QJsonObject{{"live_terrain_handoff",QJsonObject{{"redcap_cache",proof}}}}).toJson();
  QFile file(root+"/manifest.json");
  assert(file.open(QIODevice::WriteOnly|QIODevice::NewOnly));
  assert(file.write(manifest)==manifest.size());
  file.close();
  resource_test::write(game.toStdString(),"Creatures/Brownie.spr",sprite);
  resource_test::write(game.toStdString(),"Creatures/RedCap.spr",other);
  resource_test::write(game.toStdString(),"Creatures/Wraith.spr",sprite);
  resource_test::write(game.toStdString(),"Creatures/faun.spr",other);
  resource_test::write(game.toStdString(),MNM_WB_EXCALIBUR_PATH,sprite);
  WorldContinuousChannel::create(path,nonce,0,true,true,true);
  WorldContinuousChannel native(path,false,false,game);
  QFile catalog(path+MNM_WB_SUFFIX);
  assert(catalog.open(QIODevice::ReadWrite|QIODevice::ExistingOnly));
  auto* map=catalog.map(0,MNM_WB_BYTES);
  assert(map && load(map+MNM_WB_READY)==1);
  assert(load(map+12)==std::uint32_t(nonce) && load(map+16)==std::uint32_t(nonce>>32));
  assert(native.nativeBodyFrames()==12);
  const auto family=[map](unsigned id) {return map+MNM_WB_FAMILIES+id*MNM_WB_FAMILY_BYTES;};
  assert(load(family(1))==0 && load(family(1)+4)==3);
  assert(load(family(10))==3 && load(family(10)+4)==3);
  assert(!load(family(18)+4) && !load(family(19)+4));
  const auto wraithFrame=load(family(13));
  assert(wraithFrame==6 && load(family(13)+4)==3);
  const auto attachmentFrame=load(family(MNM_WB_EXCALIBUR_SLOT));
  assert(attachmentFrame==9 && load(family(MNM_WB_EXCALIBUR_SLOT)+4)==3);

  constexpr unsigned frameSize=53;
  const auto* frame=map+load(map+MNM_WB_FRAMES);
  assert(std::equal(frame,frame+frameSize,sprite.begin()+36+768));
  auto* palette=map+MNM_WB_PALETTES;
  palette[0]=42;
  palette[3]=0xfc;
  palette[99]=172;
  std::vector<std::uint8_t> expected(frame,frame+frameSize);
  expected.insert(expected.end(),palette,palette+MNM_WB_PALETTE_BYTES);
  const auto crc=fnv(expected.data(),expected.size());
  assert(crc==(load(map+MNM_WB_FRAMES+8)^fnv(palette,MNM_WB_PALETTE_BYTES)));

  WorldContinuousChannel::Block block{1,std::vector<std::uint8_t>(64+5*96),{}};
  auto* header=block.source.data();
  std::memcpy(header,MNM_PRODUCER_V3_MAGIC,8);
  put(header,2,3);
  put(header,3,64);
  put(header,4,0x40209ca7);
  put(header,5,MNM_PRODUCER_V3_MAX_RECORDS);
  put(header,6,MNM_PRODUCER_V3_QUEUES);
  auto* begin=header+64;
  auto* quarter=begin+96;
  auto* between=quarter+96;
  auto* half=between+96;
  auto* threeQuarter=half+96;
  for (unsigned i=0;i<5;++i) {
    put(begin+i*96,0,96);
    put(begin+i*96,1,i+1);
  }
  put(begin,2,MNM_PRODUCER_QUEUE_ENTRY);
  put(begin,14,1);
  put(between,2,MNM_PRODUCER_CLIP);
  for (auto* draw : {quarter,half,threeQuarter}) {
    put(draw,2,MNM_PRODUCER_RASTER);
    put(draw,4,MNM_WB_REFERENCE|wraithFrame);
    put(draw,17,1);
    put(draw,19,frameSize);
    put(draw,20,MNM_WB_PALETTE_BYTES);
  }
  put(quarter,14,2);
  put(quarter,15,6);
  put(quarter,22,MNM_WB_QUARTER_CALL);
  put(half,14,1);
  put(half,15,4);
  put(half,22,MNM_WB_HALF_CALL);
  put(threeQuarter,4,MNM_WB_REFERENCE|3);
  put(threeQuarter,14,4);
  put(threeQuarter,15,5);
  put(threeQuarter,22,MNM_WB_THREE_QUARTER_CALL);

  refuses([&]{native.decode(block);}); // Producer has not published the palette.
  state(map+MNM_WB_PALETTE_COUNT,1);
  refuses([&]{decodeCanvasProducers(block.source,false);});
  const auto legacy=native.decode(block);
  block.generation=2;
  const auto owned=native.decode(block,true,5);
  assert(legacy.nativeBodyAssetDraws==3 && owned.nativeBodyAssetDraws==3);
  assert(native.nativeBodyAssetDraws()==6 && native.nativeBodyPalettes()==1);
  const auto drawsByFamily=native.nativeBodyFamilyDraws();
  assert(drawsByFamily[13]==4 && drawsByFamily[10]==2);
  assert(owned.operations[4].fields[1]==5 && owned.operations[4].bytes()[52]==3);
  assert(owned.operations[4].bytes()!=expected);
  assert(legacy.inlineRasterSourceBytes==0 && owned.inlineRasterSourceBytes==0);
  assert(legacy.operations[1].ownedPayload==owned.operations[3].ownedPayload);
  assert(owned.operations[1].bytes()==expected && owned.operations[1].nativeSourceCrc==crc);
  assert(owned.operations[1].fields[1]==2 && owned.operations[2].fields[2]==MNM_PRODUCER_CLIP &&
         owned.operations[3].fields[1]==4);
  assert(owned.operations[3].fields[4]==0 && owned.operations[3].fields[18]==expected.size());

  auto attachment=block;
  attachment.source.resize(64+2*96);
  auto* child=attachment.source.data()+64+96;
  put(child,4,MNM_WB_REFERENCE|attachmentFrame);
  put(child,8,31);
  put(child,9,62);
  put(child,14,0);
  put(child,15,1);
  put(child,22,MNM_WB_EXCALIBUR_CALL);
  const auto compact=native.decode(attachment,true,2);
  assert(compact.nativeExcaliburAssetDrawsByView[0]==1);
  for (unsigned view=1;view<4;++view) {
    put(child,4,MNM_WB_REFERENCE|attachmentFrame|(view<<MNM_WB_EXCALIBUR_VIEW_SHIFT));
    const auto rotated=native.decode(attachment,true,2);
    assert(rotated.nativeExcaliburAssetDrawsByView[view]==1);
    assert(rotated.operations[1].fields==compact.operations[1].fields);
    assert(rotated.operations[1].bytes()==compact.operations[1].bytes());
  }
  assert((native.nativeExcaliburAssetDrawsByView()==std::array<std::uint64_t,4>{1,1,1,1}));
  assert(!compact.nativeBodyAssetDraws && !compact.inlineRasterSourceBytes);
  assert(compact.operations[1].bytes()==expected && compact.operations[1].nativeSourceCrc==crc);
  put(child,4,MNM_WB_REFERENCE);
  refuses([&]{native.decode(attachment,true,2);}); // A body frame at the attachment call.
  put(child,4,MNM_WB_REFERENCE|attachmentFrame);
  const auto unloaded=root+"/attachment-missing";
  assert(QFile::remove(game+"/"+MNM_WB_EXCALIBUR_PATH));
  WorldContinuousChannel::create(unloaded,nonce,0,true,true);
  WorldContinuousChannel noAttachment(unloaded,false,false,game);
  assert(noAttachment.nativeBodyFrames()==9);
  refuses([&]{noAttachment.decode(attachment,true,2);});
  put(child,4,0);
  put(child,0,96+expected.size());
  put(child,18,expected.size());
  attachment.source.insert(attachment.source.end(),expected.begin(),expected.end());
  const auto compatibility=noAttachment.decode(attachment,true,2);
  assert(compatibility.operations[1].fields==compact.operations[1].fields);
  assert(compatibility.operations[1].bytes()==compact.operations[1].bytes());
  assert((compatibility.nativeExcaliburAssetDrawsByView==std::array<std::uint64_t,4>{}));
  assert(compatibility.inlineRasterSourceBytes==expected.size());
  const auto bodyArchive=root+"/capture.refs";
  refuses([&]{native.saveReferenceCapture(bodyArchive);});
  native.cancel();
  assert(native.saveReferenceCapture(bodyArchive)>MNM_WB_DATA);
  WorldContinuousChannel restoredBody({bodyArchive,nonce});
  const auto restoredStream=restoredBody.decode(block,true,5);
  assert(restoredStream.nativeBodyAssetDraws==3 &&
         restoredStream.operations[1].bytes()==expected &&
         restoredStream.operations[4].bytes()==owned.operations[4].bytes());


  CanvasProducer create{};
  create.fields[2]=MNM_PRODUCER_CREATE;
  create.fields[3]=7;
  create.fields[5]=create.fields[6]=64;
  CanvasProducer fill{};
  fill.fields[2]=MNM_PRODUCER_FILL;
  fill.fields[3]=7;
  fill.fields[12]=fill.fields[13]=64;
  fill.fields[14]=0x1234;
  const auto drawPixels=[&](CanvasProducer operation,unsigned view) {
    CanvasProducerReplay replay([](const auto&)->std::vector<std::uint8_t> {
      throw std::runtime_error("Unexpected attachment file source");
    });
    replay.apply(create);
    replay.apply(fill);
    auto& r=operation.fields;
    r[3]=7;
    r[5]=r[6]=r[7]=r[12]=r[13]=64;
    r[8]=view&1?44:12;
    r[9]=view&2?45:15;
    replay.apply(operation);
    return replay.read(7).pixels;
  };
  for (unsigned view=0;view<4;++view) {
    const auto picture=drawPixels(compact.operations[1],view);
    assert(picture==drawPixels(compatibility.operations[1],view));
    assert(std::count(picture.begin(),picture.end(),0xfc00)==1);
  }

  put(half,4,MNM_WB_REFERENCE|12);
  refuses([&]{native.decode(block,true,5);});
  put(half,4,MNM_WB_REFERENCE|(1u<<MNM_WB_PALETTE_SHIFT));
  refuses([&]{native.decode(block,true,4);});
  put(half,4,MNM_WB_REFERENCE);
  put(half,22,MNM_WB_QUARTER_CALL);
  refuses([&]{native.decode(block,true,4);});
  const std::vector<std::uint8_t> paletteBytes(palette,palette+MNM_WB_PALETTE_BYTES);
  assert(catalog.unmap(map));

  assert(QDir().mkpath(root+"/missing-game"));
  const auto missed=root+"/missing";
  WorldContinuousChannel::create(missed,nonce,0,true,true);
  WorldContinuousChannel noAssets(missed,false,false,root+"/missing-game");
  assert(!QFile::exists(missed+MNM_WB_SUFFIX) && !noAssets.nativeBodyPalettes());
  refuses([&]{noAssets.decode(block);});
  auto fallback=block;
  fallback.source.resize(64+2*96);
  auto* inlineDraw=fallback.source.data()+64+96;
  put(inlineDraw,0,96+expected.size());
  put(inlineDraw,4,0);
  put(inlineDraw,18,expected.size());
  fallback.source.insert(fallback.source.end(),expected.begin(),expected.end());
  const auto ordinary=noAssets.decode(fallback,true,2);
  assert(ordinary.operations[1].fields==owned.operations[1].fields);
  assert(ordinary.operations[1].bytes()==expected && ordinary.inlineRasterSourceBytes==expected.size());
  assert(!ordinary.nativeBodyAssetDraws);
  for (unsigned view=0;view<4;++view) {
    const auto picture=drawPixels(owned.operations[1],view);
    assert(picture==drawPixels(ordinary.operations[1],view));
    assert(std::any_of(picture.begin(),picture.end(),[](auto pixel){return pixel != 0x1234;}));
  }

  const auto verifyWraithMiss=[&](const QString& path) {
    WorldContinuousChannel::create(path,nonce,0,true,true);
    WorldContinuousChannel channel(path,false,false,game);
    assert(channel.nativeBodyFrames()==6);
    refuses([&]{channel.decode(block);});
    const auto draw=channel.decode(fallback,true,2);
    assert(!draw.nativeBodyFamilyDraws[13] && draw.operations[1].bytes()==expected);
  };
  resource_test::write(game.toStdString(),"Creatures/Wraith.spr",other);
  verifyWraithMiss(root+"/wraith-changed");
  assert(QFile::remove(game+"/Creatures/Wraith.spr"));
  verifyWraithMiss(root+"/wraith-missing");

  proof.insert("effect_sprites",QJsonObject{{"1",digest(sprite)},{"2",digest(sprite)},{"3",digest(sprite)}});
  const auto effectManifest=QJsonDocument(QJsonObject{{"live_terrain_handoff",QJsonObject{{"redcap_cache",proof}}}}).toJson();
  assert(file.open(QIODevice::WriteOnly|QIODevice::Truncate));
  assert(file.write(effectManifest)==effectManifest.size());
  file.close();
  const auto effectPath=[&game](unsigned sheet) {return game+QStringLiteral("/Sprites/effects%1.spr").arg(sheet);};
  for (unsigned sheet=1;sheet<=3;++sheet)
    resource_test::write(game.toStdString(),QStringLiteral("Sprites/effects%1.spr").arg(sheet).toStdString(),sprite);
  for (unsigned refusedSheet=0;refusedSheet<=3;++refusedSheet) {
    // Include both a changed file and absent files. The other sheets have
    // identical frame bytes so fallback cannot be inferred from content.
    if (refusedSheet==1) resource_test::write(game.toStdString(),"Sprites/effects1.spr",other);
    if (refusedSheet>=2) assert(QFile::remove(effectPath(refusedSheet)));
    const auto controlPath=root+QStringLiteral("/effect-control-%1").arg(refusedSheet);
    WorldContinuousChannel::create(controlPath,nonce,0,true,true);
    WorldContinuousChannel effects(controlPath,false,false,game);
    QFile catalog(controlPath+MNM_WB_SUFFIX);
    assert(catalog.open(QIODevice::ReadWrite|QIODevice::ExistingOnly));
    auto* effectMap=catalog.map(0,MNM_WB_BYTES);
    assert(effectMap);
    std::copy(paletteBytes.begin(),paletteBytes.end(),effectMap+MNM_WB_PALETTES);
    state(effectMap+MNM_WB_PALETTE_COUNT,1);

    struct Route {unsigned caller,blend,backend;};
    const Route routes[]={{MNM_WB_EFFECT_COPY_CALL,0,1},{MNM_WB_EFFECT_THREE_QUARTER_CALL,4,5},
                          {MNM_WB_EFFECT_HALF_CALL,1,4},{MNM_WB_EFFECT_QUARTER_CALL,2,6}};
    auto compact=block;
    compact.source.resize(64+96);
    auto inlineBlock=compact;
    unsigned records=1;
    const auto appendRaster=[&](const Route& route,unsigned id) {
      ++records;
      std::array<std::uint8_t,96> wire{};
      put(wire.data(),0,96);
      put(wire.data(),1,records);
      put(wire.data(),2,MNM_PRODUCER_RASTER);
      put(wire.data(),4,id);
      put(wire.data(),14,route.blend);
      put(wire.data(),15,route.backend);
      put(wire.data(),17,1);
      put(wire.data(),19,frameSize);
      put(wire.data(),20,MNM_WB_PALETTE_BYTES);
      put(wire.data(),22,route.caller);
      const auto appendInline=[&](auto& output) {
        output.insert(output.end(),wire.begin(),wire.end());
        auto* header=output.data()+output.size()-96;
        put(header,0,96+expected.size());
        put(header,4,0);
        put(header,18,expected.size());
        output.insert(output.end(),expected.begin(),expected.end());
      };
      if (id) compact.source.insert(compact.source.end(),wire.begin(),wire.end());
      else appendInline(compact.source);
      appendInline(inlineBlock.source);
    };
    decltype(CanvasProducerStream::nativeEffectAssetDraws) expectedRoutes{};
    for (unsigned sheet=1;sheet<=3;++sheet) {
      const auto slot=MNM_WB_EFFECT_FIRST+sheet-1;
      auto* entry=effectMap+MNM_WB_FAMILIES+slot*MNM_WB_FAMILY_BYTES;
      assert(load(entry+4)==(sheet==refusedSheet?0u:3u));
      const auto id=sheet==refusedSheet?0:MNM_WB_REFERENCE|load(entry);
      for (unsigned route=0;route<MNM_WB_EFFECT_ROUTES;++route) {
        if (sheet==2 && route!=2) continue;
        auto draw=routes[route];
        if (sheet==2) draw.caller=MNM_WB_HALF_CALL;
        appendRaster(draw,id);
        expectedRoutes[sheet-1][route]=bool(id);
      }
    }
    const auto decoded=effects.decode(compact,true,records);
    const auto inlineDecoded=effects.decode(inlineBlock,true,records);
    assert(decoded.nativeEffectAssetDraws==expectedRoutes && effects.nativeEffectAssetDraws()==expectedRoutes);
    assert(decoded.nativeBodyAssetDraws==0 && inlineDecoded.nativeEffectAssetDraws[0][0]==0);
    assert(decoded.operations.size()==records && decoded.inlineRasterSourceBytes==
           (refusedSheet ? (refusedSheet==2?1:4)*expected.size() : 0));
    const auto orderedPixels=[&](const auto& commands) {
      CanvasProducerReplay replay([](const auto&)->std::vector<std::uint8_t> {
        throw std::runtime_error("Unexpected effect file source");
      });
      replay.apply(create);
      replay.apply(fill);
      for (auto operation=commands.begin()+1;operation!=commands.end();++operation) {
        auto draw=*operation;
        auto& r=draw.fields;
        r[3]=7;
        r[5]=r[6]=r[7]=r[12]=r[13]=64;
        r[8]=12;
        r[9]=15;
        replay.apply(draw);
      }
      return replay.read(7).pixels;
    };
    assert(orderedPixels(decoded.operations)==orderedPixels(inlineDecoded.operations));
    for (unsigned i=1;i<records;++i) {
      const auto& asset=decoded.operations[i];
      const auto& original=inlineDecoded.operations[i];
      assert(asset.fields==original.fields && asset.bytes()==original.bytes());
      const auto picture=drawPixels(asset,0);
      assert(picture==drawPixels(original,0));
      assert(std::any_of(picture.begin(),picture.end(),[](auto pixel){return pixel!=0x1234;}));
    }

    if (!refusedSheet) {
      auto* draw=compact.source.data()+64+96;
      const auto effects2=load(effectMap+MNM_WB_FAMILIES+(MNM_WB_EFFECT_FIRST+1)*MNM_WB_FAMILY_BYTES);
      put(draw,4,MNM_WB_REFERENCE|effects2);
      refuses([&]{effects.decode(compact,true,records);}); // Effects2 at the wrapper copy site.
      const auto effects1=load(effectMap+MNM_WB_FAMILIES+MNM_WB_EFFECT_FIRST*MNM_WB_FAMILY_BYTES);
      put(draw,4,MNM_WB_REFERENCE|effects1);
      put(draw,15,2);
      refuses([&]{effects.decode(compact,true,records);});
      put(draw,15,4);
      put(draw,14,1);
      put(draw,22,MNM_WB_HALF_CALL);
      refuses([&]{effects.decode(compact,true,records);}); // Effects1 at the Effects2 site.
    }
    assert(catalog.unmap(effectMap));
    if (refusedSheet)
      resource_test::write(game.toStdString(),QStringLiteral("Sprites/effects%1.spr").arg(refusedSheet).toStdString(),sprite);
  }
}
void terrainCatalog(const QTemporaryDir& dir) {
  const auto root=dir.filePath("terrain-catalog");
  assert(QDir().mkpath(root+"/terrain-handoff"));
  QFile catalog(root+"/terrain-handoff/" MNM_TS_FILE);
  assert(catalog.open(QIODevice::ReadWrite|QIODevice::NewOnly));
  assert(catalog.resize(MNM_TS_BYTES));
  auto* map=catalog.map(0,MNM_TS_BYTES);
  assert(map);
  std::memcpy(map,MNM_TS_MAGIC,8);
  put(map,2,MNM_TS_BYTES);
  put(map,MNM_TS_USED/4,MNM_TS_DATA);

  const auto path=root+"/world";
  constexpr std::uint64_t nonce=0x7654321012345678;
  WorldContinuousChannel::create(path,nonce,0);
  WorldContinuousChannel native(path);
  assert(load(map+MNM_TS_READY)==1);
  assert(load(map+MNM_TS_NONCE)==std::uint32_t(nonce) &&
         load(map+MNM_TS_NONCE+4)==std::uint32_t(nonce>>32));
  constexpr unsigned frame=40,payloadSize=frame+MNM_TS_PALETTE;
  auto* entry=map+MNM_TS_DATA;
  auto* payload=entry+MNM_TS_ENTRY;
  put(payload,0,frame);
  payload[frame]=42;
  const auto crc=fnv(payload,payloadSize);
  put(entry,0,frame);
  put(entry,1,crc);
  put(entry,MNM_TS_PREPARED_ROWS/4,1);
  put(payload+payloadSize,0,0);
  put(payload+payloadSize,1,5u<<16);

  WorldContinuousChannel::Block block{1,std::vector<std::uint8_t>(64+3*96),{}};
  auto* header=block.source.data();
  std::memcpy(header,MNM_PRODUCER_V3_MAGIC,8);
  put(header,2,3);
  put(header,3,64);
  put(header,4,0x40209ca7);
  put(header,5,MNM_PRODUCER_V3_MAX_RECORDS);
  put(header,6,MNM_PRODUCER_V3_QUEUES);
  auto* begin=header+64;
  auto* definition=begin+96;
  auto* raster=definition+96;
  for (unsigned i=0;i<3;++i) {
    put(begin+i*96,0,96);
    put(begin+i*96,1,i+1);
  }
  put(begin,2,MNM_PRODUCER_QUEUE_ENTRY);
  put(begin,14,1);
  put(definition,2,MNM_PRODUCER_PAYLOAD_SOURCE);
  put(definition,8,MNM_TS_DATA);
  put(definition,9,crc);
  put(definition,14,MNM_PRODUCER_RASTER);
  put(definition,16,MNM_TS_REFERENCE);
  put(definition,17,1);
  put(definition,19,frame);
  put(definition,20,MNM_TS_PALETTE);
  put(raster,2,MNM_PRODUCER_RASTER);
  put(raster,4,2);
  put(raster,15,2);
  put(raster,17,1);
  put(raster,19,frame);
  put(raster,20,MNM_TS_PALETTE);

  refuses([&]{native.decode(block);});
  state(map+MNM_TS_USED,MNM_TS_DATA+MNM_TS_ENTRY+payloadSize+MNM_TS_RUN_BYTES);
  refuses([&]{decodeCanvasProducers(block.source,false);});
  put(definition,9,crc^1);
  refuses([&]{native.decode(block);});
  put(definition,9,crc);
  const auto first=native.decode(block);
  const auto second=native.decode(block,true,3);
  assert(first.nativeTerrainDraws==1 && first.nativeTerrainDefinitions==1 &&
         first.inlineRasterSourceBytes==0 && second.nativeTerrainDraws==1);
  assert(first.operations.back().ownedPayload->size()==payloadSize &&
         first.operations.back().bytes()[frame]==42 &&
         first.operations.back().ownedPayload==second.operations.back().ownedPayload &&
         second.operations.back().sourceSequence==2);
  assert(native.terrainCacheEntries()==1 && native.terrainCacheHits()==1);
  put(definition,8,MNM_TS_DATA+1);
  refuses([&]{native.decode(block);});
  assert(catalog.unmap(map));
}

void refreshedTerrainPalette() {
  using namespace mnm::reconstruction;
  const std::array colours{std::array{166,202,240},std::array{168,128,103},
                           std::array{51,123,5}};
  std::array<std::uint16_t,3> observed{};
  const double intensity=double(paletteDarkPower(40,2.2));
  const double saturation=double(paletteDarkPower(60,2.2));
  writeRefreshedBluePalette(127,2.2,intensity,saturation,{-0.1,0.1,0.6},true,false,true,
      [&](unsigned i,unsigned c) {return i<colours.size()?colours[i][c]:0;},
      [&](unsigned table,unsigned i,std::uint16_t word) {
        if (table==4 && i<observed.size()) observed[i]=word;
      });
  assert((observed==std::array<std::uint16_t,3>{2179,2114,33}));
}

void oneWayTerrain(const QTemporaryDir& dir) {
  const auto root=dir.filePath("cells");
  assert(QDir().mkpath(root+"/terrain-handoff"));
  QFile catalog(root+"/terrain-handoff/" MNM_TS_FILE);
  assert(catalog.open(QIODevice::ReadWrite|QIODevice::NewOnly) && catalog.resize(MNM_TA_BYTES));
  auto* map=catalog.map(0,MNM_TA_BYTES);
  assert(map);
  std::memcpy(map,MNM_TS_MAGIC,8);
  std::memcpy(map+MNM_TS_BYTES,MNM_TA_MAGIC,8);
  put(map,2,MNM_TA_BYTES);
  put(map,MNM_TS_USED/4,MNM_TS_DATA);
  const auto path=root+"/world";
  WorldContinuousChannel::create(path,109,0,true,true,true);
  WorldContinuousChannel native(path);
  assert(load(map+MNM_TS_READY)==1);

  constexpr unsigned frameSize=40,payloadSize=frameSize+MNM_TS_PALETTE;
  auto* entry=map+MNM_TS_DATA;
  auto* payload=entry+MNM_TS_ENTRY;
  put(payload,0,frameSize);
  payload[frameSize]=42;
  const auto crc=fnv(payload,payloadSize);
  put(entry,0,frameSize);
  put(entry,1,crc);
  put(entry,2,4);
  put(entry,3,0x2fffdu);
  state(map+MNM_TS_USED,MNM_TS_DATA+MNM_TS_ENTRY+payloadSize);

  WorldContinuousChannel::Block block{1,std::vector<std::uint8_t>(
      64+96+MNM_TA_CONTEXT_BYTES+MNM_TA_PLACEMENT_BYTES+96+MNM_TA_PLACEMENT_BYTES),{}};
  auto* header=block.source.data();
  std::memcpy(header,MNM_PRODUCER_V3_MAGIC,8);
  put(header,2,3);
  put(header,3,64);
  put(header,4,0x40209ca7);
  put(header,5,MNM_PRODUCER_V3_MAX_RECORDS);
  put(header,6,MNM_PRODUCER_V3_QUEUES);
  auto* begin=header+64;
  put(begin,0,96); put(begin,1,1); put(begin,2,MNM_PRODUCER_QUEUE_ENTRY); put(begin,14,1);
  auto* context=begin+96;
  constexpr unsigned grid=8|(6<<8)|(3<<16);
  const unsigned ctx[]={MNM_TA_CONTEXT_BYTES,0,MNM_TA_CONTEXT,grid,9,800,600,800,
                        0,0,800,600,100,50,7|(5<<8)};
  for (unsigned i=0;i<std::size(ctx);++i) put(context,i,ctx[i]);
  auto* first=context+MNM_TA_CONTEXT_BYTES;
  auto* mixed=first+MNM_TA_PLACEMENT_BYTES;
  auto* last=mixed+96;
  put(first,0,MNM_TA_PLACEMENT_BYTES); put(first,1,2); put(first,2,MNM_TA_PLACEMENT);
  put(first,3,MNM_TS_DATA); put(first,4,8*6); // Wrap both axes and subtract one layer.
  put(mixed,0,96); put(mixed,1,3); put(mixed,2,MNM_PRODUCER_FILL);
  put(last,0,MNM_TA_PLACEMENT_BYTES); put(last,1,4); put(last,2,MNM_TA_PLACEMENT);
  put(last,3,MNM_TS_DATA); put(last,4,7+8*5);
  for (bool owned:{false,true}) {
    const auto stream=native.decode(block,owned,4);
    assert(stream.operations.size()==4 && stream.nativeTerrainOneWayDraws==2 &&
           stream.nativeTerrainDirectBytes==MNM_TA_CONTEXT_BYTES+2*MNM_TA_PLACEMENT_BYTES);
    const auto& draw=stream.operations[1];
    assert(draw.fields[8]==100 && draw.fields[9]==66 && draw.fields[15]==2 &&
           draw.fields[16]==0xfffffffdu && draw.nativeSourceCrc==crc);
    assert(stream.operations[2].fields[2]==MNM_PRODUCER_FILL &&
           stream.operations[3].fields[8]==100 && stream.operations[3].fields[9]==50);
  }
  assert(native.oneWayTerrainDraws()==4);
  refuses([&]{decodeCanvasProducers(block.source,false);});
  put(last,4,8*6*3);
  refuses([&]{native.decode(block);});
  put(last,4,7+8*5);
  put(context,14,8|(5<<8));
  refuses([&]{native.decode(block);});
  put(context,14,7|(5<<8));
  put(last,2,MNM_TA_BYPASSED_PLACEMENT);
  const auto terrainArchive=root+"/capture.refs";
  native.cancel();
  assert(native.saveReferenceCapture(terrainArchive)>MNM_TS_DATA);
  refuses([&]{WorldContinuousChannel wrongNonce({terrainArchive,110});});
  WorldContinuousChannel restoredTerrain({terrainArchive,109});
  const auto restored=restoredTerrain.decode(block,true,4);
  assert(restored.nativeTerrainOneWayDraws==2 && restored.nativeTerrainBypassedDraws==1 &&
         restored.operations.back().nativeSourceCrc==crc);
  QFile damaged(terrainArchive);
  assert(damaged.open(QIODevice::ReadWrite) && damaged.seek(damaged.size()-1));
  assert(damaged.write("C",1)==1 && damaged.flush());
  damaged.close();
  refuses([&]{WorldContinuousChannel wrongChecksum({terrainArchive,109});});
}

// Render equivalent source streams into separate resident OpenGL surfaces.
void compareTerrainGpu(const QString& root,const CanvasProducerStream& oldStream,
                       const CanvasProducerStream& shortStream) {
  const auto store=resource_test::store(root.toStdString());
  mnm::render::GlBlitter renderer;
  const auto driver=renderer.driver();
  assert(driver.renderer.find("Apple M1")!=std::string::npos);
  const auto compose=[&](const CanvasProducerStream& decoded) {
    const auto& a=decoded.operations[1];
    const auto& b=decoded.operations[3];
    CanvasProducer base{};
    base.fields[3]=a.fields[3];
    base.fields[5]=a.fields[5];
    base.fields[6]=a.fields[6];
    base.fields[7]=a.fields[7];
    auto create=base; create.fields[2]=MNM_PRODUCER_CREATE;
    auto fill=base; fill.fields[2]=MNM_PRODUCER_FILL;
    fill.fields[12]=base.fields[5]; fill.fields[13]=base.fields[6]; fill.fields[14]=0x1234;
    auto entry=base; entry.fields[2]=MNM_PRODUCER_QUEUE_ENTRY; entry.fields[14]=1;
    auto done=entry; done.fields[2]=MNM_PRODUCER_CHECKPOINT; done.fields[15]=4;
    auto returned=entry; returned.fields[2]=MNM_PRODUCER_QUEUE_RETURN;
    auto overlap=b;
    overlap.fields[8]=a.fields[8]; overlap.fields[9]=a.fields[9];
    // An interleaved draw replaces the first terrain pixel with another colour.
    overlap.payload.assign(b.bytes().begin(),b.bytes().end());
    overlap.ownedPayload.reset();
    overlap.nativeSourceCrc.reset();
    overlap.payload[b.fields[19]+2]=0xe0;
    overlap.payload[b.fields[19]+3]=0x07;
    CanvasProducerStream world;
    world.version=3;
    world.operations={create,fill,entry,a,overlap,b,done,returned};
    for (unsigned i=0;i<world.operations.size();++i) world.operations[i].fields[1]=i+1;
    WorldRollingSession session(renderer,store,false,true);
    assert(session.consumeResident(1,world).valid());
    auto worldPixels=session.diagnosticReadResident(renderer);
    // The HUD overlays the second terrain pixel after the World has returned.
    auto hud=base; hud.fields[2]=MNM_PRODUCER_FILL;
    hud.fields[10]=b.fields[8]; hud.fields[11]=b.fields[9]+1;
    hud.fields[12]=hud.fields[10]+1; hud.fields[13]=hud.fields[11]+1; hud.fields[14]=0x1111;
    CanvasProducerStream ui;
    ui.version=3; ui.operations={hud};
    session.consumeSource(ui);
    auto composed=session.diagnosticReadResident(renderer);
    const auto offsetA=(a.fields[9]+1)*worldPixels.width+a.fields[8];
    const auto offsetB=(b.fields[9]+1)*worldPixels.width+b.fields[8];
    assert(worldPixels.pixels.at(offsetA)==0x07e0 && worldPixels.pixels.at(offsetB)==0xf800);
    assert(composed.pixels.at(offsetA)==0x07e0 && composed.pixels.at(offsetB)==0x1111);
    return std::pair{std::move(worldPixels.pixels),std::move(composed.pixels)};
  };
  const auto original=compose(oldStream);
  const auto bypass=compose(shortStream);
  assert(original==bypass);
  std::cout<<driver.renderer<<": "<<original.first.size()<<" World and "
           <<original.second.size()<<" post-HUD pixels match\n";
}

void directTerrain(const QTemporaryDir& dir, bool planReferences, bool assembled=false,
                   bool gpu=false,bool ready=false) {
  const auto root=dir.filePath(ready?"ready-terrain":assembled?"assembled-terrain":planReferences?"terrain-plan-references":"direct-terrain");
  assert(QDir().mkpath(root+"/terrain-handoff"));
  QFile catalog(root+"/terrain-handoff/" MNM_TS_FILE);
  assert(catalog.open(QIODevice::ReadWrite|QIODevice::NewOnly));
  const unsigned extent=ready?MNM_TA_PLAN_BYTES:assembled?MNM_TD_ASSEMBLED_BYTES:planReferences?MNM_TD_PLAN_BYTES:MNM_TD_BYTES;
  assert(catalog.resize(extent));
  auto* map=catalog.map(0,extent);
  assert(map);
  std::memcpy(map,MNM_TS_MAGIC,8);
  put(map,2,extent);
  put(map,MNM_TS_USED/4,MNM_TS_DATA);
  auto* draws=map+(ready?MNM_TA_PLAN_OFFSET:MNM_TD_OFFSET);
  std::memcpy(draws,ready?MNM_TA_PLAN_MAGIC:assembled?MNM_TD_ASSEMBLED_MAGIC:
              planReferences?MNM_TD_PLAN_MAGIC:MNM_TD_MAGIC,8);
  if (ready) std::memcpy(map+MNM_TS_BYTES,MNM_TA_MAGIC,8);
  const auto path=root+"/world";
  WorldContinuousChannel::create(path,107,0);
  WorldContinuousChannel native(path);
  assert(load(map+MNM_TS_READY)==1);

  const unsigned frame=assembled?53:40,payloadSize=frame+MNM_TS_PALETTE;
  auto* entry=map+MNM_TS_DATA;
  auto* payload=entry+MNM_TS_ENTRY;
  put(payload,0,frame);
  payload[frame]=planReferences || assembled?0:42;
  if (assembled) {
    const auto sprite=resource_test::sprite(true);
    constexpr unsigned base=36+768;
    std::copy_n(sprite.data()+base,frame,payload);
    payload[frame+3]=0xf8;
    if (gpu) resource_test::write(root.toStdString(),"terrain.spr",sprite);
  }
  const auto crc=fnv(payload,payloadSize);
  put(entry,0,frame);
  put(entry,1,crc);
  put(entry,2,4);
  put(entry,3,planReferences?MNM_TD_BLACK_STYLE:0x2fffdu);
  state(map+MNM_TS_USED,MNM_TS_DATA+MNM_TS_ENTRY+payloadSize);
  put(draws,MNM_TD_COUNT/4,2);
  for (unsigned i=0;i<2;++i) {
    auto* row=draws+MNM_TD_ROWS+i*((planReferences||assembled)?MNM_TD_PLAN_ROW_BYTES:MNM_TD_ROW_BYTES);
    put(row,0,MNM_TS_DATA);
    put(row,1,100+i*(ready?32:7));
    put(row,2,50+i*(ready?16:9));
    if (planReferences || assembled) {
      put(row,MNM_TD_PLAN_FRAME/4,4);
      put(row,MNM_TD_PLAN_STYLE/4,planReferences?MNM_TD_BLACK_SHADE:0xfffdu);
    }
    if (assembled) {
      put(draws+MNM_TD_ORDER,i,2-i);
      put(draws+MNM_TD_RANK,i,2-i);
    }
  }
  state(draws+MNM_TD_TURN,13);

  WorldContinuousChannel::Block block{1,std::vector<std::uint8_t>(
      64+96+MNM_TD_CONTEXT_BYTES+MNM_TD_PLACEMENT_BYTES+96+MNM_TD_PLACEMENT_BYTES),{}};
  auto* header=block.source.data();
  std::memcpy(header,MNM_PRODUCER_V3_MAGIC,8);
  put(header,2,3);
  put(header,3,64);
  put(header,4,0x40209ca7);
  put(header,5,MNM_PRODUCER_V3_MAX_RECORDS);
  put(header,6,MNM_PRODUCER_V3_QUEUES);
  auto* begin=header+64;
  put(begin,0,96); put(begin,1,1); put(begin,2,MNM_PRODUCER_QUEUE_ENTRY); put(begin,14,1);
  auto* context=begin+96;
  const unsigned ctx[]={MNM_TD_CONTEXT_BYTES,0,MNM_TD_CONTEXT,13,9,800,600,800,0,0,800,600,4,~0u};
  for (unsigned i=0;i<std::size(ctx);++i) put(context,i,ctx[i]);
  auto* first=context+MNM_TD_CONTEXT_BYTES;
  auto* other=first+MNM_TD_PLACEMENT_BYTES;
  auto* last=other+96;
  put(first,0,MNM_TD_PLACEMENT_BYTES); put(first,1,2); put(first,2,MNM_TD_PLACEMENT); put(first,3,2);
  put(other,0,96); put(other,1,3); put(other,2,MNM_PRODUCER_FILL);
  put(last,0,MNM_TD_PLACEMENT_BYTES); put(last,1,4); put(last,2,MNM_TD_PLACEMENT); put(last,3,1);

  const auto regular=native.decode(block);
  const auto optimized=native.decode(block,true,4);
  for (const auto* stream:{&regular,&optimized}) {
    assert(stream->nativeTerrainDraws==2 && stream->nativeTerrainDirectDraws==2 &&
           stream->nativeTerrainDirectBytes==MNM_TD_CONTEXT_BYTES+2*MNM_TD_PLACEMENT_BYTES &&
           stream->nativeTerrainDefinitions==0 && stream->operations.size()==4);
    const auto& a=stream->operations[1];
    const auto& b=stream->operations[3];
    assert(a.fields[1]==2 && a.fields[3]==9 && a.fields[8]==(ready?136u:111u) &&
           a.fields[9]==(ready?65u:58u) &&
           a.fields[12]==800 && a.fields[15]==(planReferences?0u:2u) &&
           a.fields[16]==(planReferences?0u:static_cast<unsigned>(-3)) &&
           a.fields[22]==(planReferences?0x5003b9u:0x5003c9u) && a.nativeSourceCrc==crc &&
           a.ownedPayload==b.ownedPayload && b.fields[8]==104 && b.fields[9]==49 &&
           b.fields[1]==4 && stream->operations[2].fields[2]==MNM_PRODUCER_FILL);
  }
  if (assembled) {
    std::vector<std::uint8_t> wire(header,first);
    const auto runOffset=wire.size();
    wire.resize(runOffset+MNM_TD_RUN_BYTES+96);
    auto* run=wire.data()+runOffset;
    put(run,0,MNM_TD_RUN_BYTES); put(run,1,2); put(run,2,MNM_TD_RUN);
    put(run,3,1); put(run,4,2);
    std::memcpy(run+MNM_TD_RUN_BYTES,other,96);
    put(run+MNM_TD_RUN_BYTES,1,4);
    const auto expanded=native.decode({1,wire,{}},true,4);
    assert(expanded.nativeTerrainRuns==1 && expanded.nativeTerrainRunDraws==2 &&
           expanded.nativeTerrainDirectBytes==MNM_TD_CONTEXT_BYTES+MNM_TD_RUN_BYTES &&
           expanded.operations.size()==4 && expanded.operations[1].fields==regular.operations[1].fields &&
           expanded.operations[2].fields[1]==3 && expanded.operations[2].fields[8]==104 &&
           expanded.operations[3].fields[1]==4 && expanded.operations[3].fields[2]==MNM_PRODUCER_FILL);
    put(run,2,MNM_TD_SHORT_RUN);
    const auto directRun=native.decode({1,wire,{}},true,4);
    assert(directRun.nativeTerrainBypassedDraws==2 && !directRun.nativeTerrainShortPlacements &&
           directRun.operations.size()==expanded.operations.size());
    for (std::size_t i=0;i<expanded.operations.size();++i)
      assert(directRun.operations[i].fields==expanded.operations[i].fields &&
             directRun.operations[i].nativeSourceCrc==expanded.operations[i].nativeSourceCrc);
    put(run,2,MNM_TD_RUN);

    std::vector<std::uint8_t> shortWire(header,first);
    const auto placementOffset=shortWire.size();
    shortWire.resize(placementOffset+2*MNM_TD_SHORT_BYTES+96);
    auto* compact=shortWire.data()+placementOffset;
    put(compact,0,MNM_TD_SHORT_BYTES); put(compact,1,2); put(compact,2,MNM_TD_SHORT_TAG|2);
    std::memcpy(compact+MNM_TD_SHORT_BYTES,other,96);
    auto* compactLast=compact+MNM_TD_SHORT_BYTES+96;
    put(compactLast,0,MNM_TD_SHORT_BYTES); put(compactLast,1,4); put(compactLast,2,MNM_TD_SHORT_TAG|1);
    const auto compacted=native.decode({1,shortWire,{}},true,4);
    assert(compacted.nativeTerrainBypassedDraws==2 && compacted.nativeTerrainShortPlacements==2 &&
           compacted.nativeTerrainDirectBytes==MNM_TD_CONTEXT_BYTES+2*MNM_TD_SHORT_BYTES);
    for (std::size_t i=0;i<regular.operations.size();++i)
      assert(compacted.operations[i].fields==regular.operations[i].fields &&
             compacted.operations[i].nativeSourceCrc==regular.operations[i].nativeSourceCrc);
    if (ready) {
      const auto cellContext=std::array<unsigned,15>{MNM_TA_CONTEXT_BYTES,0,MNM_TA_CONTEXT,
           8|(6<<8)|(3<<16),9,800,600,800,0,0,800,600,104,49,0};
      const auto cellPlacement=std::array<unsigned,5>{MNM_TA_PLACEMENT_BYTES,4,MNM_TA_PLACEMENT,MNM_TS_DATA,0};
      const auto at=placementOffset+MNM_TD_SHORT_BYTES+96;
      auto mixed=shortWire;
      mixed.resize(at+MNM_TA_CONTEXT_BYTES+MNM_TA_PLACEMENT_BYTES);
      for (unsigned i=0;i<cellContext.size();++i) put(mixed.data()+at,i,cellContext[i]);
      for (unsigned i=0;i<cellPlacement.size();++i) put(mixed.data()+at+MNM_TA_CONTEXT_BYTES,i,cellPlacement[i]);
      const auto decoded=native.decode({1,mixed,{}},true,4);
      assert(decoded.nativeTerrainBypassedDraws==1 && decoded.nativeTerrainOneWayDraws==1);
      for (std::size_t i=0;i<regular.operations.size();++i)
        assert(decoded.operations[i].fields==regular.operations[i].fields &&
               decoded.operations[i].nativeSourceCrc==regular.operations[i].nativeSourceCrc);
      std::vector<std::uint8_t> cells(header,context);
      const auto cellAt=cells.size();
      cells.resize(cellAt+MNM_TA_CONTEXT_BYTES+2*MNM_TA_PLACEMENT_BYTES+96);
      auto* cellStart=cells.data()+cellAt;
      std::memcpy(cellStart,mixed.data()+at,MNM_TA_CONTEXT_BYTES+MNM_TA_PLACEMENT_BYTES);
      auto* cellFirst=cellStart+MNM_TA_CONTEXT_BYTES;
      put(cellFirst,1,2);
      put(cellFirst,4,1);
      std::memcpy(cellFirst+MNM_TA_PLACEMENT_BYTES,other,96);
      std::memcpy(cellFirst+MNM_TA_PLACEMENT_BYTES+96,mixed.data()+at+MNM_TA_CONTEXT_BYTES,
                  MNM_TA_PLACEMENT_BYTES);
      const auto shipping=native.decode({1,cells,{}},true,4);
      assert(shipping.nativeTerrainOneWayDraws==2);
      for (std::size_t i=0;i<shipping.operations.size();++i)
        assert(decoded.operations[i].fields==shipping.operations[i].fields &&
               decoded.operations[i].nativeSourceCrc==shipping.operations[i].nativeSourceCrc);
      if (gpu) compareTerrainGpu(root,shipping,decoded);
      put(cellFirst,2,MNM_TA_BYPASSED_PLACEMENT);
      put(cellFirst+MNM_TA_PLACEMENT_BYTES+96,2,MNM_TA_BYPASSED_PLACEMENT);
      const auto spliced=native.decode({1,cells,{}},true,4);
      assert(spliced.nativeTerrainBypassedDraws==2 && spliced.nativeTerrainOneWayDraws==2 &&
             spliced.nativeTerrainShortPlacements==0 &&
             spliced.nativeTerrainDirectBytes==shipping.nativeTerrainDirectBytes);
      for (std::size_t i=0;i<shipping.operations.size();++i)
        assert(spliced.operations[i].fields==shipping.operations[i].fields &&
               spliced.operations[i].nativeSourceCrc==shipping.operations[i].nativeSourceCrc);
      if (gpu) compareTerrainGpu(root,shipping,spliced);
      state(draws+MNM_TD_TURN,14);
      refuses([&]{native.decode({1,mixed,{}},true,4);});
      state(draws+MNM_TD_TURN,13);
    } else if (gpu) compareTerrainGpu(root,regular,compacted);
    put(compactLast,2,MNM_TD_SHORT_TAG|2);
    refuses([&]{native.decode({1,shortWire,{}},true,4);});
    put(compactLast,2,MNM_TD_SHORT_TAG|1);
    put(compact,0,MNM_TD_PLACEMENT_BYTES);
    refuses([&]{native.decode({1,shortWire,{}},true,4);});
    put(compact,0,MNM_TD_SHORT_BYTES);
    auto* runFirst=draws+MNM_TD_ROWS+MNM_TD_PLAN_ROW_BYTES;
    put(runFirst,MNM_TD_PLAN_STYLE/4,MNM_TD_BLACK_SHADE);
    put(entry,3,MNM_TD_BLACK_STYLE);
    refuses([&]{native.decode({1,wire,{}},true,4);});
    put(entry,3,0x2fffdu);
    put(runFirst,MNM_TD_PLAN_STYLE/4,0xfffdu);
    put(run,4,1);
    refuses([&]{native.decode({1,wire,{}},true,4);});
    put(run,4,2); put(run,3,2);
    refuses([&]{native.decode({1,wire,{}},true,4);});
    put(run,3,1);
    put(draws+MNM_TD_ORDER,1,2);
    refuses([&]{native.decode({1,wire,{}},true,4);});
    put(draws+MNM_TD_ORDER,1,1);
    state(draws+MNM_TD_TURN,14);
    refuses([&]{native.decode({1,wire,{}},true,4);});
    state(draws+MNM_TD_TURN,13);
  }
  if (planReferences) {
    assert(native.directTerrainBlackDraws()==4);
    auto* row=draws+MNM_TD_ROWS+MNM_TD_PLAN_ROW_BYTES;
    put(row,MNM_TD_PLAN_FRAME/4,5);
    refuses([&]{native.decode(block);});
    put(row,MNM_TD_PLAN_FRAME/4,4);
    const auto clippedId=MNM_TS_DATA+MNM_TS_ENTRY+payloadSize;
    auto* clipped=map+clippedId;
    std::memcpy(clipped,entry,MNM_TS_ENTRY+payloadSize);
    put(clipped,3,MNM_TD_BLACK_SHADE);
    state(map+MNM_TS_USED,clippedId+MNM_TS_ENTRY+payloadSize);
    put(draws+MNM_TD_ROWS,MNM_TD_PLAN_CLIPPED/4,clippedId);
    put(last,2,MNM_TD_CLIPPED_PLACEMENT);
    refuses([&]{native.decode(block);}); // A fill cannot admit a clipped fallback.
    put(last,2,MNM_TD_PLACEMENT);

    std::vector<std::uint8_t> qualified(header,last);
    const auto candidate=qualified.size();
    qualified.resize(candidate+96+payloadSize+MNM_TD_PLACEMENT_BYTES);
    auto primary=optimized.operations[3].fields;
    primary[21]=1;
    std::memcpy(qualified.data()+candidate,primary.data(),96);
    std::memcpy(qualified.data()+candidate+96,payload,payloadSize);
    auto* fallback=qualified.data()+candidate+96+payloadSize;
    std::memcpy(fallback,last,MNM_TD_PLACEMENT_BYTES);
    put(fallback,1,5);
    put(fallback,2,MNM_TD_CLIPPED_PLACEMENT);
    const auto followed=native.decode({1,std::move(qualified),{}},true,5);
    assert(followed.nativeTerrainDirectDraws==2 && followed.operations.back().fields[15]==3 &&
           followed.operations.back().fields[16]==0xffffff81u &&
           followed.operations.back().fields[22]==0x5003ebu && native.directTerrainClippedDraws()>0);

    constexpr unsigned shade=0xfffau;
    const unsigned initialId=clippedId+MNM_TS_ENTRY+payloadSize;
    const unsigned refreshId=initialId+MNM_TS_ENTRY+payloadSize;
    auto* initial=map+initialId;
    auto* refresh=map+refreshId;
    std::memcpy(initial,entry,MNM_TS_ENTRY+payloadSize);
    std::memcpy(refresh,entry,MNM_TS_ENTRY+payloadSize);
    put(initial,3,(3u<<16)|shade);
    put(refresh,3,MNM_TS_BLUE_STYLE|(3u<<16)|shade);
    refresh[MNM_TS_ENTRY+frame]=19;
    const auto refreshCrc=fnv(refresh+MNM_TS_ENTRY,payloadSize);
    put(refresh,1,refreshCrc);
    state(map+MNM_TS_USED,refreshId+MNM_TS_ENTRY+payloadSize);
    put(map,MNM_TS_BLUE_TAG/4,MNM_TS_BLUE_MAGIC);
    put(row,0,initialId);
    put(row,MNM_TD_PLAN_STYLE/4,(1u<<16)|shade);
    put(row,MNM_TD_PLAN_BLUE_REFRESH/4,refreshId);
    const auto constructor=native.decode(block,true,4);
    assert(constructor.operations[1].bytes()[frame]==0);
    put(first,2,MNM_TD_BLUE_PLACEMENT);
    const auto refreshed=native.decode(block,true,4);
    const auto& draw=refreshed.operations[1];
    assert(refreshed.nativeTerrainDirectDraws==2 && refreshed.nativeTerrainBlueRefreshDraws==1 &&
           refreshed.nativeTerrainDefinitions==0 &&
           draw.fields[1]==2 && draw.fields[8]==111 && draw.fields[9]==58 &&
           draw.fields[15]==2 && draw.fields[16]==0xfffffffau && draw.fields[22]==0x5003c9u &&
           draw.bytes()[frame]==19 && draw.nativeSourceCrc==refreshCrc &&
           refreshed.operations[2].fields[2]==MNM_PRODUCER_FILL);
    put(row,MNM_TD_PLAN_BLUE_REFRESH/4,clippedId);
    refuses([&]{native.decode(block);});
    put(row,MNM_TD_PLAN_BLUE_REFRESH/4,MNM_TS_DATA);
    refuses([&]{native.decode(block);});
    put(row,MNM_TD_PLAN_BLUE_REFRESH/4,refreshId);
    put(row,MNM_TD_PLAN_STYLE/4,shade);
    refuses([&]{native.decode(block);});
    put(row,0,MNM_TS_DATA);
    put(row,MNM_TD_PLAN_STYLE/4,MNM_TD_BLACK_SHADE);
    put(row,MNM_TD_PLAN_BLUE_REFRESH/4,0);
    put(first,2,MNM_TD_PLACEMENT);
  } else {
    put(first,2,MNM_TD_BLUE_PLACEMENT);
    refuses([&]{native.decode(block);});
    put(first,2,MNM_TD_PLACEMENT);
  }
  refuses([&]{decodeCanvasProducers(block.source,false);});
  put(last,3,2);
  refuses([&]{native.decode(block);});
  put(last,3,3);
  refuses([&]{native.decode(block);});
  put(last,3,1);
  state(draws+MNM_TD_TURN,14);
  refuses([&]{native.decode(block);});
  state(draws+MNM_TD_TURN,13);
  put(context,10,801);
  refuses([&]{native.decode(block);});
  put(context,10,800);
  put(first,0,MNM_TD_PLACEMENT_BYTES-1);
  refuses([&]{native.decode(block);});
  assert(catalog.unmap(map));
}

void descriptorCapability(const QTemporaryDir &dir) {
  constexpr unsigned nonceLow = 0x12345678, nonceHigh = 0x9abcdef0;
  constexpr auto nonce = (std::uint64_t(nonceHigh) << 32) | nonceLow;
  unsigned char bytes[MNM_WORLD_DESCRIPTOR_CAP_BYTES];
  mnm_world_descriptor_cap_encode(bytes, nonceLow, nonceHigh);
  assert(mnm_world_descriptor_cap_valid(bytes, sizeof(bytes), nonceLow, nonceHigh));
  assert(!mnm_world_descriptor_cap_valid(bytes, sizeof(bytes) - 1, nonceLow, nonceHigh));
  assert(!mnm_world_descriptor_cap_valid(bytes, sizeof(bytes) + 1, nonceLow, nonceHigh));
  assert(!mnm_world_descriptor_cap_valid(bytes, sizeof(bytes), nonceLow + 1, nonceHigh));
  assert(!mnm_world_descriptor_cap_valid(bytes, sizeof(bytes), nonceLow, nonceHigh + 1));
  for (auto &byte : bytes) {
    byte ^= 1;
    assert(!mnm_world_descriptor_cap_valid(bytes, sizeof(bytes), nonceLow, nonceHigh));
    byte ^= 1;
  }
  const QByteArray expected(reinterpret_cast<const char *>(bytes), sizeof(bytes));

  const auto resident = dir.filePath("non-owned-resident");
  WorldContinuousChannel::create(resident, nonce, 0, true);
  assert(!QFile::exists(resident + MNM_WORLD_DESCRIPTOR_CAP_SUFFIX));
  for (bool prefixes : {false, true}) {
    const auto path = dir.filePath(prefixes ? "owned-prefixes" : "owned-snapshot");
    WorldContinuousChannel::create(path, nonce, 0, true, true, prefixes);
    WorldContinuousChannel native(path);
    assert(native.nonce() == nonce);
    QFile offer(path + MNM_WORLD_DESCRIPTOR_CAP_SUFFIX);
    if (mnm_cont_crc32c_accelerated()) {
      assert(offer.open(QIODevice::ReadOnly));
      assert(offer.readAll() == expected);
    } else {
      assert(!offer.exists());
    }
  }

  const auto path = dir.filePath("stale-offer");
  QFile stale(path + MNM_WORLD_DESCRIPTOR_CAP_SUFFIX);
  assert(stale.open(QIODevice::ReadWrite | QIODevice::NewOnly));
  assert(stale.write(expected) == expected.size() && stale.flush());
  WorldContinuousChannel::create(path, nonce + 1, 0, true, true);
  WorldContinuousChannel native(path);
  assert(native.nonce() == nonce + 1);
  assert(stale.seek(0) && stale.readAll() == expected);
}
void replyWakeFailure(const QTemporaryDir &dir) {
  const auto blocked = dir.filePath("blocked");
  WorldContinuousChannel::create(blocked, 106, 0, true);
  assert(QDir().mkdir(blocked + MNM_REPLY_WAKE_SUFFIX));
  WorldContinuousChannel fallback(blocked, true);
  assert(fallback.resident() && !fallback.cancelled());
  assert(!QFile::exists(blocked + MNM_REPLY_WAKE_SUFFIX "/" MNM_REPLY_WAKE_FILE));

  const auto disabled = dir.filePath("disabled");
  WorldContinuousChannel::create(disabled, 107, 0, true);
  WorldContinuousChannel polling(disabled, false);
  assert(polling.resident() && !QFile::exists(disabled + MNM_REPLY_WAKE_SUFFIX));

  const auto path = dir.filePath("failed-notification");
  WorldContinuousChannel::create(path, 108, 0, true);
  WorldContinuousChannel native(path, true);
  QFile file(path);
  assert(file.open(QIODevice::ReadWrite));
  auto *m = file.map(0, MNM_CONT_BYTES);
  assert(m);
  auto *s = m + MNM_CONT_HEADER;
  auto *source = s + MNM_CONT_SLOT_HEADER;
  auto *request = source + MNM_CONT_SOURCE_BYTES;
  put(m, 9, 1);
  put(s, 2, 1);
  put(s, 4, 64);
  put(s, 5, 64);
  put(s, 6, fnv(source, 64));
  put(s, 7, fnv(request, 64));
  state(s, MNM_CONT_REQUEST);
  WorldContinuousChannel::Block block;
  assert(native.poll(block));

  // A process-local file size limit makes pwrite fail beyond the mode word.
  // The reply slot and the mode were already mapped before imposing it.
  const auto child = fork();
  assert(child >= 0);
  if (!child) {
    assert(std::signal(SIGXFSZ, SIG_IGN) != SIG_ERR);
    struct rlimit limit {};
    assert(getrlimit(RLIMIT_FSIZE, &limit) == 0);
    limit.rlim_cur = MNM_REPLY_WAKE_BYTE;
    assert(setrlimit(RLIMIT_FSIZE, &limit) == 0);
    std::vector<std::uint8_t> ack(MNM_CONT_ACK_BYTES);
    mnm_ack_encode(ack.data(), block.request.data(), 1, 0, 108, 0);
    native.reply(1, ack);
    _exit(native.cancelled() ? 1 : 0);
  }
  int status = 0;
  assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
  assert(load(s) == MNM_CONT_REPLY && !native.cancelled());
  const auto *reply = request + MNM_CONT_REQUEST_BYTES;
  assert(mnm_ack_valid(reply, MNM_CONT_ACK_BYTES, request, 1, 0, 108, 0));
  assert(fnv(reply, MNM_CONT_ACK_BYTES) == load(s + 44));
  QFile notify(path + MNM_REPLY_WAKE_SUFFIX "/" MNM_REPLY_WAKE_FILE);
  assert(notify.open(QIODevice::ReadOnly | QIODevice::Unbuffered));
  const auto header = notify.readAll();
  assert(header.size() == MNM_REPLY_WAKE_BYTES);
  assert(header[MNM_REPLY_WAKE_MODE] == MNM_REPLY_WAKE_POLL && !header[MNM_REPLY_WAKE_BYTE]);
  assert(file.unmap(m));
}
} // namespace
int main(int argc,char** argv) {
  const auto mode=argc==2?std::string_view(argv[1]):std::string_view{};
  if (mode=="--terrain-bypass-gpu" || mode=="--terrain-ready-gpu") {
    QGuiApplication app(argc,argv);
    QTemporaryDir dir;
    assert(dir.isValid());
    directTerrain(dir,false,true,true,mode=="--terrain-ready-gpu");
    return 0;
  }
  assert(argc==1);
  assert(mnm_cont_crc32c(reinterpret_cast<const unsigned char *>("123456789"),
                         9) == 0xe3069283u);
  unsigned char data[8195];
  for (unsigned i = 0; i < sizeof(data); ++i)
    data[i] = static_cast<unsigned char>(i * 37);
  for (unsigned offset = 0; offset < 4; ++offset)
    for (unsigned n = 0; n < 8192; n += 17)
      assert(mnm_cont_crc32c(data + offset, n) ==
             mnm_cont_crc32c_portable(data + offset, n));
  QTemporaryDir dir;
  assert(dir.isValid());
  descriptorCapability(dir);
  bodyCatalog(dir);
  refreshedTerrainPalette();
  terrainCatalog(dir);
  oneWayTerrain(dir);
  directTerrain(dir,false);
  directTerrain(dir,true);
  directTerrain(dir,false,true);
  const auto path = dir.filePath("channel");
  refuses([&] { WorldContinuousChannel::create(path, 0, 0); });
  WorldContinuousChannel::create(path, 101, 64);
  refuses([&] { WorldContinuousChannel::create(path, 102, 64); });
  WorldContinuousChannel native(path);
  assert(native.nonce() == 101 && native.target() == 64);
  refuses([&] { WorldContinuousChannel duplicate(path); });
  QFile file(path);
  assert(file.open(QIODevice::ReadWrite));
  auto *m = file.map(0, MNM_CONT_BYTES);
  assert(m);
  WorldContinuousChannel::Block b;
  assert(!native.poll(b));
  auto *s = m + MNM_CONT_HEADER;
  put(m, 9, 1);
  put(s, 2, 1);
  put(s, 4, 64);
  put(s, 5, 64);
  auto *src = s + MNM_CONT_SLOT_HEADER;
  auto *req = src + MNM_CONT_SOURCE_BYTES;
  std::memset(src, 3, 64);
  std::memset(req, 4, 64);
  // V3 timing admits complete observations and natural uptime wrap.
  put(s,16,0xfffffff0u);put(s,17,3);put(s,18,3);put(s,19,7);put(s,20,1);
  put(s,22,1);state(s,MNM_CONT_REQUEST);
  refuses([&]{native.poll(b);});put(s,22,0);
  put(s,18,1);refuses([&]{native.poll(b);});put(s,18,3);
  put(s, 6, fnv(src, 64));
  put(s, 7, fnv(req, 64));
  state(s, MNM_CONT_REQUEST);
  assert(native.poll(b) && b.generation == 1 && b.source.size() == 64 &&
         b.source[0] == 3);
  // Owned source bytes survive original storage mutation; returned prefix
  // validation belongs to the semantic adapter and is exercised live.
  src[0] = 8;
  assert(b.source[0] == 3);
  src[0] = 3;
  refuses([&] { native.release(1); });
  refuses([&] {
    native.reply(2, std::vector<unsigned char>(MNM_CONT_REPLY_BYTES));
  });
  refuses([&] { native.reply(1, std::vector<unsigned char>(1)); });
  std::vector<unsigned char> reply(MNM_CONT_REPLY_BYTES, 7);
  native.reply(1, reply);
  assert(load(s) == MNM_CONT_REPLY);
  const auto child = fork();
  assert(child >= 0);
  if (!child) {
    assert(load(s) == MNM_CONT_REPLY);
    std::memset(src + 64, 5, 192);
    put(s, 8, 256);
    state(s, MNM_CONT_RETURNED);
    _exit(0);
  }
  int status = 0;
  assert(waitpid(child, &status, 0) == child && WIFEXITED(status) &&
         WEXITSTATUS(status) == 0);
  std::vector<unsigned char> closed;
  assert(native.returned(1, closed) && closed.size() == 256 && closed[64] == 5);
  const auto timing=native.ticks(1);
  assert(timing[4]==0xfffffff0u&&timing[5]==3&&timing[6]==3&&
         std::uint32_t(timing[5]-timing[4])==19&&timing[7]==7&&timing[8]==1);
  native.release(1);
  assert(load(s) == MNM_CONT_FREE);
  // The next block uses the second slot; a published stale first-slot request
  // cannot supersede it or be mistaken for the next generation.
  state(s, MNM_CONT_REQUEST);
  assert(!native.poll(b));
  state(s, MNM_CONT_FREE);
  auto *second = s + MNM_CONT_SLOT_BYTES;
  put(second, 2, 1);
  state(second, MNM_CONT_REQUEST);
  refuses([&] { native.poll(b); });
  state(second, MNM_CONT_FREE);
  native.cancel();
  assert(native.cancelled());
  refuses([&] { native.poll(b); });
  assert(file.unmap(m));
  // A fresh session after terminal cancellation requires new storage/nonce.
  const auto fresh = dir.filePath("fresh");
  WorldContinuousChannel::create(fresh, 103, 0);
  WorldContinuousChannel recovered(fresh);
  assert(!recovered.cancelled() && recovered.target() == 0);
  const auto signalled = dir.filePath("signalled");
  WorldContinuousChannel::create(signalled, 105, 0, true);
  WorldContinuousChannel wake(signalled, true);
  QFile notified(signalled + MNM_REPLY_WAKE_SUFFIX "/" MNM_REPLY_WAKE_FILE);
  assert(notified.open(QIODevice::ReadOnly | QIODevice::Unbuffered));
  auto header = notified.readAll();
  assert(header.size() == MNM_REPLY_WAKE_BYTES);
  assert(header.startsWith(MNM_REPLY_WAKE_MAGIC));
  assert(header[MNM_REPLY_WAKE_MODE] == MNM_REPLY_WAKE_BLOCK && !header[MNM_REPLY_WAKE_BYTE]);
  wake.cancel();
  assert(wake.cancelled() && notified.seek(MNM_REPLY_WAKE_BYTE) && notified.read(1) == QByteArray(1, 1));
  replyWakeFailure(dir);
  const auto legacy=dir.filePath("legacy");
  WorldContinuousChannel::create(legacy,104,0);
  QFile old(legacy);assert(old.open(QIODevice::ReadWrite));
  auto* oldMap=old.map(0,MNM_CONT_BYTES);assert(oldMap);
  std::memcpy(oldMap,"MNMCON02",8);put(oldMap,2,2);
  refuses([&]{WorldContinuousChannel wrongVersion(legacy);});assert(old.unmap(oldMap));
  return 0;
}
