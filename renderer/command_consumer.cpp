#include "../protocols/include/mnm/world_raster_batch_v3.h"
#include "commands.hpp"
#include "failure_diagnostics.hpp"
#include "command_state.hpp"
#include "native_frame_recipe.hpp"
#include "command_copy_diagnostics.hpp"
#include <chrono>
#include <cstdio>
#include "capture.hpp"
#include "../protocols/include/mnm/render_stream_v5.h"
#include <limits>
#include <map>
#include <stdexcept>

namespace mnm::render {
namespace {
void require(bool ok,const char* reason){if(!ok)throw std::runtime_error(reason);}
void imageValid(const Image& image,unsigned width,unsigned height,unsigned bits){
    require(width && height && width<=2048 && height<=2048,"Invalid command image dimensions");
    require(image.width==int(width) && image.height==int(height) && image.pixels.size()==std::size_t(width)*height,
            "Command image dimensions disagree with pixels");
    const auto maximum=bits==32?UINT32_MAX:((1u<<bits)-1);
    for(auto value:image.pixels)require(value<=maximum,"Command pixel exceeds its format");
}
}
namespace detail {
void validateCommandFormat(PixelFormat f){
    require(f.bits==8 || f.bits==16 || f.bits==24 || f.bits==32,"Unsupported command pixel format");
    if(f.bits==8){require(f.masks==std::array<std::uint32_t,3>{},"Indexed masks must be zero");return;}
    const auto maximum=f.bits==32?UINT32_MAX:((1u<<f.bits)-1);
    for(auto mask:f.masks){const auto low=mask&(~mask+1),normal=low?mask/low:0;
        require(mask && mask<=maximum && normal<=255 && !(normal&(normal+1)),"Unsupported command RGB mask");}
    require(!(f.masks[0]&f.masks[1]) && !(f.masks[0]&f.masks[2]) && !(f.masks[1]&f.masks[2]),"Overlapping command masks");
}
const CommandDescription& CommandState::get(unsigned id) const{
    const auto at=live.find(id);require(at!=live.end(),"Unknown or destroyed surface ID");return at->second;
}
const PaletteDescription& CommandState::palette(unsigned id,unsigned generation) const{
    const auto at=palettes.find(id);require(at!=palettes.end() && at->second.generation==generation,"Unknown or stale palette identity");return at->second;
}
void CommandState::accept(const SurfaceCommand& c){
    require((c.version==1 || c.version==2 || c.version==3 || c.version==4 || c.version==5) && (!version || version==c.version),"Changed or unknown command version");
    require(!ended && commands<(mode==CommandStreamMode::Streaming?UINT32_MAX:4096u),"Closed or oversized command session");
    require(c.sequence==commands+1,"Command sequence gap");
    const auto& w=c.words;std::size_t payload=0;
    switch(c.operation){
    case 1:{
        require(w[0] && (mode==CommandStreamMode::Streaming?w[0]>lastCreated:!used.count(w[0])) && live.size()<64,"Reused, zero or excessive surface ID");
        validateCommandFormat(c.format);
        require(c.format.bits==w[3] && c.format.masks==std::array<std::uint32_t,3>{w[4],w[5],w[6]},"Command format fields disagree");
        imageValid(c.image,w[1],w[2],c.format.bits);
        require(pixels+c.image.pixels.size()<=16777216,"Command surface pixel budget exceeded");
        payload=28+c.image.pixels.size()*(c.format.bits/8);break;}
    case 2:{
        const auto& s=get(w[0]);imageValid(c.image,w[3],w[4],s.format.bits);
        require(w[3]<=unsigned(s.width) && w[4]<=unsigned(s.height) && w[1]<=unsigned(s.width)-w[3] && w[2]<=unsigned(s.height)-w[4],"Update outside surface");
        payload=20+c.image.pixels.size()*(s.format.bits/8);break;}
    case MNM_RENDER_STREAM_V4_OPERATION_MASKED_UPDATE:{
        const auto& s=get(w[0]);require(c.version>=4 && s.format.bits==16 &&
          s.format.masks==std::array<std::uint32_t,3>{0xf800,0x7e0,31},"Masked update requires resident RGB565 stream");
        imageValid(c.image,w[3],w[4],16);
        require(w[3]<=unsigned(s.width) && w[4]<=unsigned(s.height) && w[1]<=unsigned(s.width)-w[3] && w[2]<=unsigned(s.height)-w[4] &&
          c.coverage.size()==c.image.pixels.size(),"Masked update outside surface or incomplete coverage");
        for(auto mask:c.coverage)require(mask<=1,"Nonbinary update coverage");
        payload=20+c.image.pixels.size()*3;break;}
    case 3:{
        const auto& s=get(w[0]);const auto& d=get(w[1]);
        require(w[0]!=w[1] && s.format.bits==d.format.bits && s.format.masks==d.format.masks,"Aliased or incompatible copy");
        require(w[2]<w[4] && w[3]<w[5] && w[4]<=unsigned(s.width) && w[5]<=unsigned(s.height) &&
                w[4]-w[2]<=unsigned(d.width) && w[5]-w[3]<=unsigned(d.height) &&
                w[6]<=unsigned(d.width)-(w[4]-w[2]) && w[7]<=unsigned(d.height)-(w[5]-w[3]),"Copy outside surface");
        require(w[8]<=1 && (w[8] || !w[9]) && (s.format.bits==32 || w[9]<(1u<<s.format.bits)),"Invalid copy key");
        payload=40;break;}
    case 4:{
        const auto& s=get(w[0]);require(c.version==1 && s.format.bits==8 && w[2] && w[1]<256 && w[2]<=256-w[1] && c.colors.size()==w[2],"Invalid palette command");
        payload=12+c.colors.size()*3;break;}
    case 5:case 10:{
        const auto& s=get(w[0]);const auto length=std::size_t(s.width)*s.height*(c.operation==5?s.format.bits/8:4);
        require(std::size_t(c.expected.size())==length,"Invalid check length");payload=4+length;break;}
    case 6:case 7:
        get(w[0]);if(c.operation==6 && c.version>=2 && get(w[0]).format.bits==8)require(bindings.count(w[0]) && bindings.at(w[0]),"Presentation lacks palette binding");payload=4;break;
    case 8:require(live.empty() && palettes.empty() && presented,"Incomplete command session");break;
    case 9:throw std::runtime_error("Capture history contains a gap (reason "+std::to_string(w[0])+")");
    case 11:{
        const auto& a=get(w[0]);const auto& b=get(w[1]);
        require(w[0]!=w[1] && a.width==b.width && a.height==b.height && a.format.bits==b.format.bits && a.format.masks==b.format.masks,"Aliased or incompatible surface swap");payload=8;break;}
    case 12:
        require(c.version>=2 && w[0] && w[0]>lastPaletteCreated && w[1] && palettes.size()<32 && c.colors.size()==256,"Reused, zero or excessive palette identity");payload=8+768;break;
    case 13:
        require(c.version>=2,"Palette resources require stream v2 or newer");palette(w[0],w[1]);
        require(w[3] && w[2]<256 && w[3]<=256-w[2] && c.colors.size()==w[3],"Invalid palette resource range");payload=16+c.colors.size()*3;break;
    case 14:
        require(c.version>=2 && get(w[0]).format.bits==8,"Palette binding requires indexed surface and v2 or newer");
        if(w[1])palette(w[1],w[2]);else require(!w[2],"Null palette generation");payload=12;break;
    case 15:
        require(c.version>=2,"Palette resources require stream v2 or newer");palette(w[0],w[1]);
        for(const auto& binding:bindings){require(binding.second!=w[0],"Retiring attached palette");}
        payload=8;break;
    case MNM_RENDER_STREAM_V3_OPERATION_CLIPPER_SET:{
        const auto& s=get(w[0]);require(c.version>=3 && w[1]<=2 && w[2]==c.regions.size() &&
            (w[1]==1 || !w[2]),"Invalid clipper mode/count or stream version");
        require(s.format.bits==16 && s.format.masks==std::array<std::uint32_t,3>{0xf800,0x7e0,31},"Clipper command requires RGB565");
        validateClipper(commandClipper(c),s.width,s.height);payload=12+c.regions.size()*16;break;}
    case MNM_RENDER_STREAM_V3_OPERATION_SURFACE_COPY:{
        const auto& s=get(w[0]);const auto& d=get(w[1]);require(c.version>=3 && w[2]<=1 && w[4]<=3,"Invalid surface copy identity/API/busy observations");
        const std::array<std::uint32_t,3> masks{0xf800,0x7e0,31};
        require(s.format.bits==16 && d.format.bits==16 && s.format.masks==masks && d.format.masks==masks,"Surface copy command requires RGB565");
        const auto wait=w[2]?0x10u:0x01000000u,key=w[2]?1u:0x8000u;
        require(w[3]==0 || w[3]==wait || w[3]==key || w[3]==0x80000000u,"Unvalidated surface copy flags");
        require(w[0]!=w[1] || w[3]==0 || w[3]==wait,"Self-copy requires opaque flags");
        planSurfaceCopy(s.width,s.height,d.width,d.height,d.clipper,commandSurfaceCopy(c));payload=52;break;}
    case MNM_RENDER_STREAM_V3_OPERATION_SURFACE_RESULT_CHECK:
        require(c.version>=3 && w[0] && w[0]==lastCopySequence,"Result check does not name the latest surface copy");payload=8;break;
    case MNM_RENDER_STREAM_V5_OPERATION_CPU_READ:{
        const auto& s=get(w[0]);const auto ticket=std::uint64_t(w[1])|(std::uint64_t(w[2])<<32);
        require(c.version==5 && cpuReadTicket!=UINT64_MAX && ticket==cpuReadTicket+1 && !w[2] && w[3] && w[4]==unsigned(s.width) && w[5]==unsigned(s.height) &&
            s.format.bits==16 && s.format.masks==std::array<std::uint32_t,3>{0xf800,0x7e0,31} &&
            (std::uint64_t(w[6])|(std::uint64_t(w[7])<<32))>0 &&
            (std::uint64_t(w[6])|(std::uint64_t(w[7])<<32))<=worldGeneration &&
            (std::uint64_t(w[8])|(std::uint64_t(w[9])<<32))==worldNonce && worldNonce,"CPU materialization identity, format or ticket");payload=40;break;}
    case MNM_RENDER_STREAM_V4_OPERATION_WORLD:{
        const auto& s=get(w[0]);const auto gen=std::uint64_t(w[1])|(std::uint64_t(w[2])<<32);
        const auto nonce=std::uint64_t(w[3])|(std::uint64_t(w[4])<<32);
        require(c.version>=4 && mnm_world_batch_extent(unsigned(s.width),unsigned(s.height),unsigned(s.width)) && s.format.bits==16 &&
          s.format.masks==std::array<std::uint32_t,3>{0xf800,0x7e0,31},"Resident World destination contract");
        require(worldGeneration!=UINT64_MAX && gen==worldGeneration+1 && nonce &&
          (!worldNonce || nonce==worldNonce),"Resident World generation/nonce");payload=20;break;}
    default:throw std::runtime_error("Unsupported command opcode");
    }
    if(mode==CommandStreamMode::Bounded)require(payload+12<=std::size_t(maxCommandBytes)-bytes,"Command byte budget exceeded");
    else require(payload+12<=std::size_t(maxStreamingRecordBytes),"Command record budget exceeded");
    version=c.version;
    if(c.operation==1){if(mode==CommandStreamMode::Bounded)used.insert(w[0]);else lastCreated=w[0];live.emplace(w[0],CommandDescription{c.image.width,c.image.height,c.format});pixels+=c.image.pixels.size();}
    else if(c.operation==7){const auto& s=get(w[0]);pixels-=std::size_t(s.width)*s.height;live.erase(w[0]);bindings.erase(w[0]);}
    else if(c.operation==12){lastPaletteCreated=w[0];palettes.emplace(w[0],PaletteDescription{w[1],c.colors});}
    else if(c.operation==13){auto& colors=palettes.at(w[0]).colors;std::copy(c.colors.begin(),c.colors.end(),colors.begin()+w[2]);}
    else if(c.operation==14)bindings[w[0]]=w[1];
    else if(c.operation==15)palettes.erase(w[0]);
    else if(c.operation==MNM_RENDER_STREAM_V3_OPERATION_CLIPPER_SET)live.at(w[0]).clipper=commandClipper(c);
    else if(c.operation==MNM_RENDER_STREAM_V3_OPERATION_SURFACE_COPY)lastCopySequence=c.sequence;
    else if(c.operation==MNM_RENDER_STREAM_V4_OPERATION_WORLD){worldGeneration=std::uint64_t(w[1])|(std::uint64_t(w[2])<<32);worldNonce=std::uint64_t(w[3])|(std::uint64_t(w[4])<<32);}
    else if(c.operation==MNM_RENDER_STREAM_V5_OPERATION_CPU_READ)cpuReadTicket=std::uint64_t(w[1])|(std::uint64_t(w[2])<<32);
    else if(c.operation==6)presented=true;
    else if(c.operation==8)ended=true;
    if(mode==CommandStreamMode::Bounded)bytes+=payload+12;
    ++commands;
}
}
struct CommandConsumer::Impl {
    GlBlitter& renderer;
    std::function<void(GpuFrame)> present;
    CommandConsumerOptions options;
    detail::CommandState admission;
    std::map<unsigned,SurfaceId> handles;
    std::map<unsigned,unsigned> bits;
    CommandResult output;
    CommandConsumerState state=CommandConsumerState::Active;
    bool executing=false;
    std::unique_ptr<NativeFrameRecipe> recipe;
    std::chrono::steady_clock::time_point importedAt{};
    bool awaitingFirstWorldSeal=false;
    GpuFrame importedFrame;
    std::uint64_t lastInheritedSourcePresented=0;
    template<class F> void measure(unsigned phase,F&& work){
        if(!options.prepareResidentFrames){work();return;}
        const auto start=std::chrono::steady_clock::now();work();
        output.preparationTiming[phase].add(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
    }
    Impl(GlBlitter& renderer,std::function<void(GpuFrame)> present,CommandConsumerOptions options):
        renderer(renderer),present(std::move(present)),options(options),admission(options.stream){
        require(options.exportImages || bool(this->present),"GPU execution requires a presentation callback");
        require(!options.exportImages || !this->present,"Image export cannot use a GPU callback");
        require(options.diagnostics==CommandDiagnostics::Skip || options.diagnostics==CommandDiagnostics::Verify,"Invalid diagnostic mode");
        output.driver=renderer.driver();refresh();
    }
    void refresh(){output.stats=renderer.stats();output.liveSurfaces=handles.size();output.livePixels=admission.pixels;output.livePalettes=admission.palettes.size();}
    void cleanup(){importedFrame={};recipe.reset();for(const auto& pair:handles)renderer.destroy(pair.second);handles.clear();bits.clear();admission.discardSurfaces();refresh();}
    void cleanupFailure() noexcept {
        try{cleanup();}
        catch(const std::exception& e){std::fprintf(stderr,"Renderer cleanup after primary failure refused: %s\n",e.what());}
        catch(...){std::fprintf(stderr,"Renderer cleanup after primary failure refused with unknown exception\n");}
    }
    void active(){renderer.stats();require(state==CommandConsumerState::Active,"Command consumer is closed");require(!executing,"Recursive command execution is unsupported");}
    void execute(const SurfaceCommand& c){
        DiagnosticCall diagnostic("ui_command",{c.version,c.sequence,c.operation});diagnostic.append(c.words);
        diagnostic.payload(c.image.pixels.data(),c.image.pixels.size()*sizeof(std::uint32_t));
        const auto& w=c.words;admission.accept(c);
        output.commandStreamVersion=c.version;
        if(recipe && c.operation!=1 && c.operation!=6 && c.operation!=13 && c.operation!=14 && c.operation!=MNM_RENDER_STREAM_V4_OPERATION_WORLD)
            measure(0,[&]{recipe->record(c,handles);});
        switch(c.operation){
        case 1:handles.emplace(w[0],renderer.create(c.image,c.format));bits.emplace(w[0],c.format.bits);if(recipe)measure(0,[&]{recipe->record(c,handles);});break;
        case 2:renderer.update(handles.at(w[0]),int(w[1]),int(w[2]),c.image);break;
        case 3:{
            const bool check=options.copyDiagnostics && options.copyDiagnostics->before(c,renderer,handles.at(w[0]),handles.at(w[1]));
            renderer.copy(handles.at(w[0]),handles.at(w[1]),{int(w[2]),int(w[3]),int(w[4]),int(w[5])},int(w[6]),int(w[7]),
                          w[8]?std::optional<std::uint32_t>(w[9]):std::nullopt);
            if(check)options.copyDiagnostics->after(c,renderer,handles.at(w[1]));
            break;}
        case 4:renderer.setPalette(handles.at(w[0]),w[1],c.colors);break;
        case 5:
            if(options.diagnostics==CommandDiagnostics::Verify){require(encodeNative(renderer.read(handles.at(w[0])),bits.at(w[0]))==c.expected,"Original native pixels disagree with command replay");++output.checks;}
            else ++output.skippedChecks;
            break;
        case 6:
            if(recipe){
                measure(2,[&]{recipe->seal(w[0],handles);});
                if(awaitingFirstWorldSeal && recipe->hasWorldOutput()){
                    output.firstWorldSeal.add(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-importedAt).count());
                    awaitingFirstWorldSeal=false;
                }
            }
            if(options.exportImages){output.native=encodeNative(renderer.read(handles.at(w[0])),bits.at(w[0]));output.presentation=renderer.present(handles.at(w[0]));}
            else {output.displayMode=0;output.displayWorldGeneration=output.residentWorldImports;output.displaySurface=w[0];output.displaySealedGeneration=0;present(renderer.presentGpu(handles.at(w[0])));}
            ++output.presents;break;
        case 7:renderer.destroy(handles.at(w[0]));handles.erase(w[0]);bits.erase(w[0]);break;
        case 8:state=CommandConsumerState::Ended;break;
        case 10:
            if(options.diagnostics==CommandDiagnostics::Verify){const auto image=renderer.present(handles.at(w[0]));
                require(QByteArray(reinterpret_cast<const char*>(image.constBits()),image.sizeInBytes())==c.expected,"Original RGBA colors disagree with command replay");++output.colorChecks;}
            else ++output.skippedColorChecks;
            break;
        case 12:case 15:break;
        case 13:
            for(const auto& binding:admission.bindings)if(binding.second==w[0]){if(recipe)recipe->palette(binding.first,c.colors,w[2],handles);renderer.setPalette(handles.at(binding.first),w[2],c.colors);}
            break;
        case 14:
            if(w[1]){const auto& colors=admission.palette(w[1],w[2]).colors;if(recipe)recipe->palette(w[0],colors,0,handles);renderer.setPalette(handles.at(w[0]),0,colors);}
            break;
        case 11:renderer.swapContents(handles.at(w[0]),handles.at(w[1]));break;
        case MNM_RENDER_STREAM_V3_OPERATION_CLIPPER_SET:renderer.setClipper(handles.at(w[0]),detail::commandClipper(c));break;
        case MNM_RENDER_STREAM_V3_OPERATION_SURFACE_COPY:
            output.lastCopy=renderer.surfaceCopy(handles.at(w[0]),handles.at(w[1]),detail::commandSurfaceCopy(c));
            output.lastCopySequence=c.sequence;++output.surfaceCopies;if(output.lastCopy.hresult)++output.surfaceCopyFailures;break;
        case MNM_RENDER_STREAM_V3_OPERATION_SURFACE_RESULT_CHECK:
            if(options.diagnostics==CommandDiagnostics::Verify){require(output.lastCopySequence==w[0] && output.lastCopy.hresult==w[1],"Captured HRESULT disagrees with surface copy replay");++output.resultChecks;}
            else ++output.skippedResultChecks;
            break;
        case MNM_RENDER_STREAM_V4_OPERATION_MASKED_UPDATE:
            renderer.updateMasked(handles.at(w[0]),int(w[1]),int(w[2]),c.image,c.coverage);break;
        case MNM_RENDER_STREAM_V5_OPERATION_CPU_READ:
            require(bool(options.cpuRead) && options.cpuReadSession==w[3],"Explicit CPU reader/session unavailable");
            options.cpuRead(c,renderer.read(handles.at(w[0])));++output.cpuMaterializations;break;
        case MNM_RENDER_STREAM_V4_OPERATION_WORLD:
            require(bool(options.residentWorld),"Resident World provider unavailable");
            if(options.prepareResidentFrames){
                if(awaitingFirstWorldSeal)++output.supersededBeforeSeal;
                importedAt=std::chrono::steady_clock::now();awaitingFirstWorldSeal=true;
                measure(1,[&]{
                    if(options.reuseSealedUi && recipe && recipe->restart(w[0],admission.worldGeneration,handles))++output.inheritedUiImports;
                    else{recipe.reset();recipe=std::make_unique<NativeFrameRecipe>(renderer,w[0],admission.worldGeneration,handles);}
                });
            }
            measure(3,[&]{
                auto frame=options.residentWorld(admission.worldGeneration,admission.worldNonce);
                const auto surfaceId=handles.at(w[0]);
                if(frame.valid() && renderer.dimensions(surfaceId)==frame.size()){
                    renderer.importGpu565(surfaceId,frame);
                    if(options.reuseSealedUi)importedFrame=std::move(frame);
                }
            });
            ++output.residentWorldImports;break;
        default:throw std::runtime_error("Unsupported replay command");
        }
        if(options.copyDiagnostics)options.copyDiagnostics->committed(c);
        ++output.commands;refresh();
    }
};
CommandConsumer::CommandConsumer(GlBlitter& renderer,std::function<void(GpuFrame)> present,CommandConsumerOptions options):
    impl_(std::make_unique<Impl>(renderer,std::move(present),options)){}
CommandConsumer::~CommandConsumer(){try {abort();}catch(const std::exception&) {}}
CommandConsumerState CommandConsumer::state() const{return impl_->state;}
const CommandResult& CommandConsumer::result() const{return impl_->output;}
std::uint64_t CommandConsumer::preparedGeneration() const{return impl_->recipe && impl_->recipe->ready() && impl_->recipe->hasWorldOutput()?impl_->recipe->generation():0;}
std::uint64_t CommandConsumer::sealedGeneration() const{return impl_->recipe && impl_->recipe->sealedReady() && impl_->recipe->hasWorldOutput()?impl_->recipe->generation():0;}
QSize CommandConsumer::sealedWorldSize() const{return impl_->recipe?impl_->recipe->worldSize():QSize{};}
CommandDisplayState CommandConsumer::displayState() const{
    const auto& p=impl_->recipe;
    return p?CommandDisplayState{p->generation(),p->sealedReady(),p->hasWorldOutput(),p->ready(),p->sealedSourceGeneration()}:CommandDisplayState{};
}
bool CommandConsumer::presentImportedSealed(){
    auto& p=*impl_;p.active();
    if(!p.options.reuseSealedUi || !sealedGeneration() || !p.importedFrame.valid() || p.lastInheritedSourcePresented==p.recipe->generation() ||
       p.recipe->sealedSourceGeneration()==p.recipe->generation())return false;
    presentSealed(p.importedFrame,p.recipe->generation());p.lastInheritedSourcePresented=p.recipe->generation();++p.output.inheritedSourcePresentations;return true;
}
void CommandConsumer::presentSealed(const GpuFrame& world,std::uint64_t generation){
    auto& p=*impl_;p.active();require(generation && generation==sealedGeneration(),"Sealed UI/World generation mismatch");
    try{p.output.displayMode=1;p.output.displaySealedGeneration=p.recipe->sealedSourceGeneration();p.present(p.recipe->renderSealed(world));p.refresh();}
    catch(...){p.state=CommandConsumerState::Failed;p.cleanupFailure();throw;}
}
void CommandConsumer::presentPrepared(const GpuFrame& world,std::uint64_t generation){
    auto& p=*impl_;p.active();require(p.recipe && p.recipe->ready() && generation==p.recipe->generation(),"Prepared UI/World generation mismatch");
    try{auto frame=p.recipe->render(world);p.output.displayMode=1;p.output.displaySealedGeneration=p.recipe->sealedSourceGeneration();p.present(std::move(frame));p.refresh();}
    catch(...){p.state=CommandConsumerState::Failed;p.cleanupFailure();throw;}
}

void CommandConsumer::submit(const SurfaceCommand& command){submit(&command,1);}
void CommandConsumer::submit(const SurfaceCommand* commands,std::size_t count){
    auto& p=*impl_;p.active();p.executing=true;
    try {
        require(!count || commands,"Null command batch");require(count<=4096,"Oversized command batch");
        std::size_t i=0;
        while(i<count){
            if(commands[i].operation==6){
                // PRESENT callbacks may synchronously paint or throw. Deliver
                // them with the caller's context restored, outside a GL batch.
                require(p.state==CommandConsumerState::Active,"Commands after END");p.execute(commands[i++]);
            }else p.renderer.batch([&]{
                do {require(p.state==CommandConsumerState::Active,"Commands after END");p.execute(commands[i++]);}
                while(i<count && commands[i].operation!=6);
            });
        }
        p.executing=false;
    }catch(const GraphicsFailure& e){
        const auto failure=renderFailure(e.what());p.executing=false;p.state=CommandConsumerState::Failed;p.cleanupFailure();throw GraphicsFailure(failure.what());
    }catch(const std::exception& e){
        const auto failure=renderFailure(e.what());p.executing=false;p.state=CommandConsumerState::Failed;p.cleanupFailure();throwRenderFailure(e,failure.what());
    }catch(...){p.executing=false;p.state=CommandConsumerState::Failed;p.cleanupFailure();throw;}
}
void CommandConsumer::finish(){
    auto& p=*impl_;p.renderer.stats();require(!p.executing,"Recursive command completion is unsupported");
    if(p.state==CommandConsumerState::Ended)return;
    require(p.state==CommandConsumerState::Active,"Command consumer is closed");
    p.state=CommandConsumerState::Failed;p.cleanupFailure();throw std::runtime_error("Missing command stream END");
}
void CommandConsumer::abort(){
    auto& p=*impl_;p.renderer.stats();require(!p.executing,"Recursive command abort is unsupported");
    if(p.state==CommandConsumerState::Active){p.state=CommandConsumerState::Aborted;p.cleanup();}
}
}
