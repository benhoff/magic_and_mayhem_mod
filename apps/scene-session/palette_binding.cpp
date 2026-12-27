#include "palette_binding.hpp"
#include <stdexcept>
namespace mnm::scene {
ScenePaletteBindings::ScenePaletteBindings(assets::ResourceManager& resources,PaletteBindingLimits limits):resources_(resources),limits_(limits),thread_(std::this_thread::get_id()){
 if(!limits.resources||limits.resources>4096||!limits.bytes||limits.bytes>1024ULL*1024*1024)throw std::invalid_argument("Scene palette binding bounds");
}
void ScenePaletteBindings::checkThread() const {if(thread_!=std::this_thread::get_id())throw std::runtime_error("Scene palette service owner thread");}
const ScenePaletteBindings::Binding& ScenePaletteBindings::current(const assets::ResourceId& id) const {
 checkThread();const auto& binding=bindings_.at(id);if(resources_.resident(id).revision!=binding.revision)throw std::invalid_argument("Stale scene palette resource revision");return binding;
}
ScenePaletteBindings::Binding& ScenePaletteBindings::current(const assets::ResourceId& id){return const_cast<Binding&>(static_cast<const ScenePaletteBindings&>(*this).current(id));}
void ScenePaletteBindings::bind(const assets::ResourceId& id){
 checkThread();const auto& resource=resources_.resident(id);const auto* sprite=std::get_if<assets::Sprite>(&resource.image);if(!sprite||!resource.revision)throw std::invalid_argument("Scene palette binding requires resident SPR revision");
 const auto previous=bindings_.find(id);if(previous==bindings_.end()&&bindings_.size()>=limits_.resources)throw std::length_error("Scene palette resource budget");
 Binding next{resource.revision,reconstruction::PaletteEffectChain(paletteSources(*sprite),limits_.perResource),{},{},{},0};const auto prior=previous==bindings_.end()?0:previous->second.chain.retainedBytes()+previous->second.blueBytes;const auto other=bytes_-prior;
 if(next.chain.retainedBytes()>limits_.bytes-other)throw std::length_error("Scene palette metadata budget");
 const auto charge=next.chain.retainedBytes();bindings_.insert_or_assign(id,std::move(next));bytes_=other+charge;
}
std::optional<std::size_t> ScenePaletteBindings::append(const assets::ResourceId& id,unsigned mode,reconstruction::PaletteShadingConfig config,const reconstruction::PaletteEffectProfile& profile,reconstruction::PaletteEffectPrecision precision){
 auto& binding=current(id);if(mode>9)return {};
 // Stage every palette/source before publishing; a global-budget failure cannot
 // leave one palette or resource updated while another still uses old values.
 auto next=binding.chain;const auto ordinal=next.append(mode,config,profile,false,precision);const auto other=bytes_-binding.chain.retainedBytes();
 if(next.retainedBytes()>limits_.bytes-other || next.retainedBytes()>limits_.perResource.bytes-binding.blueBytes)throw std::length_error("Scene palette retained table budget");
 const auto charge=next.retainedBytes();binding.chain=std::move(next);bytes_=other+charge;
 if (ordinal) {
  const auto pcount=binding.chain.paletteCount();
  std::vector<std::vector<render::SharedColourTable>> perPal(pcount);
  for (std::size_t p=0;p<pcount;++p) {
   const auto& set=binding.chain.tableSet(*ordinal,p);
   perPal[p].reserve(set.tables.size());
   for (const auto& t:set.tables) perPal[p].push_back(render::SharedColourTable::immutable(t));
  }
  if (binding.sharedChain.size()<=*ordinal) binding.sharedChain.resize(*ordinal+1);
  binding.sharedChain[*ordinal]=std::move(perPal);
 }
 return ordinal;
}
void ScenePaletteBindings::appendBlueTerrain(const assets::ResourceId& id,
     reconstruction::PaletteShadingConfig shading,const reconstruction::BlueTerrainPaletteConfig& blue,
     bool wide) {
 auto& binding=current(id);
 const auto& sprite=std::get<assets::Sprite>(resources_.resident(id).image);
 const auto sources=paletteSources(sprite);
 std::vector<reconstruction::ShadedPalette> tables;
 tables.reserve(sources.size());
 auto bytes=std::uint64_t(tables.capacity())*sizeof(reconstruction::ShadedPalette);
 for (std::size_t si=0;si<sources.size();++si) {
  const auto& rgb=sources[si];
  std::size_t dupIdx=si;
  for (std::size_t prev=0;prev<si;++prev) {
   if (sources[prev]==rgb) { dupIdx=prev; break; }
  }
  if (dupIdx<si) {
   tables.push_back(tables[dupIdx]);
  } else {
   tables.push_back(reconstruction::buildRefreshedBlueTerrainPalette(rgb,shading,blue,wide));
  }
  bytes+=std::uint64_t(tables.back().tables.capacity())*sizeof(render::SpriteColourTable);
 }
 const auto other=bytes_-binding.blueBytes;
 if (bytes>limits_.bytes-other || bytes>limits_.perResource.bytes-binding.chain.retainedBytes())
  throw std::length_error("Scene blue terrain palette budget");
 binding.blueTerrain=std::move(tables);
 binding.sharedBlue.clear();
 binding.sharedBlue.resize(binding.blueTerrain.size());
 for (std::size_t p=0;p<binding.blueTerrain.size();++p) {
  const auto& set=binding.blueTerrain[p];
  binding.sharedBlue[p].reserve(set.tables.size());
  for (const auto& t:set.tables) binding.sharedBlue[p].push_back(render::SharedColourTable::immutable(t));
 }
 binding.blueBytes=bytes;
 bytes_=other+bytes;
}

ScenePaletteBindings::Resolved ScenePaletteBindings::resolve(const assets::ResourceId& id) const {
 const auto& binding=current(id);
 const auto& resource=resources_.resident(id);
 const auto& sprite=std::get<assets::Sprite>(resource.image);
 return {&binding,&sprite};
}

void ScenePaletteBindings::applyResolved(render::SceneDraw& draw,const Resolved& resolved,std::size_t ordinal,std::int32_t shade) const {
 const auto& frame=resolved.sprite->frames.at(draw.frame);
 const auto& binding=*resolved.binding;
 if(!frame.paletteIndex||*frame.paletteIndex>=binding.chain.paletteCount())throw std::invalid_argument("Scene palette frame/palette identity");
 const auto& set=binding.chain.tableSet(ordinal,*frame.paletteIndex);
 const auto idx=set.tableIndex(shade);
 draw.colours=binding.sharedChain.at(ordinal).at(*frame.paletteIndex).at(idx);
}

void ScenePaletteBindings::apply(render::SceneDraw& draw,std::size_t ordinal,std::int32_t shade) const {
 applyResolved(draw,resolve(draw.resource),ordinal,shade);
}

void ScenePaletteBindings::applyBlueTerrainResolved(render::SceneDraw& draw,const Resolved& resolved,std::int32_t shade) const {
 const auto& frame=resolved.sprite->frames.at(draw.frame);
 const auto& binding=*resolved.binding;
 if (!frame.paletteIndex)
  throw std::invalid_argument("Scene blue terrain frame palette identity");
 const auto& selected=binding.blueTerrain.at(*frame.paletteIndex);
 const auto idx=selected.tableIndex(shade);
 draw.colours=binding.sharedBlue.at(*frame.paletteIndex).at(idx);
}

void ScenePaletteBindings::applyBlueTerrain(render::SceneDraw& draw,std::int32_t shade) const {
 applyBlueTerrainResolved(draw,resolve(draw.resource),shade);
}
void ScenePaletteBindings::retire(const assets::ResourceId& id){checkThread();const auto found=bindings_.find(id);if(found!=bindings_.end()){bytes_-=found->second.chain.retainedBytes()+found->second.blueBytes;bindings_.erase(found);}}
void ScenePaletteBindings::clear(){checkThread();bindings_.clear();bytes_=0;}
}
