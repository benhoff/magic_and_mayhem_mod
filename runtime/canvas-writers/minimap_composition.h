#include "../../reconstruction/rendering/minimap_ping.h"

/* Snapshot at the terrain splice, after the outer update has prepared origins
 * and acquired the destination, before any of the selected pixel passes. */
extern void mnm_map_composition_enter(void), mnm_map_composition_end(void);
extern void mnm_map_composition_creatures(void), mnm_map_composition_pings(void);
uintptr_t mnm_map_composition_start=0x555c42;
uintptr_t mnm_map_composition_resume=0x555de9;
static u32 map_outer_object, map_composed_object, map_request_object, map_request_writes;
static int map_admission;
static const u8 map_composition_enter_bytes[]={0x8b,0x86,0xa4,0,0,0};
uintptr_t mnm_map_creatures_original=0x553850, mnm_map_creatures_resume=0x555c6e;
uintptr_t mnm_map_pings_resume=0x555cb8, mnm_map_pings_done=0x555cf6;
static const u8 map_composition_creatures_bytes[]={0xe8,0xe2,0xdb,0xff,0xff};
static const u8 map_composition_pings_bytes[]={0x8b,0xbe,0x96,0x65,0,0};
static const u8 map_composition_phase_bytes[]={0x8b,0x8e,0x8e,0x65,0,0};
static const u8 map_camera_done_bytes[]={0x5f,0x5e,0x5d,0x5b,0x83,0xc4,0x28,0xc3};
static const u8 map_composition_end_bytes[]={0xa1,0xe4,0x49,0x6a,0,0x8b,0x96,0xbe,0,0,0};

void mnm_map_composition_begin(u32 object){map_outer_object=object;map_composed_object=0;}
void mnm_map_composition_clear(void){map_outer_object=map_composed_object=0;}
int mnm_map_pings_composed(u32 object){
 return object && object==map_composed_object;
}

int mnm_map_creatures_composed(u32 object){
 if(!object || object!=map_composed_object)return 0;
 /* The original list walker refreshes the grid dimensions even for an
  * empty list. The committed batch already resolved every visible marker. */
 *(u32*)(object+0x6199)=word(0x6c5494);
 *(u32*)(object+0x619d)=word(0x6c5498);
 return 1;
}

static i32 map_wrap(i32 n, i32 size){
 i32 value=n%size;
 return value<0?value+size:value;
}

static void map_project(const struct MnmMinimapTerrain* t,const u32* packet,
 i32 x,i32 y,i32* column,i32* row){
 i32 u=map_wrap(x+(i32)(t->width/2)-(i32)t->center_x,(i32)t->width);
 i32 v=map_wrap(y+(i32)(t->height/2)-(i32)t->center_y,(i32)t->height);
 const i32 old=u,rw=(i32)packet[MNM_MAP_ROTATION_WIDTH],rh=(i32)packet[MNM_MAP_ROTATION_HEIGHT];
 if(t->orientation==1){u=v;v=rw-old;}
 else if(t->orientation==2){u=rw-u;v=rh-v;}
 else if(t->orientation==3){u=rh-v;v=old;}
 *column=u-v;
 *row=(u+v)/2;
}

struct MapRows{
 const struct MnmPixelPlane* plane;
 u32 rows,origin_x,origin_y,writes;
};

static int map_bind_row(const struct MapRows* binding,i32 row){
 const struct MnmPixelPlane* p=binding->plane;
 const i32 py=(i32)binding->origin_y+row;
 if(py<0 || (u32)py>=p->height)return 0;
 const long long at=(long long)binding->rows+row*4;
 const long long expected=(long long)(u32)p->pixels+((long long)py*p->stride+binding->origin_x)*2;
 return at>0 && at<=0xffffffffll && expected>0 && expected<=0xffffffffll &&
        span((u32)at,4,0) && word((u32)at)==(u32)expected;
}

static int map_check_row(void* context,i32 x,i32 row){
 struct MapRows* binding=context;
 const i32 px=(i32)binding->origin_x+x;
 if(px<0 || (u32)px>=binding->plane->width || !map_bind_row(binding,row))return 0;
 ++binding->writes;
 return 1;
}

static int map_bind_interior_ping(struct MapRows* binding,i32 x,i32 y,i32 phase,i32 radius){
 const u32 count=mnm_minimap_ping_interior_count(x,y,phase,radius);
 const i32 px=(i32)binding->origin_x+x, half=phase/2;
 if(!count || px-phase<0 || (u32)(px+phase)>=binding->plane->width)return 0;
 for(i32 row=y-half;row<=y+half;++row)
  if(!map_bind_row(binding,row))return 0;
 binding->writes+=count;
 return 1;
}

static int map_snapshot_overlays(u32* packet,const struct MnmPixelPlane* p,
 const struct MnmMinimapTerrain* t,u32 object,int fog,const MnmPublishedLightSource* light){
 if(object!=map_outer_object)return -2;
 if(!span(object,0x65bf,0) || t->orientation>3 || t->center_x>=t->width || t->center_y>=t->height ||
    t->width!=word(0x6c5494) || t->height!=word(0x6c5498))return -1;
 /* This is the actual dispatch at 0x555c3c, including case 2's alias. */
 static const u8 outline_views[]={0,2,0,1};
 packet[MNM_MAP_OUTLINE_VIEW]=outline_views[t->orientation];
 const u32 rect=word(0x6c482c);
 if(!span(rect,16,0))return -3;
 const long long vw=(long long)(i32)word(rect+8)-(i32)word(rect);
 const long long vh=(long long)(i32)word(rect+12)-(i32)word(rect+4);
 const u32 rw=word(object+0x103),rh=word(object+0x107);
 const u32 ox=word(object+0xf7),oy=word(object+0xfb);
 if(vw<0 || vw>8192 || vh<0 || vh>8192 || rw>256 || rh>256 ||
    ox>=p->stride || oy>=p->height)return -3;
 packet[MNM_MAP_ROTATION_WIDTH]=rw;packet[MNM_MAP_ROTATION_HEIGHT]=rh;
 packet[MNM_MAP_VIEWPORT_WIDTH]=(u32)vw;packet[MNM_MAP_VIEWPORT_HEIGHT]=(u32)vh;
 packet[MNM_MAP_ORIGIN_X]=ox;packet[MNM_MAP_ORIGIN_Y]=oy;
 for(u32 i=0;i<8;++i)packet[MNM_MAP_OUTLINE_DIRECTIONS+i]=word(object+0x6121+i*4);
 for(u32 i=0;i<9;++i)packet[MNM_MAP_COMPOSITION_HEADER_WORDS+i]=*(const u16*)(object+0xcb+i*2);

 const u32 markers=word(object+0x6119);
 if(markers>MNM_MAP_COMPOSITION_MAX_MARKERS)return -4;
 const int flash=word(object+0x6141)!=0;
 u32 writes=t->width*t->height+32;
 const u32 border=!word(object+0x6207);
 packet[MNM_MAP_COMPOSITION_BORDER]=border;
 if(border)writes+=4*(rw/2+rh/2+1);
 for(u32 i=0;i<markers;++i){
  const u32 entry=object+0x10d+(flash?i:markers-1-i)*18;
  const u32 x=word(entry),y=word(entry+4);
  if(x>=t->width || y>=t->height)return -4;
  u32 palette=8;
  if(!word(entry+8)){
   if(x>=100 || y>=100)return -4;
   palette=*(const u16*)(object+0x12f9+(x*100+y)*2);
   if(palette>=9)return -4;
  }
  const u32 ring=flash && word(entry+12);
  u32* target=packet+MNM_MAP_COMPOSITION_MARKERS+i*4;
  target[0]=x;target[1]=y;target[2]=palette;target[3]=ring;
  writes+=ring?8:4;
 }
 const u32 begin=word(object+0x614d),end=word(object+0x6151);
 struct MapRows rows={p,word(object+0xf3),ox,oy,0};
 if(end<begin || (end-begin)%12 || (end-begin)/12>MNM_MAP_COMPOSITION_MAX_CREATURES ||
    (end!=begin && !span(begin,end-begin,0)))return -5;
 const u32 creatures=(end-begin)/12,origin=word(0x6c5c5c);
 struct MinimapRegion region={0};
 for(u32 i=0;i<creatures;++i){
  const u32 entry=begin+i*12,x=word(entry),y=word(entry+4),z=word(entry+8)/2;
  if(x>=t->width || y>=t->height || y>=128 || z>=32)return -5;
  u32 sample=0;
  if(light){
   if(z>=(light->layers+1)/2 || origin!=(u32)light->original ||
      word(0x6cb942+y*4)!=y*t->width || word(0x6cb8c2+z*4)!=z*t->width*t->height)return -5;
   sample=z;
  }else if(fog){
   const u32 state=origin+word(0x6cb942+y*4)+word(0x6cb8c2+z*4)+x;
   if(state-(u32)p->pixels<p->stride*p->height*2 || !minimap_fog_readable(state,&region))return -5;
   sample=*(const u8*)state;
  }
  i32 column,row;
  map_project(t,packet,(i32)x,(i32)y,&column,&row);
  const u32 bound=map_check_row(&rows,column,row)?MNM_MAP_CREATURE_ROW_BOUND:0;
  u32* target=packet+MNM_MAP_COMPOSITION_CREATURES+i*3;
  target[0]=x;target[1]=y;target[2]=sample|bound;
 }
 // The original clears cell-marker state before this outer ping list.
 const u32 ping_begin=word(object+0x65b7),ping_end=word(object+0x65bb);
 if(ping_end<ping_begin || (ping_end-ping_begin)%8 ||
    (ping_end-ping_begin)/8>MNM_MAP_COMPOSITION_MAX_PINGS ||
    (ping_end!=ping_begin && !span(ping_begin,ping_end-ping_begin,0)))return -9;
 const u32 pings=(ping_end-ping_begin)/8;
 packet[MNM_MAP_COMPOSITION_PING_COUNT]=pings;
 packet[MNM_MAP_COMPOSITION_PING_PHASE]=packet[MNM_MAP_COMPOSITION_PING_RADIUS]=0;
 if(pings){
  const u32 phase=word(object+0x65af);
  const long long diameter=(long long)(i32)word(object+0x1d)-(i32)word(object+0x15);
  if(phase>15 || diameter<0 || diameter>512)return -9;
  const i32 radius=(i32)(diameter/2);
  packet[MNM_MAP_COMPOSITION_PING_PHASE]=phase;
  packet[MNM_MAP_COMPOSITION_PING_RADIUS]=(u32)radius;
  rows.writes=0;
  for(u32 i=0;i<pings;++i){
   const i32 x=(i32)word(ping_begin+i*8),y=(i32)word(ping_begin+i*8+4);
   if(x<-4096 || x>4096 || y<-4096 || y>4096)return -9;
   i32 column,row;
   map_project(t,packet,x,y,&column,&row);
   if(!map_bind_interior_ping(&rows,column,row,(i32)phase,radius) &&
      !mnm_minimap_ping(column,row,(i32)phase,radius,map_check_row,&rows))return -9;
   u32* target=packet+MNM_MAP_COMPOSITION_PINGS+i*2;
   target[0]=(u32)column;target[1]=(u32)row;
  }
  writes+=rows.writes;
 }
 if(writes>MNM_MAP_MAX_CELLS)return -7;
 packet[MNM_MAP_MARKER_COUNTS]=markers | creatures<<16;
 map_request_writes=writes;
 return 1;
}
