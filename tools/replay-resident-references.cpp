#include "../apps/qt-shell/profile_capture_codec.hpp"
#include "../compat/legacy/world_continuous.hpp"
#include "../compat/legacy/world_rolling_session.hpp"
#include "../compat/legacy/world_rolling_handoff.hpp"
#include "../protocols/include/mnm/canvas_producers_v3.h"
#include "../protocols/include/mnm/world_continuous_checksum.h"
#include "../protocols/include/mnm/world_terrain_assets_v1.h"
#include "../protocols/include/mnm/world_terrain_draws_v1.h"
#include "../protocols/include/mnm/world_terrain_splice_witness_v1.h"
#include "../protocols/include/mnm/render_stream_v4.h"
#include "../protocols/include/mnm/render_stream_v5.h"
#include "../renderer/commands.hpp"
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QOpenGLContext>
#include <QSurfaceFormat>
#include <deque>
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

void parity(bool okay,quint64 generation,unsigned sequence,const char* field) {
    if(!okay) throw std::runtime_error(
        QString("World %1 sequence %2: %3").arg(generation).arg(sequence).arg(field).toStdString());
}

class ShippingWitness {
    using Words=std::array<quint32,MNM_TSW_WORDS>;
    QFile file_;
    Words next_{};
    bool present_=false;

    void advance() {
        present_=!file_.atEnd();
        if(!present_) return;
        const auto data=read(file_,sizeof next_);
        for(unsigned i=0;i<next_.size();++i)
            next_[i]=qFromLittleEndian<quint32>(data.constData()+4*i);
    }

public:
    ShippingWitness(const QString& path,const QByteArray& nonce):file_(path) {
        constexpr qint64 limit=16+qint64(MNM_TSW_MAX_WORLDS)*MNM_TD_MAX_ROWS*sizeof(Words);
        require(file_.open(QIODevice::ReadOnly) && file_.size()>16 && file_.size()<=limit &&
                (file_.size()-16)%sizeof(Words)==0 && read(file_,8)==MNM_TSW_MAGIC &&
                read(file_,8)==nonce,"Invalid shipping placement witness");
        advance();
    }

    std::vector<std::uint8_t> shipping(const WorldContinuousChannel::Block& block,
                                      const CanvasProducerStream& actual) {
        auto source=block.source;
        auto* context=static_cast<const std::uint8_t*>(nullptr);
        unsigned rows=0;
        for(std::size_t at=64; at<source.size();) {
            const auto available=source.size()-at;
            parity(available>=12,block.generation,0,"Incomplete producer record");
            auto* record=source.data()+at;
            const auto size=qFromLittleEndian<quint32>(record);
            const auto sequence=qFromLittleEndian<quint32>(record+4);
            const auto kind=qFromLittleEndian<quint32>(record+8);
            parity(size>=12 && size<=available,block.generation,sequence,"Invalid producer record size");
            if(kind==MNM_TA_CONTEXT) {
                parity(size==MNM_TA_CONTEXT_BYTES,block.generation,sequence,"Invalid cell context extent");
                context=record;
            }
            if(kind==MNM_TA_BYPASSED_PLACEMENT) {
                parity(present_ && next_[0]==block.generation && next_[1]==sequence,
                       block.generation,sequence,"Missing shipping placement witness");
                parity(next_[4]!=0,block.generation,sequence,"Shipping admission refused");
                parity(next_[4]!=1,block.generation,sequence,"Prepared caller state differs");
                parity(context && size==MNM_TA_PLACEMENT_BYTES && next_[4]==MNM_TA_CONTEXT &&
                       sequence && sequence<=actual.operations.size(),
                       block.generation,sequence,"Invalid shipping cell placement");
                constexpr std::array<const char*,15> fields={
                    "Context size", "Context sequence", "Context kind", "Cell grid", "Destination canvas",
                    "Viewport width", "Viewport height", "Viewport stride", "Clip left", "Clip top",
                    "Clip right", "Clip bottom", "Projection X", "Projection Y", "Traversal start"
                };
                for(unsigned i=0;i<fields.size();++i)
                    parity(qFromLittleEndian<quint32>(context+i*4)==next_[i+2],
                           block.generation,sequence,fields[i]);
                parity(qFromLittleEndian<quint32>(record+12)==next_[17],block.generation,sequence,"Catalog handle");
                parity(qFromLittleEndian<quint32>(record+16)==next_[18],block.generation,sequence,"Cell identity");
                const auto& draw=actual.operations[sequence-1];
                parity(draw.fields[16]==next_[19],block.generation,sequence,"Shade");
                parity(draw.nativeSourceCrc==next_[20],block.generation,sequence,"Frame and palette checksum");
                qToLittleEndian<quint32>(MNM_TA_PLACEMENT,record+8);
                qToLittleEndian<quint32>(next_[17],record+12);
                qToLittleEndian<quint32>(next_[18],record+16);
                ++rows;
                advance();
            }
            at+=size;
        }
        parity(rows==actual.nativeTerrainBypassedDraws,block.generation,0,"Unexpected bypass mode");
        parity(!present_ || next_[0]>block.generation,block.generation,0,"Extra shipping placement witness");
        return source;
    }
};

class PairedCommands {
    QFile file_;
    render::CommandDecoder decoder_{render::CommandStreamMode::Streaming};
    std::deque<render::SurfaceCommand> pending_;
    bool ended_=false;
    quint64 nonce_,generation_=0;
    render::GpuFrame candidateFrame_,shippingFrame_;
    std::optional<render::Image> reader_;
    std::unique_ptr<render::CommandConsumer> candidate_,shipping_;

    unsigned inspect() {
        require(read(file_,16).first(8)=="MNMCMD05","Invalid composed command header");
        unsigned cpuSession=0,sequence=0;
        bool complete=false;
        while(!file_.atEnd()) {
            const auto header=read(file_,12);
            const auto operation=qFromLittleEndian<quint32>(header.constData());
            const auto index=qFromLittleEndian<quint32>(header.constData()+4);
            const auto bytes=qFromLittleEndian<quint32>(header.constData()+8);
            const auto end=file_.pos()+bytes;
            require(!complete && index==++sequence && bytes<=render::maxStreamingRecordBytes-12 &&
                    end<=file_.size(),"Invalid composed command extent or sequence");
            if(operation==MNM_RENDER_STREAM_V5_OPERATION_CPU_READ) {
                require(bytes>=16,"Invalid CPU reader command");
                const auto prefix=read(file_,16);
                const auto session=qFromLittleEndian<quint32>(prefix.constData()+12);
                require(session && (!cpuSession || cpuSession==session),"CPU reader session changed");
                cpuSession=session;
            }
            complete=operation==8;
            require(file_.seek(end),"Could not seek within composed command capture");
        }
        require(complete && file_.seek(0),"Incomplete composed command capture");
        return cpuSession;
    }

    const render::SurfaceCommand* next() {
        while(pending_.empty() && !ended_) {
            if(file_.atEnd()) {
                decoder_.finish();
                ended_=true;
            } else {
                const auto fragment=read(file_,std::min(file_.bytesAvailable(),render::maxStreamingAppendBytes));
                for(auto& command:decoder_.append(fragment)) pending_.push_back(std::move(command));
            }
        }
        return pending_.empty()?nullptr:&pending_.front();
    }

public:
    PairedCommands(render::GlBlitter& renderer,render::GlBlitter& shippingRenderer,
                   const QString& path,quint64 nonce)
        :file_(path),nonce_(nonce) {
        require(file_.open(QIODevice::ReadOnly) && file_.size()<=256ll*1024*1024,
                "Invalid composed command capture");
        render::CommandConsumerOptions options;
        options.exportImages=true;
        options.stream=render::CommandStreamMode::Streaming;
        options.cpuReadSession=inspect();
        // The captured input stream already contains the consequences of any
        // explicit original CPU read. Compare the returned pixels in both arms.
        options.cpuRead=[this](const render::SurfaceCommand&,const render::Image& image) {
            if(!reader_) reader_=image;
            else {
                parity(reader_->width==image.width && reader_->height==image.height &&
                       reader_->pixels==image.pixels,generation_,0,"CPU reader pixels differ");
                reader_.reset();
            }
        };
        options.residentWorld=[this](quint64 generation,quint64 nonce) {
            parity(generation==generation_ && nonce==nonce_,generation,0,"Command capture World identity");
            return candidateFrame_;
        };
        candidate_=std::make_unique<render::CommandConsumer>(renderer,nullptr,options);
        options.residentWorld=[this](quint64 generation,quint64 nonce) {
            parity(generation==generation_ && nonce==nonce_,generation,0,"Shipping command World identity");
            return shippingFrame_;
        };
        shipping_=std::make_unique<render::CommandConsumer>(shippingRenderer,nullptr,options);
    }

    unsigned compare(quint64 generation,render::GpuFrame candidate,render::GpuFrame shipping) {
        generation_=generation;
        candidateFrame_=std::move(candidate);
        shippingFrame_=std::move(shipping);
        unsigned imports=0,presents=0;
        while(const auto* command=next()) {
            const auto& c=*command;
            if(c.operation==MNM_RENDER_STREAM_V4_OPERATION_WORLD && imports) break;
            if(c.operation==MNM_RENDER_STREAM_V4_OPERATION_WORLD) ++imports;
            candidate_->submit(c);
            shipping_->submit(c);
            if(c.operation==6) {
                const auto& a=candidate_->result();
                const auto& b=shipping_->result();
                parity(a.native==b.native && a.presentation==b.presentation,generation,c.sequence,
                       "Composed GPU pixels differ");
                if(imports) ++presents;
            }
            pending_.pop_front();
        }
        parity(imports==1,generation,0,"Expected one joined command import");
        candidateFrame_={};
        shippingFrame_={};
        return presents;
    }
};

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
    require(argc==3 || argc==5,
            "Usage: mnm-replay-resident-references CAPTURE INSTALLED_ASSETS [SHIPPING_WITNESS RAW_COMMANDS]");
    const bool paired=argc==5;
    const auto path=QString::fromLocal8Bit(argv[1]);
    QFile tape(path);
    require(tape.open(QIODevice::ReadOnly) && tape.size()<=64ll*1024*1024 &&
            read(tape,8)=="MNMPROF5","Expected bounded reference-enabled resident capture");
    const auto identity=read(tape,8);
    WorldContinuousChannel channel({path+QStringLiteral(".refs"),qFromLittleEndian<quint64>(identity.constData())});
    auto assets=assets::AssetStore::create(QString::fromLocal8Bit(argv[2]).toStdString());
    require(std::holds_alternative<assets::AssetStore>(assets),"Cannot open the installed assets");
    QOpenGLContext share;
    if(paired) {
        QSurfaceFormat format;
        format.setVersion(3,3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        share.setFormat(format);
        require(share.create() && share.isValid(),"Cannot create paired replay share group");
    }
    render::GlBlitter renderer(paired?&share:nullptr);
    const auto driver=renderer.driver().renderer;
    require(driver.find("llvmpipe")==std::string::npos && driver.find("softpipe")==std::string::npos &&
            driver.find("Software Rasterizer")==std::string::npos,"Hardware OpenGL required");
    const auto& store=std::get<assets::AssetStore>(assets);
    WorldRollingSession world(renderer,store,false,true,true,true);
    std::unique_ptr<render::GlBlitter> shippingRenderer,candidateCommands,shippingCommands;
    std::unique_ptr<WorldRollingSession> shipping;
    std::unique_ptr<ShippingWitness> witness;
    std::unique_ptr<PairedCommands> commands;
    if(paired) {
        shippingRenderer=std::make_unique<render::GlBlitter>(&share);
        // Match the live import boundary: World and surface commands each
        // have an independent renderer budget inside one sharing group.
        candidateCommands=std::make_unique<render::GlBlitter>(&share);
        shippingCommands=std::make_unique<render::GlBlitter>(&share);
        require(shippingRenderer->driver().renderer==driver && candidateCommands->driver().renderer==driver &&
                shippingCommands->driver().renderer==driver,"Paired replays require the same GPU");
        shipping=std::make_unique<WorldRollingSession>(*shippingRenderer,store,false,true,true,true);
        witness=std::make_unique<ShippingWitness>(QString::fromLocal8Bit(argv[3]),identity);
        commands=std::make_unique<PairedCommands>(*candidateCommands,*shippingCommands,QString::fromLocal8Bit(argv[4]),
                                                 qFromLittleEndian<quint64>(identity.constData()));
    }
    quint64 comparedWorlds=0,comparedDisplays=0,comparedPlacements=0;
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
            if(shipping) shipping->consumeSource(stream);
            if(writes){
                auto row=checkpoint(world.diagnosticReadResident(renderer),sourceHistory,generation);
                if(shipping) parity(row["image_sha256"]==checkpoint(shipping->diagnosticReadResident(*shippingRenderer),
                            sourceHistory,generation)["image_sha256"],generation,0,"Later source pixels differ");
                row["source_ordinal"]=double(ordinal);
                following.append(row);
            }
        }else{
            const auto hint=mnm_ack_word(block.request.data(),6);
            auto stream=channel.decode(block,true,hint);
            std::optional<RollingHandoff> shippingHandoff;
            if(witness) {
                WorldContinuousChannel::Block shadow{next,witness->shipping(block,stream),block.request};
                auto expected=channel.decode(shadow,true,hint);
                shippingHandoff.emplace(prepareOwnedRollingHandoff(std::move(expected),block.request));
            }
            const auto oneWay=stream.nativeTerrainOneWayDraws;
            const auto spliced=stream.nativeTerrainBypassedDraws;
            const auto bodyRefs=stream.nativeBodyAssetDraws;
            const auto handoff=prepareOwnedRollingHandoff(std::move(stream),block.request);
            const auto input=inputHash(handoff.stream,sourceHistory);
            auto frame=world.consumeResident(++generation,handoff.stream);
            require(frame.valid(),"Resident World missing GPU frame");
            const auto image=world.diagnosticReadResident(renderer);
            auto row=checkpoint(image,input,generation);
            if(shippingHandoff) {
                const auto& expected=shippingHandoff->stream;
                const auto count=handoff.stream.operations.size();
                parity(expected.operations.size()==count,generation,0,"Ordered draw count differs");
                // inputHash is the same canonical field and payload witness used
                // for captured Worlds. Walk only a failing stream to locate its row.
                if(inputHash(expected)!=inputHash(handoff.stream)) {
                    for(unsigned i=0;i<count;++i) {
                        const auto& a=handoff.stream.operations[i];
                        const auto& b=expected.operations[i];
                        parity(a.fields==b.fields && a.bytes()==b.bytes(),generation,i+1,"Ordered draw input differs");
                    }
                    parity(false,generation,0,"Ordered draw digest differs");
                }
                auto expectedFrame=shipping->consumeResident(generation,expected);
                const auto expectedImage=shipping->diagnosticReadResident(*shippingRenderer);
                parity(image.width==expectedImage.width && image.height==expectedImage.height &&
                       image.pixels==expectedImage.pixels,generation,0,"World GPU pixels differ");
                const auto presents=commands->compare(generation,std::move(frame),std::move(expectedFrame));
                row["compared_displays"]=int(presents);
                comparedDisplays+=presents;
                comparedPlacements+=spliced;
                ++comparedWorlds;
            }
            row["world_input_sha256"]=QString::fromLatin1(inputHash(handoff.stream,{},true).toHex());
            row["one_way_draws"]=double(oneWay);
            row["splice_draws"]=double(spliced);
            row["body_references"]=double(bodyRefs);
            worlds.append(row);
            sourceHistory=input;
        }
    }
    require(generation,"Empty resident reference capture");
    if(paired) require(comparedPlacements && comparedDisplays,"Paired capture needs live splices and composed displays");
    QJsonObject result{{"renderer",QString::fromStdString(driver)},{"worlds",worlds},
        {"later_canvas_writes",following},{"source_chunks",double(chunk)}};
    if(paired) result["paired"]=QJsonObject{{"worlds",double(comparedWorlds)},
        {"displays",double(comparedDisplays)},{"placements",double(comparedPlacements)}};
    std::cout<<QJsonDocument(result).toJson().constData();
    return 0;
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
