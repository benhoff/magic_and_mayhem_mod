#include "../apps/qt-shell/profile_capture_codec.hpp"
#include "../compat/legacy/world_continuous.hpp"
#include "../compat/legacy/world_rolling_session.hpp"
#include "../compat/legacy/world_rolling_handoff.hpp"
#include "../protocols/include/mnm/canvas_producers_v3.h"
#include "../protocols/include/mnm/world_continuous_checksum.h"
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <iostream>

namespace {
using namespace mnm;
using namespace mnm::legacy;

void require(bool okay,const char* why) {
    if(!okay)throw std::runtime_error(why);
}
QByteArray read(QFile& file,qsizetype size) {
    const auto data=file.read(size);
    require(data.size()==size,"Truncated resident reference capture");
    return data;
}
QByteArray inputHash(const CanvasProducerStream& stream,const QByteArray& previous={},bool worldOnly=false) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(previous);
    bool inside=!worldOnly;
    for(const auto& operation:stream.operations){
        const auto kind=operation.fields[2];
        if(worldOnly && kind==MNM_PRODUCER_QUEUE_ENTRY)inside=true;
        if(worldOnly && kind==MNM_PRODUCER_QUEUE_RETURN)break;
        if(!inside || (worldOnly && kind==MNM_PRODUCER_CHECKPOINT))continue;
        for(std::size_t field=0;field<operation.fields.size();++field){
            // The operation's position in this digest already represents order.
            const auto value=worldOnly && field==1?0:operation.fields[field];
            std::array<char,4> bytes{};
            qToLittleEndian<quint32>(value,bytes.data());
            hash.addData(QByteArrayView(bytes.data(),bytes.size()));
        }
        const auto& bytes=operation.bytes();
        hash.addData(QByteArrayView(reinterpret_cast<const char*>(bytes.data()),bytes.size()));
    }
    return hash.result();
}
QJsonObject checkpoint(const render::Image& image,const QByteArray& input,quint64 generation) {
    require(image.width>0 && image.height>0 && image.pixels.size()==std::size_t(image.width)*image.height,
            "Invalid resident readback");
    QByteArray pixels(8+qsizetype(image.pixels.size())*4,Qt::Uninitialized);
    qToLittleEndian<quint32>(image.width,pixels.data());
    qToLittleEndian<quint32>(image.height,pixels.data()+4);
    for(std::size_t i=0;i<image.pixels.size();++i)
        qToLittleEndian<quint32>(image.pixels[i],pixels.data()+8+i*4);
    return {{"generation",double(generation)},{"width",image.width},{"height",image.height},
            {"input_sha256",QString::fromLatin1(input.toHex())},
            {"image_sha256",QString::fromLatin1(QCryptographicHash::hash(pixels,QCryptographicHash::Sha256).toHex())}};
}

bool writesToCanvas(const CanvasProducer& draw,unsigned canvas) {
    const auto kind=draw.fields[2];
    return draw.fields[3]==canvas && ((kind>=MNM_PRODUCER_FILL && kind<=MNM_PRODUCER_RASTER) ||
        (kind>=MNM_PRODUCER_RGB_ADD && kind<=MNM_PRODUCER_POINTS) || kind==MNM_PRODUCER_COLOUR_RECT);
}
}

int main(int argc,char** argv) try {
    using namespace mnm;
    using namespace mnm::legacy;
    QGuiApplication app(argc,argv);
    require(argc==3,"Usage: mnm-replay-resident-references CAPTURE INSTALLED_ASSETS");
    const auto path=QString::fromLocal8Bit(argv[1]);
    QFile tape(path);
    require(tape.open(QIODevice::ReadOnly) && tape.size()<=64ll*1024*1024 &&
            read(tape,8)=="MNMPROF5","Expected bounded reference-enabled resident capture");
    const auto identity=read(tape,8);
    WorldContinuousChannel channel({path+QStringLiteral(".refs"),qFromLittleEndian<quint64>(identity.constData())});
    auto assets=assets::AssetStore::create(QString::fromLocal8Bit(argv[2]).toStdString());
    require(std::holds_alternative<assets::AssetStore>(assets),"Cannot open the installed assets");
    render::GlBlitter renderer;
    const auto driver=renderer.driver().renderer;
    require(driver.find("llvmpipe")==std::string::npos && driver.find("softpipe")==std::string::npos &&
            driver.find("Software Rasterizer")==std::string::npos,"Hardware OpenGL required");
    WorldRollingSession world(renderer,std::get<assets::AssetStore>(std::move(assets)),false,true,true,true);
    profile::Decoder codec;
    QJsonArray worlds,following;
    QByteArray sourceHistory;
    quint64 generation=0,chunk=0,rawBytes=16;
    while(!tape.atEnd()){
        const auto header=read(tape,profile::HeaderSize);
        const auto next=qFromLittleEndian<quint64>(header.constData());
        const auto ordinal=qFromLittleEndian<quint64>(header.constData()+8);
        const auto source=qFromLittleEndian<quint32>(header.constData()+16);
        const auto request=qFromLittleEndian<quint32>(header.constData()+20);
        const auto packed=qFromLittleEndian<quint32>(header.constData()+24);
        require(next==generation+1 && generation<=256 && source>=16 && source<=MNM_CONT_SOURCE_BYTES &&
                (ordinal?ordinal==chunk+1 && !request:next<=256 && request>=64 && request<=MNM_CONT_REQUEST_BYTES) &&
                packed>4 && packed<=source+request+(source+request)/128+1024,"Invalid resident reference record");
        rawBytes+=profile::HeaderSize+source+request;
        require(rawBytes<=512ull*1024*1024,"Resident reference replay budget");
        const auto body=codec.decode(header,read(tape,packed),source+request);
        WorldContinuousChannel::Block block{next,{body.begin(),body.begin()+source},{body.begin()+source,body.end()}};
        if(ordinal){
            ++chunk;
            const auto stream=decodeCanvasProducers(block.source,false);
            const bool writes=generation && std::any_of(stream.operations.begin(),stream.operations.end(),
                [&](const auto& draw){return writesToCanvas(draw,world.worldCanvas());});
            sourceHistory=inputHash(stream,sourceHistory);
            world.consumeSource(stream);
            if(writes){
                auto row=checkpoint(world.diagnosticReadResident(renderer),sourceHistory,generation);
                row["source_ordinal"]=double(ordinal);
                following.append(row);
            }
        }else{
            auto stream=channel.decode(block,true,mnm_ack_word(block.request.data(),6));
            const auto oneWay=stream.nativeTerrainOneWayDraws;
            const auto spliced=stream.nativeTerrainBypassedDraws;
            const auto bodyRefs=stream.nativeBodyAssetDraws;
            const auto handoff=prepareOwnedRollingHandoff(std::move(stream),block.request);
            const auto input=inputHash(handoff.stream,sourceHistory);
            require(world.consumeResident(++generation,handoff.stream).valid(),"Resident World missing GPU frame");
            auto row=checkpoint(world.diagnosticReadResident(renderer),input,generation);
            row["world_input_sha256"]=QString::fromLatin1(inputHash(handoff.stream,{},true).toHex());
            row["one_way_draws"]=double(oneWay);
            row["splice_draws"]=double(spliced);
            row["body_references"]=double(bodyRefs);
            worlds.append(row);
            sourceHistory=input;
        }
    }
    require(generation,"Empty resident reference capture");
    std::cout<<QJsonDocument(QJsonObject{{"renderer",QString::fromStdString(driver)},{"worlds",worlds},
        {"later_canvas_writes",following},{"source_chunks",double(chunk)}}).toJson().constData();
    return 0;
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
