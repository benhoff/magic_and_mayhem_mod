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

std::array<std::int64_t,2> projectDelta(unsigned view,std::int64_t dx,std::int64_t dy) {
    switch (view) {
        case 0: return {dx-dy,(dx+dy)/2};
        case 1: return {dx+dy,(dy-dx)/2};
        case 2: return {dy-dx,-((dx+dy)/2)};
        case 3: return {-(dx+dy),(dx-dy)/2};
        default: throw std::invalid_argument("Creature cell draw camera view");
    }
}

int combatDepth(game::Point& depthCell,const game::Point& cell,unsigned facing,int targetLayer,
                const assets::MapAsset& map,unsigned view) {
    if (targetLayer>=0 && targetLayer<depthCell.z) return depthCell.z*16;
    static constexpr int stepX[]{0,1,1,1,0,-1,-1,-1}, stepY[]{-1,-1,0,1,1,1,0,-1};
    const auto adjacent=[](int actor,int depth,int step,int extent) {
        return nearestCell(actor,((depth+step)%extent+extent)%extent,extent);
    };
    const int x=adjacent(cell.x,depthCell.x,stepX[facing],int(map.width));
    const int y=adjacent(cell.y,depthCell.y,stepY[facing],int(map.height));
    const bool moveX=(view==0 || view==3)?(x>cell.x):(x<cell.x);
    const bool moveY=(view<2)?(y>cell.y):(y<cell.y);
    if (moveX) depthCell.x=x;
    if (moveY) depthCell.y=y;
    const bool rises=targetLayer>depthCell.z;
    return (depthCell.z+rises)*16-2*(rises || moveX || moveY);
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

bool isSupportedCreaturePrinter(int kind) {
    return kind==0 || (kind>=2 && kind<=7) || (kind>=10 && kind<=32) || kind==34;
}

void appendCreature(std::vector<SceneCreatureCellDraw>& rows,std::size_t index,
        const SceneSourceSnapshot& source,const assets::MapAsset& map,const assets::TerrainCatalog& catalog,
        const reconstruction::TerrainVisit& visit,unsigned view,int extra,int& wrap,
        SceneVisualHistory* history,std::vector<SceneVerticalBarDraw>* bars,
        reconstruction::Kind8Random* rng,const SceneSpriteBoundsLookup& spriteBounds) {
    const auto& actor=source.entities[index];
    const auto& style=*actor.creatureDraw;
    const auto& cells=*source.creatureCells;
    if (style.unsupportedPose || actor.width<1 || actor.width>2 || actor.layers.size()!=1 ||
        !actor.layers.front().animation.fixedFrame || style.facing>=8 || cells.artView>=4 ||
        !isSupportedCreaturePrinter(style.kind) || style.paletteIndex>6 ||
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
        if (x && cell.x==(x<0?int(map.width)-1:0)) {
            const int sign=(view==0 || view==3)?1:-1;
            const int extent=view==1?int(map.height):int(map.width);
            wrap=checkedInt(std::int64_t(wrap)+std::int64_t(x)*extent*sign);
        }
        if (y && cell.y==(y<0?int(map.height)-1:0)) {
            const int sign=view<2?1:-1;
            wrap=checkedInt(std::int64_t(wrap)+std::int64_t(y)*int(map.height)*sign);
        }
        const int hx=nearestCell(cell.x,style.route->x,int(map.width));
        const int hy=nearestCell(cell.y,style.route->y,int(map.height));
        depthCell={(view==1 || view==2)?std::min(cell.x,hx):std::max(cell.x,hx),
            view<2?std::max(cell.y,hy):std::min(cell.y,hy),
            std::max(cell.z,style.route->z)};
    }
    if (actor.width==2) {
        if (view==0 || view==3) ++depthCell.x;
        if (view<2) ++depthCell.y;
    }
    const int depthZ=style.combatLayer?combatDepth(depthCell,cell,style.facing,*style.combatLayer,map,view):16*depthCell.z;
    int depthX=32*depthCell.x+16,depthY=32*depthCell.y+16;
    if (actor.type==17) {
        const unsigned relFacing=(style.facing-view*2u)&7u;
        if (relFacing==0 || relFacing==6) {
            if (view==0 || view==3) depthX+=30;
            else if (view==1) depthY+=30;
            else depthX-=30;
        } else if (relFacing==7) {
            switch (view) {
                case 0: depthX+=32; depthY+=30; break;
                case 1: depthY+=32; depthX-=30; break;
                case 2: depthY-=32; depthX-=30; break;
                case 3: depthX+=32; depthY-=30; break;
            }
        }
    }
    static constexpr int artX[]{0,32,0,-32},artY[]{0,-16,-32,-16};
    const auto art=actor.width==2?cells.artView:0;
    const auto offset=actor.layers.front().animation.fixedFrameOffset.value_or(reconstruction::AnimationOffset{});
    const auto projected=projectDelta(view,dx,dy);
    const auto anchorX=visit.anchorX+projected[0]+artX[art];
    auto anchorY=visit.anchorY+projected[1]+16*visit.layer-actor.fine.z+artY[art];
    const int x=checkedInt(anchorX+offset.x);
    int y=checkedInt(anchorY+offset.y);
    const int priority=checkedInt(std::int64_t(wrap)+extra);
    const reconstruction::SpriteDepth depth{depthX,depthY,depthZ,checkedInt(std::int64_t(priority)+6)};
    const auto& light=*source.effectivePublishedLight();
    int shade=light.samples[(std::size_t(visit.layer/2)*map.height+visit.row)*map.width+visit.column];
    if (actor.owner==cells.player && cells.player>=0) shade=std::max(shade,cells.ownShadeFloor);
    // Rectangle box-selection (0x6903e8 == 3, 0x4fa39c..0x4fa3db): AABB overlap
    // adds +32 to local_e4 before damage/bias/clamp/quantize, cascading to all
    // derived rows while suppressing enemy hover red palette 2.
    bool boxHit=false;
    if (source.boxSelectRect && style.aliveOrRaiseDead && spriteBounds) {
        const auto& layer=actor.layers.front();
        if (const auto bounds=spriteBounds(layer.animation.resource,*layer.animation.fixedFrame)) {
            const auto& rect=*source.boxSelectRect;
            const auto x0=std::int64_t(x)-bounds->originX;
            const auto y0=std::int64_t(y)-bounds->originY;
            const auto x1=x0+bounds->width;
            const auto y1=y0+bounds->height;
            if (x0<rect.right && x1>=rect.left && y0<rect.bottom && y1>=rect.top) {
                shade+=32;
                boxHit=true;
            }
        }
    }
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
    // The picker adjusts the queued body after light quantization (suppressed in box-select mode 3).
    const auto queuedShade=quantize(int(bodyShade));
    const auto secondaryShade=style.resetSecondaryShade
        ? quantize(int(std::int16_t(shade))) : queuedShade;
    const auto finalShade=(!source.boxSelectRect && style.pointerHit)
        ? std::min(127,queuedShade+32) : queuedShade;
    // SM09 native-owned visual history ring (0051fa60): record pre-jitter body pose
    // keyed by (slot, generation) without double-rotating on same-tick recomposition.
    SceneVisualHistorySlot* historySlot=nullptr;
    if (history) {
        auto& slot=(*history)[actor.identity.slot];
        if (slot.generation!=actor.identity.generation) {
            slot=SceneVisualHistorySlot{};
            slot.generation=actor.identity.generation;
        }
        if (!slot.hasTick || slot.lastTick!=source.tick) {
            slot.entries[2]=slot.entries[1];
            slot.entries[1]=slot.entries[0];
            slot.entries[0]={x,y,style.historyFrameOverride.value_or(*actor.layers.front().animation.fixedFrame),true};
            slot.lastTick=source.tick;
            slot.hasTick=true;
        }
        historySlot=&slot;
    }
    const int preJitterY=y;
    // Levitate vertical screen-Y jitter (0x4fa522..0x4fa55f): executes after picking
    // and visual history recording, shifting body/secondary/shadow/overlays upward.
    if (style.levitateJitter && rng) {
        const auto jitter=(rng->next()&0x7fffffffu)%10u;
        if (jitter<4u) {
            y=checkedInt(std::int64_t(y)-int(jitter));
            anchorY-=int(jitter);
        }
    }
    const unsigned basePalette=style.paletteIndex?style.paletteIndex:(style.bluePalette?1u:0u);
    const unsigned bodyPalette=(!source.boxSelectRect && !boxHit && style.pointerHit &&
                                actor.owner!=cells.player)?2u:basePalette;
    {
        SceneCreatureCellDraw bodyRow{index,style.kind,x,y,reconstruction::spriteDepthKey(depth,view),finalShade};
        bodyRow.isBody=true;
        bodyRow.preJitterY=preJitterY;
        bodyRow.rasterClipOffset=clipOffset;
        bodyRow.paletteIndex=bodyPalette;
        bodyRow.waterSinkDelta=style.waterSinkDelta;
        bodyRow.allowTwoPass=true;
        rows.push_back(bodyRow);
    }
    for (unsigned k=0;k<style.secondaryKinds.size();++k) {
        const int kind=style.secondaryKinds[k];
        if (kind==-1) continue;
        if (!isSupportedCreaturePrinter(kind))
            throw std::invalid_argument("Unsupported secondary creature printer " + std::to_string(kind));
        auto wave=depth;
        wave.priority=checkedInt(std::int64_t(priority)+7+k);
        SceneCreatureCellDraw secRow{index,kind,x,y,reconstruction::spriteDepthKey(wave,view),secondaryShade};
        secRow.rasterClipOffset=clipOffset;
        secRow.paletteIndex=basePalette;
        secRow.waterSinkDelta=style.waterSinkDelta;
        secRow.allowTwoPass=true;
        rows.push_back(secRow);
    }
    if (style.shadowKind==1) {
        auto shadow=depth;
        shadow.priority=checkedInt(std::int64_t(priority)+3);
        SceneCreatureCellDraw shadowRow{index,1,x,checkedInt(std::int64_t(y)+shadowOffset(map,catalog,visit,actor)),
            reconstruction::spriteDepthKey(shadow,view),quantize(shade)};
        shadowRow.rasterClipOffset=clipOffset;
        rows.push_back(shadowRow);
    }
    // SM09 afterimage attachments (004fa849..004fa9bc + 0051faa0).
    if (historySlot && style.visual && style.visual->haste && !cells.suppressAfterimages) {
        for (unsigned k=0;k<3;++k) {
            const auto& entry=historySlot->entries[k];
            if (!entry.valid) break;
            const int kind=(actor.type==13 || style.visual->flag8c) ? 3 : (k==0 ? 5 : (k==1 ? 4 : 3));
            auto afterDepth=depth;
            afterDepth.priority=checkedInt(std::int64_t(priority)+6+k);
            SceneCreatureCellDraw row{index,kind,entry.x,entry.y,
                reconstruction::spriteDepthKey(afterDepth,view),secondaryShade};
            row.bodyFrameOverride=entry.frame;
            row.isAfterimage=true;
            row.rasterClipOffset=clipOffset;
            row.paletteIndex=basePalette;
            row.waterSinkDelta=style.waterSinkDelta;
            row.allowTwoPass=true;
            rows.push_back(row);
        }
    }
    const auto emitOverlays=[&](bool afterOwner) {
        if (style.overlays.empty()) return;
        const int ovShade=quantize(shade+32);
        for (const auto& ov:style.overlays) {
            if (ov.afterOwner!=afterOwner) continue;
            auto ovDepth=depth;
            ovDepth.priority=checkedInt((ov.noWrap?std::int64_t(0):std::int64_t(wrap))+ov.priorityDelta);
            const int ox=checkedInt(anchorX+ov.offsetX);
            const int oy=checkedInt(anchorY+ov.offsetY);
            SceneCreatureCellDraw row{index,ov.kind,ox,oy,reconstruction::spriteDepthKey(ovDepth,view),ovShade};
            row.bodyFrameOverride=ov.frame;
            row.overlayResource=ov.resource;
            rows.push_back(row);
            if (ov.emitShadow) {
                SceneCreatureCellDraw srow{index,1,ox,checkedInt(std::int64_t(oy)+shadowOffset(map,catalog,visit,actor)),
                    reconstruction::spriteDepthKey(ovDepth,view),ovShade};
                srow.bodyFrameOverride=ov.frame;
                srow.overlayResource=ov.resource;
                rows.push_back(srow);
            }
        }
    };
    const auto emitOwnerIcon=[&] {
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
            reconstruction::spriteDepthKey(iconDepth,view),quantize(shade+32),frame});
    };
    emitOverlays(false);
    emitOwnerIcon();
    emitOverlays(true);
    // SM09 target corner markers (004fb602..004fb840), selection corners + task
    // icon (004fb84c..004fbc50), and post-queue vertical health bar (0058f7d0/0058f890).
    if (style.visual && style.visual->secondaryAttachment) {
        const auto& vis=*style.visual;
        const auto baseX=anchorX+vis.secondaryAttachment->x;
        const auto baseY=anchorY+vis.secondaryAttachment->y;
        const bool selected=vis.selected || (style.ownerIcon && style.ownerIcon->selected);
        const auto emitMarker=[&](std::uint32_t rawFrame,std::int64_t mx,std::int64_t my) {
            if (!cells.ownerIcons || !cells.ownerIcons->frames) return;
            const auto frame=rawFrame<cells.ownerIcons->frames?rawFrame:0u;
            auto markerDepth=depth;
            markerDepth.priority=checkedInt(std::int64_t(wrap)+5000);
            rows.push_back({index,31,checkedInt(mx),checkedInt(my),
                reconstruction::spriteDepthKey(markerDepth,view),0,frame});
        };
        if (vis.targeted) {
            for (unsigned k=0;k<4;++k)
                emitMarker(k+4u,baseX+vis.corners[k].x,baseY+vis.corners[k].y);
        }
        if (selected) {
            std::uint32_t base=12u;
            if (cells.player>=0) {
                if (actor.owner==cells.player) base=actor.width==2?8u:0u;
                else if (vis.allied) base=34u;
            }
            emitMarker(base,baseX+vis.corners[0].x,baseY+vis.corners[0].y);
            emitMarker(base+1u,baseX+vis.corners[1].x,baseY+vis.corners[1].y);
            if (vis.task>=0)
                emitMarker(std::uint32_t(vis.task)+16u,baseX+vis.corners[1].x,baseY+vis.corners[1].y);
            if (bars && vis.healthBar) {
                const auto& hb=*vis.healthBar;
                if (hb.width<2 || hb.width>64 || hb.height<2 || hb.height>64 || hb.fill>hb.height-2)
                    throw std::invalid_argument("Creature vertical health bar geometry");
                bars->push_back({index,checkedInt(baseX+vis.corners[1].x+2),
                    checkedInt(baseY+vis.corners[1].y),hb});
            }
            emitMarker(base+2u,baseX+vis.corners[2].x,baseY+vis.corners[2].y);
            emitMarker(base+3u,baseX+vis.corners[3].x,baseY+vis.corners[3].y);
        }
    }
}
}

std::vector<SceneCreatureCellDraw> planCreatureCellDraws(
        const SceneSourceSnapshot& source,const assets::MapAsset& map,const assets::TerrainCatalog& catalog,
        const std::vector<reconstruction::TerrainVisit>& visits,const reconstruction::TerrainCamera& camera,
        SceneVisualHistory* history,std::vector<SceneVerticalBarDraw>* bars,
        reconstruction::Kind8Random* rng,const SceneSpriteBoundsLookup& spriteBounds) {
    if (!source.creatureCells) return {};
    const auto* pubLight=source.effectivePublishedLight();
    if (camera.view>3 || !pubLight || !source.terrainPlayer)
        throw std::invalid_argument("Creature cell draw requires a valid World publication");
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
    if (history) {
        for (auto it=history->begin();it!=history->end();) {
            const auto found=slots.find(it->first);
            if (found==slots.end() || source.entities[found->second].identity.generation!=it->second.generation)
                it=history->erase(it);
            else ++it;
        }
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
    terrain.forceVisible=pubLight->forceVisible;
    std::set<std::size_t> newlyOccupied;
    std::vector<SceneCreatureCellDraw> rows;
    for (std::size_t i=0;i<visits.size();++i) {
        const auto& visit=visits[i];
        const auto& tile=map.cells.at(visit.cell);
        const auto emit=[&](std::uint32_t slot,int extra,int& wrap) {
            if (!cells.fog || cells.player<0 || visible.count(slot)) {
                const auto first=rows.size();
                appendCreature(rows,slots.at(slot),source,map,catalog,visit,camera.view,extra,wrap,
                    history,bars,rng,spriteBounds);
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
            if (((tile.flags10&1) || (!newlyOccupied.empty() && newlyOccupied.count(visit.cell))) &&
                (!blocked || primary.creatureDraw->airborne>=1))
                emit(primary.identity.slot,0,wrap);
        }
        if (!secondary.empty() && (tile.flags10&0x2000) && camera.mode==1 && terrain.player>=(tile.flags8&3)) {
            const auto at=secondary.find(visit.cell);
            if (at==secondary.end()) continue;
            int extra=-2;
            for (auto slot:at->second) emit(slot,extra++,wrap);
        }
    }
    return rows;
}
}
