#include "../compat/legacy/world_snapshot_queue.hpp"
#include "../protocols/include/mnm/world_raster_descriptor_crc.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <iostream>
#include <cassert>
#include <algorithm>
#include <cstring>
#include <chrono>
#include <thread>
using namespace mnm::legacy;
namespace {
using Clock=std::chrono::steady_clock;
void put(unsigned char* p,unsigned n,unsigned v){for(unsigned i=0;i<4;++i)p[4*n+i]=static_cast<unsigned char>(v>>(i*8));}
unsigned get(const unsigned char* p,unsigned n){return mnm_ack_word(p,n);}
unsigned load(const unsigned char* p){return __atomic_load_n(reinterpret_cast<const unsigned*>(p),__ATOMIC_ACQUIRE);}
void store(unsigned char* p,unsigned n){__atomic_store_n(reinterpret_cast<unsigned*>(p),n,__ATOMIC_RELEASE);}
template<class F> void wait(F f){auto start=Clock::now();while(!f()){assert(Clock::now()-start<std::chrono::seconds(10));std::this_thread::sleep_for(std::chrono::milliseconds(1));}}
template<class F> void refuses(F f){bool caught=false;try{f();}catch(const std::exception&){caught=true;}assert(caught);}
std::vector<unsigned char> read(const char* path){QFile f(QString::fromLocal8Bit(path));assert(f.open(QIODevice::ReadOnly));auto b=f.readAll();return {b.begin(),b.end()};}
void compareIngestion(const std::vector<unsigned char>& source,
                      const std::vector<unsigned char>& request) {
 const auto reference = prepareRollingHandoff(decodeCanvasProducers(source, false), 0,
     request, 1, 0, WorldBatchSourcePolicy::ownedV5, false);
 auto decoded = decodeOwnedWorldSources(source, get(request.data(), 6));
 const auto* storage = decoded.operations.data();
 const auto previous = prepareOwnedRollingHandoff(CanvasProducerStream(decoded), request, false);
 unsigned indexedRasters = 0;
 for (const auto& record : decoded.operations) {
  if (record.fields[2] != 9 || !record.sourceSequence) continue;
  const auto& definition = decoded.operations.at(record.sourceSequence - 1);
  assert(record.sourceSequence < record.fields[1]);
  assert(definition.fields[2] == 25 && record.ownedPayload == definition.ownedPayload);
  ++indexedRasters;
 }
 assert(indexedRasters);
 const auto candidate = prepareOwnedRollingHandoff(std::move(decoded), request);
 assert(candidate.batch.descriptors == previous.batch.descriptors);
 assert(candidate.stream.operations.data() == storage);
 assert(candidate.batch.header == reference.batch.header);
 assert(candidate.batch.descriptors == reference.batch.descriptors);
 assert(candidate.checkpointSequence == reference.checkpointSequence);
 assert(candidate.checkpointOracle == reference.checkpointOracle);
 assert(candidate.stream.operations.size() == reference.stream.operations.size());
 // An earlier checkpoint contributes its oracle and keeps its sequence.
 auto withPrefix = decodeOwnedWorldSources(source, get(request.data(), 6));
 auto& first = withPrefix.operations.front();
 if (first.fields[2] != 11 && first.fields[2] != 25) {
  const unsigned prefixSequence = first.fields[1];
  first = {};
  first.fields[0] = 96;
  first.fields[1] = prefixSequence;
  first.fields[2] = 10;
  first.fields[14] = unsigned(withPrefix.operations.size());
  const auto prefixed = prepareOwnedRollingHandoff(std::move(withPrefix), request);
  assert(prefixed.stream.operations.front().fields[16] == prefixSequence);
  assert(prefixed.checkpointOracle == get(request.data(), 6) + 1);
 }
 for (std::size_t i = 0; i < candidate.stream.operations.size(); ++i) {
  assert(candidate.stream.operations[i].fields == reference.stream.operations[i].fields);
  assert(candidate.stream.operations[i].bytes() == reference.stream.operations[i].bytes());
 }

 auto badEntry = request;
 put(badEntry.data() + 64, 1, 0);
 put(badEntry.data(), 12, worldBatchHash({badEntry.begin() + 64, badEntry.end()}));
 refuses([&]{prepareOwnedRollingHandoff(decodeOwnedWorldSources(source, get(request.data(), 6)), badEntry);});

 auto badDescriptor = request;
 badDescriptor.at(64 + 12) ^= 1;
 put(badDescriptor.data(), 12, worldBatchHash({badDescriptor.begin() + 64, badDescriptor.end()}));
 for (bool indexed : {false, true})
  refuses([&]{prepareOwnedRollingHandoff(decodeOwnedWorldSources(source, get(request.data(), 6)),
                                         badDescriptor, indexed);});

 std::size_t referenceOffset = 0, ordinarySequence = 0;
 for (std::size_t at = 64; at < source.size(); at += get(source.data() + at, 0)) {
  const auto* record = source.data() + at;
  const auto type = get(record, 2);
  if (type != 25 && !ordinarySequence) ordinarySequence = get(record, 1);
  if ((type == 8 || type == 9) && get(record, 4)) {
   referenceOffset = at;
   break;
  }
 }
 assert(referenceOffset && ordinarySequence);
 auto malformed = source;
 put(malformed.data() + referenceOffset, 4, unsigned(ordinarySequence));
 refuses([&]{decodeCanvasProducers(malformed, false);});
 refuses([&]{decodeOwnedWorldSources(malformed, get(request.data(), 6));});
 put(malformed.data() + referenceOffset, 4, get(malformed.data() + referenceOffset, 1));
 refuses([&]{decodeOwnedWorldSources(malformed, get(request.data(), 6));});
 malformed = source;
 malformed.resize(malformed.size() - 1);
 refuses([&]{decodeOwnedWorldSources(malformed, get(request.data(), 6));});
}
std::vector<unsigned char> compareDescriptorCrc(const std::vector<unsigned char>& source,
                                                const std::vector<unsigned char>& request) {
 auto crcRequest = request;
 put(crcRequest.data(), 2, MNM_WORLD_BATCH_DESCRIPTOR_CRC_V6);
 const auto decoded = decodeOwnedWorldSources(source, get(request.data(), 6));
 for (std::size_t offset=64;offset<request.size();offset+=16) {
  const auto sequence = get(request.data()+offset, 0);
  const auto& draw = decoded.operations.at(sequence-1);
  assert(draw.fields[2]==9 && draw.fields[1]==sequence);
  const auto& payload = draw.bytes();
  unsigned char canonical[100];
  for (unsigned i=0;i<24;++i) put(canonical,i,draw.fields[i]);
  const auto payloadCrc = mnm_cont_crc32c_portable(payload.data(),unsigned(payload.size()));
  put(canonical,24,payloadCrc);
  put(crcRequest.data()+offset,3,mnm_cont_crc32c_portable(canonical,sizeof(canonical)));
 }
 const auto seal = [](auto& bytes){
  put(bytes.data(),12,worldBatchHash({bytes.begin()+64,bytes.end()}));
 };
 seal(crcRequest);
 const auto fnv = prepareOwnedRollingHandoff(CanvasProducerStream(decoded),request);
 const auto crc = prepareOwnedRollingHandoff(CanvasProducerStream(decoded),crcRequest);
 assert(fnv.checkpointSequence==crc.checkpointSequence && fnv.checkpointOracle==crc.checkpointOracle);
 assert(encodeRollingQueue(fnv.stream.operations)==encodeRollingQueue(crc.stream.operations));
 auto corrupt = crcRequest;
 corrupt.at(64+12)^=1;
 seal(corrupt);
 refuses([&]{prepareOwnedRollingHandoff(CanvasProducerStream(decoded),corrupt);});
 auto relabelled = request;
 put(relabelled.data(),2,MNM_WORLD_BATCH_DESCRIPTOR_CRC_V6);
 refuses([&]{prepareOwnedRollingHandoff(CanvasProducerStream(decoded),relabelled);});
 return crcRequest;
}
void benchmarkHandoff(const std::vector<unsigned char>& source,
                      const std::vector<unsigned char>& request,
                      const std::vector<unsigned char>* crcRequest = nullptr) {
 std::array<std::vector<double>,2> timings;
 for (unsigned i=0;i<136;++i) {
  const bool selected = (i ^ (i >> 1)) & 1;
  auto decoded = decodeOwnedWorldSources(source, get(request.data(), 6));
  const auto& batch = selected && crcRequest ? *crcRequest : request;
  const auto start = Clock::now();
  const auto handoff = prepareOwnedRollingHandoff(std::move(decoded), batch, crcRequest || selected);
  const auto elapsed = std::chrono::duration<double,std::milli>(Clock::now() - start).count();
  assert(handoff.batch.descriptors.size() == get(request.data(), 14));
  if (i >= 8) timings[selected].push_back(elapsed);
 }
 for (auto& samples : timings) std::sort(samples.begin(), samples.end());
 std::cout << "{\"samples_per_arm\":" << timings[0].size()
           << ",\"previous_p50_ms\":" << timings[0][timings[0].size()/2]
           << (crcRequest ? ",\"crc_p50_ms\":" : ",\"indexed_p50_ms\":") << timings[1][timings[1].size()/2] << "}\n";
}
struct Peer {
 QFile file;unsigned char* map;std::vector<unsigned char> source,request;unsigned closes=0,oracle=0;
 Peer(const QString& path,const std::vector<unsigned char>& s,const std::vector<unsigned char>& r):file(path),source(s),request(r){
  assert(file.open(QIODevice::ReadWrite));map=file.map(0,MNM_CONT_BYTES);assert(map);store(map+36,1);
  for(std::size_t at=64;at<source.size();){assert(source.size()-at>=96);if(get(source.data()+at,2)==10)oracle=std::max(oracle,get(source.data()+at,14));at+=96+get(source.data()+at,18);++closes;assert(at<=source.size());}
 }
 ~Peer(){assert(file.unmap(map));}
 unsigned char* slot(unsigned g){return map+MNM_CONT_HEADER+((g-1)&1)*MNM_CONT_SLOT_BYTES;}
 void publish(unsigned g,bool badSource=false,bool badRequest=false){
  auto* p=slot(g);assert(load(p)==0);std::memset(p+4,0,124);put(p,2,g);put(p,4,unsigned(source.size()));put(p,5,unsigned(request.size()));
  std::memcpy(p+128,source.data(),source.size());auto* r=p+128+MNM_CONT_SOURCE_BYTES;std::memcpy(r,request.data(),request.size());
  if(badRequest)r[48]^=1;
  put(p,6,mnm_cont_crc32c(p+128,unsigned(source.size()))^(badSource?1:0));put(p,7,mnm_cont_crc32c(r,unsigned(request.size())));store(p,2);
 }
 void publishSource(unsigned g,unsigned ordinal,const std::vector<unsigned char>& bytes){
  auto* p=slot(g);assert(load(p)==0 || load(p)==MNM_CONT_SOURCE_ACK);std::memset(p+4,0,124);
  put(p,2,g);put(p,4,unsigned(bytes.size()));put(p,22,ordinal);
  std::memcpy(p+128,bytes.data(),bytes.size());put(p,6,mnm_cont_crc32c(p+128,unsigned(bytes.size())));store(p,MNM_CONT_SOURCE_REQUEST);
 }
 void returned(unsigned g,int mutation=-1,bool prefix=false){
  auto* p=slot(g);wait([&]{return load(p)==4;});
  auto* ack=p+128+MNM_CONT_SOURCE_BYTES+MNM_CONT_REQUEST_BYTES;
  assert(!std::memcmp(ack,"MNMSACK1",8)&&get(ack,18)==2&&get(ack,14)==g);
  assert(get(p,10)==80&&get(p,11)==mnm_cont_crc32c(ack,80));
  unsigned c[48]={};c[0]=c[24]=96;c[1]=closes+1;c[2]=10;c[3]=get(request.data(),7);c[5]=get(request.data(),8);c[6]=get(request.data(),9);c[7]=get(request.data(),10);c[14]=oracle+1;c[15]=4;c[16]=get(request.data(),5);
  for(unsigned i=0;i<24;++i){c[24+i]=c[i];}
  c[25]++;c[26]=12;c[38]=get(request.data(),5);c[39]=get(request.data(),15);c[40]=0;c[41]=get(request.data(),4);c[43]=get(request.data(),14);c[44]=2;
  auto* tail=p+128+source.size();for(unsigned i=0;i<48;++i)put(tail,i,c[i]);if(mutation>=0)tail[mutation]^=1;if(prefix)p[128+source.size()-1]^=1;
  put(p,8,unsigned(source.size()+192));put(p,12,g*50);put(p,13,g*50+2);put(p,14,g*50+3);put(p,15,g*50+4);store(p,5);
 }
};
}
int main(int argc,char** argv){
 QCoreApplication app(argc,argv);
 assert(argc==3 || (argc==4 && (std::strcmp(argv[3],"--benchmark-source-index")==0 ||
                              std::strcmp(argv[3],"--benchmark-descriptor-crc")==0)));
 auto source=read(argv[1]),request=read(argv[2]);
 if(argc==4){
  if(std::strcmp(argv[3],"--benchmark-descriptor-crc")==0){
   const auto crcRequest=compareDescriptorCrc(source,request);
   benchmarkHandoff(source,request,&crcRequest);
  }else benchmarkHandoff(source,request);
  return 0;
 }
 QTemporaryDir temp;assert(temp.isValid());
 compareIngestion(source, request);
 const auto crcRequest = compareDescriptorCrc(source,request);
 {
  auto path=temp.filePath("descriptor-crc-control");
  WorldContinuousChannel::create(path,11,0,true,true);
  WorldContinuousChannel channel(path);
  Peer peer(path,source,request);
  WorldSnapshotQueue q(channel,false,false,WorldSnapshotQueue::AckMode::CompareDescriptorCrc);
  for(unsigned g=1;g<=16;++g){
   const bool crc=((g>>2)^(g>>3)^(g>>5))&1;
   peer.request=crc?crcRequest:request;
   peer.publish(g);
   peer.returned(g);
   OwnedWorldSnapshot snapshot;
   wait([&]{return q.take(snapshot);});
   assert(snapshot.generation==g);
   assert(snapshot.handoff.batch.header[2]==(crc?MNM_WORLD_BATCH_DESCRIPTOR_CRC_V6:5u));
   q.imported(g);
  }
  const auto samples=q.ackTimings();
  assert(samples.size()==16 && q.stats().imports==16);
  assert(std::count_if(samples.begin(),samples.end(),[](const auto& t){return t.optimized;})==8);
 }
 {
  auto path=temp.filePath("owned");WorldContinuousChannel::create(path,0x100000007ULL,0,true,true);WorldContinuousChannel channel(path);assert(channel.snapshot()&&channel.resident());Peer peer(path,source,request);WorldSnapshotQueue q(channel,true,true);
  peer.publish(1);peer.returned(1);wait([&]{return q.stats().returned==1;});peer.publish(2);peer.returned(2);wait([&]{return q.stats().returned==2;});
  // Rendering is deliberately absent: both accepted sources already belong to
  // native storage and original returns have been verified.
  assert(q.stats().outstanding==2&&q.stats().highWater==2);peer.publish(3);std::this_thread::sleep_for(std::chrono::milliseconds(30));assert(load(peer.slot(3))==2&&q.stats().accepted==2);
  OwnedWorldSnapshot a,b,c;assert(q.take(a)&&q.take(b)&&!q.take(c));assert(a.generation==1&&b.generation==2);
  assert(a.wireSource==source&&a.wireRequest==request&&a.readyAt>=a.acquiredAt);
  refuses([&]{q.imported(0);});refuses([&]{q.imported(4);});
  auto frozen=encodeRollingQueue(a.handoff.stream.operations);std::memset(peer.slot(2)+128,0x75,source.size());assert(encodeRollingQueue(a.handoff.stream.operations)==frozen);
  refuses([&]{q.imported(2);});q.imported(1);peer.returned(3);wait([&]{return q.stats().returned==3;});assert(q.take(c)&&c.generation==3);refuses([&]{q.imported(1);});q.imported(2);q.imported(3);assert(q.stats().outstanding==0&&q.stats().imports==3&&q.stats().bytes==3*source.size());q.stop();assert(q.stats().terminal);
 }
 for(int failure=0;failure<12;++failure){
  auto path=temp.filePath(QString("fail-%1").arg(failure));WorldContinuousChannel::create(path,7,0,true,true);WorldContinuousChannel channel(path);Peer peer(path,source,request);WorldSnapshotQueue q(channel);peer.publish(1,failure==0,failure==1);
  if(failure>=2){const int changes[]={0,4,8,12,56,60,64,96+76,96+80};peer.returned(1,failure==11?-1:changes[failure-2],failure==11);}
  wait([&]{return q.stats().terminal;});assert(!q.stats().error.empty()&&channel.cancelled()&&q.stats().returned==0);OwnedWorldSnapshot bad;refuses([&]{q.take(bad);});
 }
 {
  auto path=temp.filePath("cancel");WorldContinuousChannel::create(path,9,0,true,true);WorldContinuousChannel channel(path);WorldSnapshotQueue q(channel);channel.cancel();wait([&]{return q.stats().terminal;});assert(q.stats().accepted==0);
 }
 // Stop joins while the peer owes its actual return, and while both native
 // credits are held. Repeated stop/destruction cannot accept another source.
 for(unsigned phase=0;phase<2;++phase){
  auto path=temp.filePath(QString("stop-%1").arg(phase));WorldContinuousChannel::create(path,17,0,true,true);WorldContinuousChannel channel(path);Peer peer(path,source,request);WorldSnapshotQueue q(channel);
  peer.publish(1);wait([&]{return load(peer.slot(1))==4;});
  if(phase){peer.returned(1);wait([&]{return q.stats().returned==1;});peer.publish(2);peer.returned(2);wait([&]{return q.stats().returned==2;});peer.publish(3);}
  auto started=Clock::now();q.stop();q.stop();assert(Clock::now()-started<std::chrono::seconds(2));
  const auto state=q.stats();assert(state.terminal&&state.error.empty()&&channel.cancelled());
  assert(state.accepted==(phase?2u:1u)&&state.returned==(phase?2u:0u));
  if(phase){assert(load(peer.slot(3))==2&&state.outstanding==2);OwnedWorldSnapshot a,b;assert(q.take(a)&&q.take(b));q.imported(1);q.imported(2);assert(q.stats().outstanding==0);}
 }
 for(unsigned mutation=0;mutation<4;++mutation){
  auto path=temp.filePath(QString("envelope-%1").arg(mutation));WorldContinuousChannel::create(path,19,0,true,true);WorldContinuousChannel channel(path);Peer peer(path,source,request);
  peer.publish(1);
  // Freeze the malformed envelope before starting the worker. These are
  // immutable-envelope failures, not a race against the fixture's own writes.
  if(mutation==0)put(peer.map,6,20);
  else if(mutation==1)store(peer.map+36,0);
  else if(mutation==2)put(peer.slot(1),3,1);
  else put(peer.slot(1),31,1);
  WorldSnapshotQueue q(channel);
  wait([&]{return q.stats().terminal;});assert(!q.stats().error.empty()&&q.stats().returned==0&&channel.cancelled());
 }
 // More than twice the historical131072-record cap without a World. Native
 // application owns the acknowledgement; bytes remain immutable until then.
 {
  auto path=temp.filePath("owned-prefix");WorldContinuousChannel::create(path,23,0,true,true,true);
  WorldContinuousChannel channel(path);assert(channel.prefixes()&&channel.snapshot());Peer peer(path,source,request);WorldSnapshotQueue q(channel,true);
  std::vector<unsigned char> chunk(source.begin(),source.begin()+64);chunk.resize(64+16384*96);
  for(unsigned i=0;i<16384;++i){auto* c=chunk.data()+64+i*96;put(c,0,96);put(c,1,i+1);put(c,2,5);put(c,3,7);put(c,5,5);put(c,6,3);put(c,12,5);put(c,13,3);put(c,14,i);}
  unsigned applied=0;
  for(unsigned ordinal=1;ordinal<=17;++ordinal){
   peer.publishSource(1,ordinal,chunk);wait([&]{return q.stats().sourcePending;});
   assert(load(peer.slot(1))==MNM_CONT_SOURCE_PROCESSING&&q.stats().accepted==0&&q.stats().outstanding==0);
   OwnedSourceChunk item;wait([&]{return q.takeSource(item);});assert(item.generation==1&&item.ordinal==ordinal&&item.wireSource==chunk);
   assert(item.stream.operations.size()==16384);for(const auto& c:item.stream.operations){assert(c.fields[2]==5&&c.fields[14]==applied%16384);++applied;}
   refuses([&]{q.appliedSource(0);});refuses([&]{q.appliedSource(ordinal+1);});
   std::this_thread::sleep_for(std::chrono::milliseconds(2));assert(load(peer.slot(1))==MNM_CONT_SOURCE_PROCESSING);
   q.appliedSource(ordinal);wait([&]{return q.stats().sourceChunks==ordinal;});assert(load(peer.slot(1))==MNM_CONT_SOURCE_ACK);
   refuses([&]{q.appliedSource(ordinal);});
  }
  assert(applied==278528&&q.stats().sourceRecords==278528&&q.stats().imports==0);
  store(peer.slot(1),MNM_CONT_FREE);peer.publish(1);peer.returned(1);wait([&]{return q.stats().returned==1;});
  // A subsequent prefix cannot overtake the preceding unimported World.
  peer.publishSource(2,18,chunk);wait([&]{return q.stats().sourcePending;});OwnedSourceChunk next;assert(!q.takeSource(next));
  OwnedWorldSnapshot world;assert(q.take(world)&&world.generation==1);assert(!q.takeSource(next));q.imported(1);
  assert(q.takeSource(next)&&next.generation==2&&next.ordinal==18);q.appliedSource(18);wait([&]{return q.stats().sourceChunks==18;});
  assert(q.stats().accepted==1&&q.stats().returned==1&&q.stats().imports==1&&q.stats().outstanding==0);q.stop();
 }
 // Stop while waiting for source application must join without an ACK.
 {
  auto path=temp.filePath("stop-prefix");WorldContinuousChannel::create(path,29,0,true,true,true);WorldContinuousChannel channel(path);Peer peer(path,source,request);WorldSnapshotQueue q(channel);
  auto chunk=std::vector<unsigned char>(source.begin(),source.begin()+64);chunk.resize(160);put(chunk.data()+64,0,96);put(chunk.data()+64,1,1);put(chunk.data()+64,2,5);
  peer.publishSource(1,1,chunk);wait([&]{return q.stats().sourcePending;});q.stop();assert(q.stats().terminal&&q.stats().error.empty()&&q.stats().sourceChunks==0&&load(peer.slot(1))==MNM_CONT_SOURCE_PROCESSING);
 }
 {
  auto path=temp.filePath("legacy");WorldContinuousChannel::create(path,11,0,true);WorldContinuousChannel channel(path);refuses([&]{WorldSnapshotQueue q(channel);});
 }
 std::cout<<"{\"ingestion_parity\":true,\"source_records_before_world\":278528,\"source_ack_after_apply\":true,\"source_stop_joined\":true,\"owned_before_render\":2,\"backpressure\":true,\"source_overwrite_safe\":true,\"ordered_imports\":3,\"failure_cases\":16,\"stop_phases\":2,\"retained_wire_owned\":true,\"legacy_refused\":true,\"cancellation_joined\":true}\n";
}
