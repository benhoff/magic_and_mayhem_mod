#include "../compat/legacy/world_rolling_session.hpp"
#include "../compat/legacy/world_rolling_handoff.hpp"
#include <QGuiApplication>
#include <QFile>
#include <QElapsedTimer>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <iostream>
using namespace mnm;
static void require(bool v,const char* s){if(!v)throw std::runtime_error(s);}
static std::uint64_t word(const QByteArray& b,int at,int length){std::uint64_t v=0;for(int i=0;i<length;++i)v|=std::uint64_t(std::uint8_t(b[at+i]))<<(8*i);return v;}
static std::vector<std::uint8_t> read(QFile& f,std::uint64_t count){auto b=f.read(qint64(count));require(std::uint64_t(b.size())==count,"Truncated captured source");return {b.begin(),b.end()};}
static QString hash(const render::Image& image){QByteArray bytes;bytes.resize(qsizetype(image.pixels.size()*2));
    for(std::size_t i=0;i<image.pixels.size();++i){require(image.pixels[i]<=65535,"Non-native word");bytes[qsizetype(i*2)]=char(image.pixels[i]);bytes[qsizetype(i*2+1)]=char(image.pixels[i]>>8);}
    return QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());}
int main(int argc,char** argv)try{
    QGuiApplication app(argc,argv);require(argc==3,"Usage: small-sprite-capture-test FLAT_PREFIX ASSETS");
    QFile file(argv[1]);require(file.open(QIODevice::ReadOnly)&&file.read(8)=="MNMPROF1","Captured prefix format");
    auto opened=assets::AssetStore::create(argv[2]);if(const auto* e=std::get_if<assets::Error>(&opened))throw std::runtime_error(e->detail);
    const auto store=std::get<assets::AssetStore>(std::move(opened));render::GlBlitter baseline,candidate;
    QJsonArray samples;std::uint64_t count=0,oldEffectDraws=0,newEffectDraws=0;double oldEffectMs=0,newEffectMs=0;
    {
        legacy::WorldRollingSession old(baseline,store,false,true,true,true),fast(candidate,store,false,true,true,true);
        while(!file.atEnd()){
            const auto header=file.read(16);require(header.size()==16,"Captured prefix header");
            const auto g=word(header,0,8),s=word(header,8,4),q=word(header,12,4);
            require(g==count+1&&g<=512&&s>=16&&s<=16777216&&q>=64&&q<=197184,"Captured prefix bounds/order");
            const auto source=read(file,s),request=read(file,q);const auto decoded=legacy::decodeCanvasProducers(source,false);
            auto handoff=legacy::prepareRollingHandoff(decoded,0,request,1,0,legacy::WorldBatchSourcePolicy::ownedV5,false);
            qputenv("MNM_WORLD_SMALL_SPRITE_BASELINE","1");const auto oldBefore=baseline.stats();QElapsedTimer timer;timer.start();
            auto oldFrame=old.consumeResident(g,handoff.stream);const double oldMs=timer.nsecsElapsed()/1000000.;const auto oldAfter=baseline.stats();
            require(oldFrame.valid()&&oldAfter.nativeReadbacks==oldBefore.nativeReadbacks&&oldAfter.rgbaReadbacks==oldBefore.rgbaReadbacks,"Baseline ordinary readback");
            const auto expected=old.diagnosticReadResident(baseline); // Explicit oracle read outside timing.
            qputenv("MNM_WORLD_SMALL_SPRITE_BASELINE","0");const auto newBefore=candidate.stats();timer.restart();
            auto frame=fast.consumeResident(g,handoff.stream);const double newMs=timer.nsecsElapsed()/1000000.;const auto newAfter=candidate.stats();
            require(frame.valid()&&newAfter.nativeReadbacks==newBefore.nativeReadbacks&&newAfter.rgbaReadbacks==newBefore.rgbaReadbacks,"Candidate ordinary readback");
            const auto actual=fast.diagnosticReadResident(candidate);
            require(actual.width==expected.width&&actual.height==expected.height&&actual.pixels==expected.pixels,"Batched captured World pixels differ");
            const auto oldDraws=oldAfter.drawCalls-oldBefore.drawCalls,newDraws=newAfter.drawCalls-newBefore.drawCalls;
            if(g<=5){oldEffectDraws+=oldDraws;newEffectDraws+=newDraws;oldEffectMs+=oldMs;newEffectMs+=newMs;}
            samples.append(QJsonObject{{"generation",double(g)},{"baseline_cpu_ms",oldMs},{"candidate_cpu_ms",newMs},
                {"baseline_draw_calls",double(oldDraws)},{"candidate_draw_calls",double(newDraws)},{"native_words_sha256",hash(actual)}});
            ++count;
        }
        require(count>=64&&!old.worldReadbacks()&&!fast.worldReadbacks(),"Missing captured prefix or ordinary World readback");
    }
    require(newEffectDraws<oldEffectDraws,"Captured effect did not exercise reduced draw submissions");
    require(!baseline.stats().surfaces&&!candidate.stats().surfaces,"Captured replay leaked GPU storage");
    std::cout<<QJsonDocument(QJsonObject{{"success",true},{"worlds",double(count)},{"full_native_word_comparisons",double(count)},
        {"ordinary_readbacks",0},{"diagnostic_readbacks",double(count*2)},
        {"effect_first_five",QJsonObject{{"baseline_draw_calls",double(oldEffectDraws)},{"candidate_draw_calls",double(newEffectDraws)},
            {"baseline_cpu_ms",oldEffectMs},{"candidate_cpu_ms",newEffectMs}}},{"samples",samples},
        {"driver",QString::fromStdString(candidate.driver().renderer)},
        {"scope","Same captured source, assets and compiled renderer; baseline switch affects only small-sprite batching. CPU wall includes driver/scheduling waits, diagnostic native-word reads are outside timing. No original destination oracle, source-rate, scanout or full-game equivalence claim."}}).toJson(QJsonDocument::Compact).constData()<<'\n';return 0;
}catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
