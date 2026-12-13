#include "creature_cell_draw.hpp"
#include "../../reconstruction/rendering/terrain_submission.hpp"
#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>

namespace mnm::scene {
namespace {
int checkedInt(std::int64_t value) {
    if (value<std::numeric_limits<int>::min() || value>std::numeric_limits<int>::max())
        throw std::out_of_range("Creature cell draw arithmetic");
    return int(value);
}

bool inMap(const assets::MapAsset& map, game::Point cell) {
    return unsigned(cell.x)<map.width && unsigned(cell.y)<map.height && unsigned(cell.z)<map.layers;
}

std::size_t cellIndex(const assets::MapAsset& map, game::Point cell) {
    if (!inMap(map,cell)) throw std::invalid_argument("Creature draw cell outside map");
    return (std::size_t(cell.z)*map.height+unsigned(cell.y))*map.width+unsigned(cell.x);
}

int nearestCell(int cell,int next,int extent) {
    if (next-cell>extent/2) return next-extent;
    if (cell-next>extent/2) return next+extent;
    return next;
}

int combatDepth(game::Point& depthCell,const game::Point& cell,unsigned facing,int targetLayer,
                const assets::MapAsset& map) {
    if (targetLayer>=0 && targetLayer<depthCell.z) return depthCell.z*16;
    static constexpr int stepX[]{0,1,1,1,0,-1,-1,-1}, stepY[]{-1,-1,0,1,1,1,0,-1};
    const auto adjacent=[](int actor,int depth,int step,int extent) {
        return nearestCell(actor,((depth+step)%extent+extent)%extent,extent);
    };
    const int x=adjacent(cell.x,depthCell.x,stepX[facing],int(map.width));
    const int y=adjacent(cell.y,depthCell.y,stepY[facing],int(map.height));
    if (x>cell.x) depthCell.x=x;
    if (y>cell.y) depthCell.y=y;
    const bool rises=targetLayer>depthCell.z;
    return (depthCell.z+rises)*16-2*(rises || x>cell.x || y>cell.y);
}

int shadowOffset(const assets::MapAsset& map,const assets::TerrainCatalog& catalog,
        const reconstruction::TerrainVisit& visit,const SceneEntitySource& actor) {
    auto cell=visit.cell;
    const auto plane=std::size_t(map.width)*map.height;
    int offset=(actor.fine.z&15)+2;
    if (actor.creatureDraw->shadowBelow) {
        while (!(catalog.records.at(map.cells.at(cell).definition)[0xb0]&8)) {
            if (cell<plane) throw std::invalid_argument("Creature shadow has no solid layer");
            cell-=plane;
            offset+=16;
        }
    }
    const auto& record=catalog.records.at(map.cells.at(cell).definition);
    const auto bits=std::uint32_t(record[0x94])|(std::uint32_t(record[0x95])<<8)|
        (std::uint32_t(record[0x96])<<16)|(std::uint32_t(record[0x97])<<24);
    const auto height=std::int64_t(bits)-(bits>0x7fffffffu?0x100000000ll:0);
    return checkedInt(offset-height);
}

void appendCreature(std::vector<SceneCreatureCellDraw>& rows,std::size_t index,
        const SceneSourceSnapshot& source,const assets::MapAsset& map,const assets::TerrainCatalog& catalog,
        const reconstruction::TerrainVisit& visit,int extra,int& wrap) {
    const auto& actor=source.entities[index];
    const auto& style=*actor.creatureDraw;
    const auto& cells=*source.creatureCells;
    if (style.unsupportedPose || actor.width<1 || actor.width>2 || actor.layers.size()!=1 ||
        !actor.layers.front().animation.fixedFrame || style.facing>=8 || cells.artView>=4 ||
        !((style.kind>=2 && style.kind<=5) || style.kind==31) ||
        (style.shadowKind!=-1 && style.shadowKind!=1))
        throw std::invalid_argument("Creature cell draw has unsupported pose or printer in slot " +
            std::to_string(actor.identity.slot));
    const auto& cell=actor.cell;
    auto depthCell=cell;
    auto dx=std::int64_t(actor.fine.x)-32*cell.x+style.residual.x;
    auto dy=std::int64_t(actor.fine.y)-32*cell.y+style.residual.y;
    if (style.route) {
        if (!inMap(map,*style.route)) throw std::invalid_argument("Creature route outside map");
        static constexpr int stepX[]{0,-32,-32,-32,0,32,32,32};
        static constexpr int stepY[]{32,32,0,-32,-32,-32,0,32};
        const int x=stepX[style.facing],y=stepY[style.facing];
        dx+=x;
        dy+=y;
        if (x && cell.x==(x<0?int(map.width)-1:0)) wrap=checkedInt(std::int64_t(wrap)+x*int(map.width));
        if (y && cell.y==(y<0?int(map.height)-1:0)) wrap=checkedInt(std::int64_t(wrap)+y*int(map.height));
        depthCell={std::max(cell.x,nearestCell(cell.x,style.route->x,int(map.width))),
            std::max(cell.y,nearestCell(cell.y,style.route->y,int(map.height))),
            std::max(cell.z,style.route->z)};
    }
    depthCell.x+=actor.width==2;
    depthCell.y+=actor.width==2;
    const int depthZ=style.combatLayer?combatDepth(depthCell,cell,style.facing,*style.combatLayer,map):16*depthCell.z;
    int depthX=32*depthCell.x+16,depthY=32*depthCell.y+16;
    if (actor.type==17) {
        if (style.facing==0 || style.facing==6) depthX+=30;
        else if (style.facing==7) {depthX+=32;depthY+=30;}
    }
    static constexpr int artX[]{0,32,0,-32},artY[]{0,-16,-32,-16};
    const auto art=actor.width==2?cells.artView:0;
    const auto offset=actor.layers.front().animation.fixedFrameOffset.value_or(reconstruction::AnimationOffset{});
    const auto anchorX=visit.anchorX+dx-dy+artX[art];
    const auto anchorY=visit.anchorY+(dx+dy)/2+16*visit.layer-actor.fine.z+artY[art];
    const int x=checkedInt(anchorX+offset.x), y=checkedInt(anchorY+offset.y);
    const int priority=checkedInt(std::int64_t(wrap)+extra);
    const reconstruction::SpriteDepth depth{depthX,depthY,depthZ,checkedInt(std::int64_t(priority)+6)};
    const auto& light=*source.publishedLight;
    int shade=light.samples[(std::size_t(visit.layer/2)*map.height+visit.row)*map.width+visit.column];
    if (actor.owner==cells.player && cells.player>=0) shade=std::max(shade,cells.ownShadeFloor);
    auto bodyShade=std::int64_t(shade);
    if (style.shadeDamage<0 && shade>-111)
        bodyShade=std::max<std::int64_t>(-111,bodyShade+style.shadeDamage);
    bodyShade=std::clamp<std::int64_t>(bodyShade+style.shadeBias,-127,127);
    const auto quantize=[&](int value) {
        return value==-127?value:value/light.quantum*light.quantum;
    };
    std::optional<int> clipOffset;
    if (source.shadowClipLayer) {
        const auto offset=(std::uint32_t(actor.fine.z)-16u*(*source.shadowClipLayer))&0xffffu;
        if (offset!=0x8ad0u)
            clipOffset=int(offset)-(offset>=0x8000u?0x10000:0);
    }
    // The picker adjusts the queued body after light quantization.
    const auto queuedShade=quantize(int(bodyShade));
    const auto finalShade=style.pointerHit?std::min(127,queuedShade+32):queuedShade;
    rows.push_back({index,style.kind,x,y,reconstruction::spriteDepthKey(depth,0),finalShade});
    // When the split is below the frame, the lower dispatch is empty.
    // A wave samples destination words and never uses the picker's tint.
    const bool secondary=style.secondaryKinds[0]!=-1 || style.secondaryKinds[1]!=-1;
    if ((style.kind==31 || secondary) && clipOffset && *clipOffset>=0)
        rows.back().rasterClipOffset=clipOffset;
    for (unsigned k=0;k<style.secondaryKinds.size();++k) {
        const int kind=style.secondaryKinds[k];
        if (kind==-1) continue;
        if (kind<15 || kind>22)
            throw std::invalid_argument("Unsupported secondary creature printer " + std::to_string(kind));
        auto wave=depth;
        wave.priority=checkedInt(std::int64_t(priority)+7+k);
        rows.push_back({index,kind,x,y,reconstruction::spriteDepthKey(wave,0),queuedShade});
        if (clipOffset && *clipOffset>=0) rows.back().rasterClipOffset=clipOffset;
    }
    if (style.shadowKind==1) {
        auto shadow=depth;
        shadow.priority=checkedInt(std::int64_t(priority)+3);
        rows.push_back({index,1,x,checkedInt(std::int64_t(y)+shadowOffset(map,catalog,visit,actor)),
            reconstruction::spriteDepthKey(shadow,0),quantize(shade)});
        rows.back().rasterClipOffset=clipOffset;
    }
    if (!cells.ownerIcons) return;
    if (!style.ownerIcon) throw std::invalid_argument("Creature cell owner icon state unavailable");
    const auto& icon=*style.ownerIcon;
    const auto& rules=*cells.ownerIcons;
    if (icon.actionThree || (!rules.force &&
            (icon.selected || actor.owner==cells.player || shade<rules.shadeFloor))) return;
    if (!icon.markerSelector || !rules.frames)
        throw std::invalid_argument("Admitted creature owner icon lacks a marker");
    const auto selector=*icon.markerSelector+26u;
    const auto frame=selector<rules.frames?selector:0;
    auto iconDepth=depth;
    iconDepth.priority=checkedInt(std::int64_t(wrap)+11);
    rows.push_back({index,31,checkedInt(anchorX+icon.attachment.x),checkedInt(anchorY+icon.attachment.y),
        reconstruction::spriteDepthKey(iconDepth,0),quantize(shade+32),frame});
}
}

std::vector<SceneCreatureCellDraw> planCreatureCellDraws(
        const SceneSourceSnapshot& source,const assets::MapAsset& map,const assets::TerrainCatalog& catalog,
        const std::vector<reconstruction::TerrainVisit>& visits,const reconstruction::TerrainCamera& camera) {
    if (!source.creatureCells) return {};
    if (camera.view || !source.publishedLight || !source.terrainPlayer)
        throw std::invalid_argument("Creature cell draw requires a view-zero World publication");
    const auto& cells=*source.creatureCells;
    std::map<std::uint32_t,std::size_t> slots;
    std::set<std::uint32_t> visible;
    for (std::size_t i=0;i<source.entities.size();++i) {
        const auto& actor=source.entities[i];
        if (actor.identity.family!=game::Family::creature) continue;
        if (!actor.creatureDraw || !inMap(map,actor.cell) || !slots.emplace(actor.identity.slot,i).second)
            throw std::invalid_argument("Creature cell draw lacks unique actor state");
        if (actor.creatureDraw->visible) visible.insert(actor.identity.slot);
    }
    std::map<std::size_t,std::vector<std::uint32_t>> secondary;
    std::set<std::uint32_t> listed;
    for (auto slot:cells.secondary) {
        const auto at=slots.find(slot);
        if (at==slots.end() || !listed.insert(slot).second)
            throw std::invalid_argument("Creature cell draw secondary slot");
        secondary[cellIndex(map,source.entities[at->second].cell)].push_back(slot);
    }
    reconstruction::TerrainAdmission terrain{};
    terrain.cutLevel=camera.cutLevel;
    terrain.mode=camera.mode;
    terrain.player=*source.terrainPlayer;
    terrain.forceVisible=source.publishedLight->forceVisible;
    std::set<std::size_t> newlyOccupied;
    std::vector<SceneCreatureCellDraw> rows;
    for (std::size_t i=0;i<visits.size();++i) {
        const auto& visit=visits[i];
        const auto& tile=map.cells.at(visit.cell);
        const auto emit=[&](std::uint32_t slot,int extra,int& wrap) {
            if (!cells.fog || cells.player<0 || visible.count(slot)) {
                const auto first=rows.size();
                appendCreature(rows,slots.at(slot),source,map,catalog,visit,extra,wrap);
                for (auto j=first;j<rows.size();++j) rows[j].visit=i;
            }
        };
        int wrap=visit.priority;
        if (tile.references[1]!=0xffff) {
            const auto at=slots.find(tile.references[1]);
            if (at==slots.end()) throw std::invalid_argument("Creature cell draw occupant unavailable");
            const auto& primary=source.entities[at->second];
            if (primary.creatureDraw->markOccupied) newlyOccupied.insert(cellIndex(map,primary.cell));
            if (cells.player>=0 && primary.owner==cells.player) visible.insert(primary.identity.slot);
            const reconstruction::TerrainTile layer{int(visit.row),int(visit.column),int(visit.layer),
                visit.anchorX,visit.anchorY,visit.priority,tile.flags8,tile.flags10,0};
            const bool blocked=camera.mode==1 && terrain.player<(tile.flags8&3) &&
                !reconstruction::terrainBelowConcealmentCut(layer,terrain);
            if (((tile.flags10&1) || newlyOccupied.count(visit.cell)) &&
                (!blocked || primary.creatureDraw->airborne>=1))
                emit(primary.identity.slot,0,wrap);
        }
        if ((tile.flags10&0x2000) && camera.mode==1 && terrain.player>=(tile.flags8&3)) {
            const auto at=secondary.find(visit.cell);
            if (at==secondary.end()) continue;
            int extra=-2;
            for (auto slot:at->second) emit(slot,extra++,wrap);
        }
    }
    return rows;
}
}
