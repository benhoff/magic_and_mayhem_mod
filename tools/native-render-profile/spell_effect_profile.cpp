#include "../../compat/legacy/world_rolling_session.hpp"
#include "../../compat/legacy/world_rolling_handoff.hpp"
#include "../../apps/qt-shell/profile_capture_codec.hpp"
#include <QGuiApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QElapsedTimer>
#include <QCryptographicHash>
#include <QtEndian>
#include <iostream>
#include <map>
using namespace mnm;
static void require(bool v,const char* why){if(!v)throw std::runtime_error(why);}
static QByteArray read(QFile& f,qint64 n){auto b=f.read(n);require(b.size()==n,"Truncated spell source capture");return b;}
static quint32 u32(const QByteArray& b,int at){return qFromLittleEndian<quint32>(b.constData()+at);}
static quint64 u64(const QByteArray& b,int at){return qFromLittleEndian<quint64>(b.constData()+at);}
static QJsonObject counters(const render::RenderStats& a,const render::RenderStats& b){
 return {{"draws",double(b.drawCalls-a.drawCalls)},{"instances",double(b.drawInstances-a.drawInstances)},
 {"uploads",double(b.textureUploadCalls-a.textureUploadCalls)},{"upload_bytes",double(b.textureUploadBytes-a.textureUploadBytes)},
 {"snapshot_pixels",double(b.snapshotPixels-a.snapshotPixels)},{"copy_batches",double(b.copyBatches-a.copyBatches)},
 {"program_changes",double(b.programChanges-a.programChanges)},{"framebuffer_attachments",double(b.framebufferAttachments-a.framebufferAttachments)},
 {"native_readbacks",double(b.nativeReadbacks-a.nativeReadbacks)},{"rgba_readbacks",double(b.rgbaReadbacks-a.rgbaReadbacks)}};
}
static QJsonObject costs(const legacy::WorldRollingSession& s,double elapsed){
 const auto& p=s.profile();const auto& a=p.additive;const auto& o=s.ownerCosts();
 QJsonObject producers;for(unsigned i=0;i<o.producerCalls.size();++i)if(o.producerCalls[i])producers[QString::number(i)]=QJsonObject{{"calls",double(o.producerCalls[i])},{"cpu_ms",o.producerMs[i]}};
 return {{"owner_profile_enabled",o.enabled},{"producer_opcodes",producers},{"cpu_wall_ms",elapsed},{"cpu_producer_ms",s.producerWorkMs()},{"prepare_ms",p.prepareMs},{"submit_ms",p.submitMs},
 {"scene_admission_ms",p.sceneAdmissionMs},{"scene_drawing_ms",p.sceneDrawingMs},{"resource_ms",p.binding.resourcesMs},
 {"additive_planning_ms",a.planningMs},{"additive_combination_ms",a.combinationMs},{"additive_upload_ms",a.uploadMs},{"additive_composite_ms",a.compositeMs}};
}
static QString imageHash(const render::Image& image){QByteArray bytes(qsizetype(image.pixels.size()*2),Qt::Uninitialized);
 for(std::size_t i=0;i<image.pixels.size();++i){require(image.pixels[i]<=65535,"Non-native replay word");bytes[qsizetype(i*2)]=char(image.pixels[i]);bytes[qsizetype(i*2+1)]=char(image.pixels[i]>>8);}
 return QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
}
int main(int argc,char** argv)try{
 QGuiApplication app(argc,argv);require(argc==4,"Usage: mnm-spell-effect-profile COMPRESSED_CORPUS ASSETS WORLD_LIMIT");
 const auto limit=QByteArray(argv[3]).toUInt();require(limit>=64&&limit<=8192,"Spell replay limit outside64..8192");
 require(QGuiApplication::platformName()=="xcb"&&!qgetenv("DISPLAY").isEmpty()&&qgetenv("DISPLAY")!=":0"&&qgetenv("DISPLAY")!=":0.0","Use an isolated X11 display");
 QFile file(argv[1]);require(file.open(QIODevice::ReadOnly)&&file.size()>=8&&file.size()<=16ll*1024*1024*1024,"Unavailable/unbounded spell capture");
 require(read(file,8)=="MNMPROF4","Spell profile expects verified prefix-compressed MNMPROF4 source");profile::Decoder decoder;
 auto opened=assets::AssetStore::create(argv[2]);if(const auto* e=std::get_if<assets::Error>(&opened))throw std::runtime_error(e->detail);
 const auto store=std::get<assets::AssetStore>(std::move(opened));render::GlBlitter baseline,candidate;
 require(baseline.driver().renderer.find("Apple M1")!=std::string::npos&&candidate.driver().renderer==baseline.driver().renderer,"Expected Apple M1; refusing different/fallback renderer");
 QJsonArray samples;quint64 worlds=0,chunks=0,records=0;double oldTotal=0,newTotal=0;
 {
  legacy::WorldRollingSession old(baseline,store,false,true,true,true),fast(candidate,store,false,true,true,true);
  while(!file.atEnd()&&worlds<limit){
   require(++records<=8192,"Spell capture record limit");const auto header=read(file,80);const auto g=u64(header,0),chunk=u64(header,8);
   const auto s=u32(header,16),q=u32(header,20),n=u32(header,24);const auto total=quint64(s)+q;
   require(g==worlds+1&&g<=8192&&s>=16&&s<=16*1024*1024&&(chunk?q==0:q>=64&&q<=197184)&&n>0&&n<=total+total/128+1024,"Spell capture sequence/extent");
   const auto body=decoder.decode(header,read(file,n),unsigned(total));
   const std::vector<std::uint8_t> source(body.begin(),body.begin()+s),request(body.begin()+s,body.end());
   const auto decoded=legacy::decodeCanvasProducers(source,false);
   if(chunk){require(chunk==chunks+1,"Spell source chunk order");old.consumeSource(decoded);fast.consumeSource(decoded);++chunks;continue;}
   auto handoff=legacy::prepareRollingHandoff(decoded,0,request,1,0,legacy::WorldBatchSourcePolicy::ownedV5,false);
   QJsonObject entries,geometry;std::map<unsigned,unsigned> entryCounts;std::map<QString,unsigned> sizes;
   for(const auto& d:handoff.batch.descriptors)++entryCounts[d[1]];
   for(const auto& c:decoded.operations)if(c.fields[2]==9&&c.fields[15]>=3&&c.fields[15]<=7&&c.bytes().size()>=40){
    const auto* p=c.bytes().data();const auto w=qFromLittleEndian<quint32>(p+4),h=qFromLittleEndian<quint32>(p+8);
    ++sizes[QString::number(c.fields[15])+":"+QString::number(c.fields[14])+":"+QString::number(w)+"x"+QString::number(h)];
   }
   for(const auto& e:entryCounts)entries[QString::number(e.first,16)]=int(e.second);
   for(const auto& e:sizes)geometry[e.first]=int(e.second);
   QElapsedTimer timer;const auto oldBefore=baseline.stats();qputenv("MNM_WORLD_SMALL_SPRITE_BASELINE","1");timer.start();
   auto oldFrame=old.consumeResident(g,handoff.stream);const double oldMs=timer.nsecsElapsed()/1000000.;const auto oldAfter=baseline.stats();const auto oldCosts=costs(old,oldMs);
   require(oldFrame.valid(),"Baseline frame unavailable");const auto expected=old.diagnosticReadResident(baseline);
   const auto newBefore=candidate.stats();qputenv("MNM_WORLD_SMALL_SPRITE_BASELINE","0");timer.restart();
   auto frame=fast.consumeResident(g,handoff.stream);const double newMs=timer.nsecsElapsed()/1000000.;const auto newAfter=candidate.stats();const auto actual=fast.diagnosticReadResident(candidate);
   require(frame.valid()&&actual.width==expected.width&&actual.height==expected.height&&actual.pixels==expected.pixels,"Small-sprite batching changed a captured spell frame");
   require(!old.worldReadbacks()&&!fast.worldReadbacks(),"Ordinary World readback during spell replay");
   samples.append(QJsonObject{{"generation",double(g)},{"rasters",int(handoff.batch.header[14])},{"entries",entries},{"sprite_geometry_backend_kind_width_height",geometry},
    {"baseline",oldCosts},{"candidate",costs(fast,newMs)},{"baseline_counters",counters(oldBefore,oldAfter)},{"candidate_counters",counters(newBefore,newAfter)},
    {"native_words_sha256",imageHash(actual)}});
   oldTotal+=oldMs;newTotal+=newMs;++worlds;
  }
 }
 require(worlds>=64&&!baseline.stats().surfaces&&!candidate.stats().surfaces,"Incomplete spell replay or leaked surfaces");
 std::cout<<QJsonDocument(QJsonObject{{"success",true},{"worlds",double(worlds)},{"source_chunks",double(chunks)},{"full_native_word_comparisons",double(worlds)},
 {"baseline_cpu_wall_ms",oldTotal},{"candidate_cpu_wall_ms",newTotal},{"driver",QString::fromStdString(candidate.driver().renderer)},{"samples",samples},
 {"scope","Same compiled native renderer, identical ordered original source and assets, source chunks retained, small-sprite batching disabled/enabled only. Every native word compared; diagnostic reads outside timings. Fixed baseline-first CPU wall includes cold preparation, driver/scheduler waits and readback synchronization between Worlds. Not original-destination equivalence, live frame rate, scanout or a simulation-speed result."}}).toJson(QJsonDocument::Compact).constData()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
