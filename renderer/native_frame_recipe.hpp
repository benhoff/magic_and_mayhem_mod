#pragma once
#include "commands.hpp"
#include <map>
namespace mnm::render {
// A compiled native UI layer plus exact World-coordinate provenance. Native
// World pixels are sampled afresh; UI pixels remain owned native renderer data.
class NativeFrameRecipe final {
public:
 NativeFrameRecipe(GlBlitter&,unsigned,std::uint64_t,const std::map<unsigned,SurfaceId>&);
 ~NativeFrameRecipe();
 NativeFrameRecipe(const NativeFrameRecipe&)=delete;
 void record(const SurfaceCommand&,const std::map<unsigned,SurfaceId>&);
 void palette(unsigned,const std::vector<Rgb>&,unsigned,const std::map<unsigned,SurfaceId>&);
 void seal(unsigned,const std::map<unsigned,SurfaceId>&);
 // Carry only a complete World-mapped UI snapshot into the next compatible
 // source generation. Current command provenance starts empty again.
 bool restart(unsigned,std::uint64_t,const std::map<unsigned,SurfaceId>&);
 std::uint64_t sealedSourceGeneration() const{return sealedSourceGeneration_;}
 bool ready() const{return sealedReady() && !dirty_;}
 // Last sealed GPU snapshots stay owned while a new UI transaction is partial.
 bool sealedReady() const{return sealed_ && ui_!=0;}
 bool hasWorldOutput() const{return sealedReady() && coordinates_!=0;}
 QSize worldSize() const{return worldSize_;}
 std::uint64_t generation() const{return generation_;}
 GpuFrame render(const GpuFrame&);
 GpuFrame renderSealed(const GpuFrame&);
 std::size_t surfaces() const{return maps_.size()+bool(ui_)+bool(coordinates_)+bool(work_);}
 std::size_t replayCommands() const{return coordinates_?1:0;}
private:
 GlBlitter& renderer_;
 unsigned world_,final_=0;
 std::uint64_t generation_,sealedSourceGeneration_=0;
 SurfaceId worldIdentity_=0,finalIdentity_=0;
 QSize worldSize_;
 std::map<unsigned,SurfaceId> maps_;
 SurfaceId ui_=0,coordinates_=0,work_=0;
 std::size_t pixels_=0;
 unsigned recorded_=0;
 bool dirty_=true;
 bool sealed_=false;
 void budget(std::size_t,unsigned count=1) const;
 SurfaceId ensure(unsigned,const std::map<unsigned,SurfaceId>&,bool world=false);
 void drop(SurfaceId&);
 void copy(const SurfaceCommand&,const std::map<unsigned,SurfaceId>&,Rect,int,int,std::optional<std::uint32_t>);
};
}
