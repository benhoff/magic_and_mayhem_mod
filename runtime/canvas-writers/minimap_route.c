#include "minimap_route.h"
MnmMapResolve mnm_map_resolve;
MnmMapTerrainWriter mnm_map_terrain_writer;
MnmPixelStore16 mnm_map_store;
MnmMapRelease mnm_map_release;
uintptr_t mnm_map_original[MNM_MAP_SITES],mnm_map_resume[MNM_MAP_SITES];
const uintptr_t mnm_map_camera_done[4]={0x552b41,0x552f14,0x5532e4,0x5536b4};
uint32_t mnm_map_native[MNM_MAP_SITES],mnm_map_forwarded[MNM_MAP_SITES];
static uint32_t add_flags(uint32_t a,uint32_t n,uint32_t flags){
 uint32_t r=a+n,p=r&255,out=0;p^=p>>4;p^=p>>2;p^=p>>1;
 if(!(p&1))out|=4;if(r<a)out|=1;if((a^n^r)&16)out|=16;
 if(!r)out|=64;if(r&0x80000000u)out|=128;if((~(a^n)&(a^r))&0x80000000u)out|=0x800;
 return (flags&~0x8d5u)|out;
}
void (*mnm_map_notice)(unsigned,int);
int mnm_map_route(uint32_t *r,unsigned kind){
 if(kind>=MNM_MAP_SITES)return 0;
 struct MnmPixelPlane p={0},history={0};struct MnmMinimapTerrain t={0};struct MnmMinimapView v={0};struct MnmMinimapCamera c={0};uint32_t a[8]={0},returned=0;int ok=0;
 if(!mnm_map_resolve || !mnm_map_resolve(r,kind,&p,&history,&t,&v,&c,a))goto done;
 if(kind==MNM_MAP_TERRAIN)
  ok=mnm_map_terrain_writer?mnm_map_terrain_writer(&p,&history,&t):
      mnm_minimap_terrain_with_store(&p,&history,&t,mnm_map_store);
 else if(kind==MNM_MAP_CELL){
  if(a[7]){
   returned=(a[1]+(a[3]?2:1))*p.stride+a[0]+(a[3]?2:0);
   ok=1;
  }else ok=mnm_minimap_cell_at_with_store(&p,(int32_t)a[0],(int32_t)a[1],(uint16_t)a[2],a[3],&returned,mnm_map_store);
  if(ok){r[7]=(uint32_t)(uintptr_t)p.pixels+returned*2;r[6]=p.stride;r[5]=(r[5]&0xffff0000u)|a[2];
   const uint32_t before=(uint32_t)(uintptr_t)p.pixels+((a[1]+(a[3]?1:0))*p.stride+a[0])*2;
   r[8]=add_flags(before,2,r[8]);}
 }else if(kind==MNM_MAP_CREATURE)ok=a[7] || mnm_minimap_creature_with_store(&p,(int32_t)a[0],(int32_t)a[1],(uint16_t)r[1],mnm_map_store);
 else {
  ok=a[7] || mnm_minimap_camera_with_store(&p,&v,&c,mnm_map_store);
  if(ok && !a[7]){const int swapped=v.orientation==1 || v.orientation==2;
   const int32_t first=(swapped?v.realm_height:v.realm_width)/2,second=(swapped?v.realm_width:v.realm_height)/2,dy=c.directions[7];
   r[6]=(uint32_t)((first+second)/2-1-dy*(c.viewport_height/64)+(dy<0));
   r[5]=r[1]+0x6141;}
 }
done:
 if(mnm_map_release)mnm_map_release(&t);
 if(ok)++mnm_map_native[kind];else ++mnm_map_forwarded[kind];if(mnm_map_notice)mnm_map_notice(kind,ok);
 if(ok && kind>=MNM_MAP_CAMERA0 && a[7])return MNM_MAP_COMPOSED_CAMERA;
 return ok?MNM_MAP_RESUME:MNM_MAP_FORWARD;
}
