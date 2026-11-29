/* Snapshot at the terrain splice, after the outer update has prepared origins
 * and acquired the destination, before any of the selected pixel passes. */
extern void mnm_map_composition_enter(void),mnm_map_composition_end(void);
uintptr_t mnm_map_composition_start=0x555c42;
uintptr_t mnm_map_composition_resume=0x555de9;
static u32 map_outer_object, map_composed_object, map_request_object, map_request_writes;
static int map_admission;
static const u8 map_composition_enter_bytes[]={0x8b,0x86,0xa4,0,0,0};
static const u8 map_composition_end_bytes[]={0xa1,0xe4,0x49,0x6a,0,0x8b,0x96,0xbe,0,0,0};

void mnm_map_composition_begin(u32 object){map_outer_object=object;}
void mnm_map_composition_clear(void){map_outer_object=map_composed_object=0;}

static int map_creature_row(const struct MnmPixelPlane* p,const struct MnmMinimapTerrain* t,
 const u32* packet,u32 rows,u32 x,u32 y){
 i32 u=(i32)((x+t->width+t->width/2-t->center_x)%t->width);
 i32 v=(i32)((y+t->height+t->height/2-t->center_y)%t->height);
 const i32 old=u,rw=(i32)packet[MNM_MAP_ROTATION_WIDTH],rh=(i32)packet[MNM_MAP_ROTATION_HEIGHT];
 if(t->orientation==1){u=v;v=rw-old;}
 else if(t->orientation==2){u=rw-u;v=rh-v;}
 else if(t->orientation==3){u=rh-v;v=old;}
 const i32 row=(u+v)/2;
 const long long at=(long long)rows+row*4;
 const long long expected=(long long)(u32)p->pixels+
     (((long long)packet[MNM_MAP_ORIGIN_Y]+row)*p->stride+packet[MNM_MAP_ORIGIN_X])*2;
 return at>0 && at<=0xffffffffll && expected>0 && expected<=0xffffffffll &&
        span((u32)at,4,0) && word((u32)at)==(u32)expected;
}

static int map_snapshot_overlays(u32* packet,const struct MnmPixelPlane* p,
 const struct MnmMinimapTerrain* t,u32 object){
 if(object!=map_outer_object)return -2;
 if(!span(object,0x65bf,0) || t->orientation>3 || t->center_x>=t->width || t->center_y>=t->height ||
    t->width!=word(0x6c5494) || t->height!=word(0x6c5498))return -1;
 if(!word(object+0x6207))return -8;
 if(word(object+0x65b7)!=word(object+0x65bb))return -9;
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
 const u32 begin=word(object+0x614d),end=word(object+0x6151),rows=word(object+0xf3);
 if(end<begin || (end-begin)%12 || (end-begin)/12>MNM_MAP_COMPOSITION_MAX_CREATURES ||
    (end!=begin && !span(begin,end-begin,0)))return -5;
 const u32 creatures=(end-begin)/12,fog=word(0x5e1404),origin=word(0x6c5c5c);
 const i32 concealed=(i32)word(0x5e18f0);
 struct MinimapRegion region={0};
 for(u32 i=0;i<creatures;++i){
  const u32 entry=begin+i*12,x=word(entry),y=word(entry+4),z=word(entry+8)/2;
  if(x>=t->width || y>=t->height || y>=128 || z>=32)return -5;
  u32 hidden=0;
  if(fog){
   const u32 state=origin+word(0x6cb942+y*4)+word(0x6cb8c2+z*4)+x;
   if(!minimap_fog_readable(state,&region))return -5;
   hidden=(i32)*(const signed char*)state==concealed;
  }
  if(!hidden){
   if(!map_creature_row(p,t,packet,rows,x,y))return -6;
   writes+=13;
  }
  u32* target=packet+MNM_MAP_COMPOSITION_CREATURES+i*3;
  target[0]=x;target[1]=y;target[2]=hidden;
 }
 if(writes>MNM_MAP_MAX_CELLS)return -7;
 packet[MNM_MAP_MARKER_COUNTS]=markers | creatures<<16;
 map_request_writes=writes;
 return 1;
}
