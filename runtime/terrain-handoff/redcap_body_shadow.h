/* Included by world_snapshot.h after WorldSnapshot and its state. */
#include "../../protocols/include/mnm/ordinary_body_shadow_v4.h"
#include "../../protocols/include/mnm/ordinary_body_cache_v2.h"

static HANDLE redcap_trace;
static u32 body_shadow_families;
static u8* redcap_cache;
typedef struct {const u8* frames; u32 count;} BodyFamily;
static BodyFamily body_families[MNM_OBC_MAX_FAMILIES];
static u32 redcap_installed;
static u32 redcap_count, redcap_loss;
static u32 redcap_rows[MNM_RBS_MAX_BODIES][MNM_OBS4_ROW/4], redcap_live[MNM_OBS4_ROW/4];

/* Exclude the embedded palette pointer from the version-4 SPR frame bytes. */
static u32 redcap_frame_checksum(const u8* data,u32 size) {
    u32 hash=2166136261u;
    for (u32 i=0;i<size;++i) hash=(hash^(i>=28 && i<32?0:data[i]))*16777619u;
    return hash;
}

static u32* redcap_prepare(void* queue,const u32* args,u32 actor,int* observed) {
    const WorldSnapshot* frame=&world_snapshot;
    const u32 pool=word((void*)0x6def58), capacity=word((void*)0x6def5c);
    if (!pool || actor<pool || actor>0xffffffffu-0xe4bu) return 0;
    const u32 slot=(actor-pool)/0xe4bu;
    if (slot>=capacity || slot>=256 || pool+slot*0xe4bu!=actor) return 0;
    const u32 family=word((void*)(actor+0xa8));
    if (family>=MNM_OBC_MAX_FAMILIES) return 0;
    const int flying_family=family==4 || family==6 || family==12 || family==15 || family==18;
    const int shadow=redcap_trace && frame->capture && frame->traversing &&
        !redcap_loss && (body_shadow_families&(1u<<family)) && (u32)queue==frame->receiver+WORLD_QUEUE;
    if ((!shadow && !body_families[family].frames) || !owner || GetCurrentThreadId()!=owner ||
        (u32)queue<WORLD_QUEUE || args[8]!=0 || !readable(actor,0xe4b) ||
        !word((void*)(actor+4)) || !word((void*)(actor+0xe4)) ||
        word((void*)(actor+0x855)) ||
        (word((void*)(actor+0x798)) && word((void*)(actor+0xa0))!=1)) return 0;
    const u32 action=word((void*)(actor+0x5fc));
    if (action==10 || action==20) return 0;
    const u32 motion=word((void*)(actor+0x618)), motion_variant=word((void*)(actor+0x610));
    const u32 airborne=flying_family?word((void*)(actor+0x108)):0;
    const u32 behavior=flying_family?word((void*)(actor+0x5ec)):0;
    const int flight=airborne==1 && behavior==2 && action==2 && motion==1 && !motion_variant;
    if (!flight && ((motion && !motion_variant) ||
                    (flying_family && (airborne || behavior==16 || motion)))) return 0;
    if (word((void*)actor)!=slot) return 0;
    const u32 type=word((void*)(actor+0xac)), display=word((void*)(actor+0xb4));
    const u32 resource=word((void*)(actor+0xcc));
    if (!readable(type,12) ||
        !readable(display,44) || word((void*)display) ||
        !readable(resource,0x114)) return 0;
    const u32 width=word((void*)(type+8)), scene=(u32)queue-WORLD_QUEUE;
    if (width!=1 && width!=2) return 0;
    if ((width==2 || flying_family) && (!readable(scene,0x35) || word((void*)(scene+0x31)))) return 0;
    const u32 facing=word((void*)(actor+0x608));
    u32 route=0, clip_layer=0;
    if (flight) {
        const u32 cursor=word((void*)(actor+0x977)), count=word((void*)(actor+0x97b));
        if (facing>=8 || count>16 || cursor>=count || word((void*)(actor+0xb57))) return 0;
        route=actor+0x97f+cursor*28;
        if (word((void*)(route+8))!=word((void*)(actor+16))) return 0;
        clip_layer=word((void*)0x6c5c80);
        if (clip_layer>=32) return 0;
    }
    const u32 sprite=word((void*)(resource+0x110));
    if (!readable(sprite,16)) return 0;
    const u32 header=word((void*)sprite), table=word((void*)(sprite+8));
    const u32 images=word((void*)(sprite+12));
    if (!readable(header,16) || word((void*)(header+8))!=4) return 0;
    const u32 bound=word((void*)(header+12)), raw_frame=word((void*)(display+4));
    const u32 number=raw_frame>bound?0:raw_frame;
    if (bound>8192 || !table || number*4>0xffffffffu-table ||
        !readable(table+number*4,4)) return 0;
    const u32 offset=word((void*)(table+number*4));
    if (!images || offset>0xffffffffu-images || images+offset!=args[0] ||
        !readable(args[0],40)) return 0;
    const u32 bytes=word((void*)args[0]);
    if (bytes<40 || bytes>128*1024 || !readable(args[0],bytes)) return 0;
    const u32 ordinal=word((u8*)queue+8);
    if (ordinal>=MNM_WT_MAX_QUEUE || ordinal>=word((u8*)queue+12)) return 0;
    if (shadow && redcap_count==MNM_RBS_MAX_BODIES) {
        redcap_loss=1;
        return 0;
    }
    *observed=shadow;
    u32* row=shadow?redcap_rows[redcap_count]:redcap_live;
    row[MNM_RBS_ORDINAL]=ordinal;
    row[MNM_RBS_ACTOR]=slot;
    row[MNM_OBS_FAMILY]=family;
    row[MNM_OBS3_WIDTH]=width;
    row[MNM_OBS3_FACING]=facing&7u;
    row[MNM_OBS4_AIR]=(u32)flight;
    row[MNM_OBS4_CLIP_LAYER]=clip_layer;
    for (u32 i=0;i<3;++i) {
        row[MNM_RBS_CELL+i]=word((void*)(actor+8+4*i));
        row[MNM_RBS_FINE+i]=word((void*)(actor+20+4*i));
        row[MNM_OBS4_ROUTE+i]=flight?word((void*)(route+4*i)):0;
    }
    row[MNM_RBS_RESIDUAL]=word((void*)(actor+0xb7b));
    row[MNM_RBS_RESIDUAL+1]=word((void*)(actor+0xb7f));
    row[MNM_RBS_ANCHOR]=word((void*)(scene+0x89));
    row[MNM_RBS_ANCHOR+1]=word((void*)(scene+0x8d));
    row[MNM_RBS_LAYER]=word((void*)(scene+0x85));
    row[MNM_RBS_SPR_FRAME]=number;
    row[MNM_RBS_SPR_BOUND]=bound;
    row[MNM_RBS_ANI_OFFSET]=word((void*)(display+8));
    row[MNM_RBS_ANI_OFFSET+1]=word((void*)(display+12));
    row[MNM_RBS_SPR_BYTES]=bytes;
    row[MNM_RBS_SPR_CHECKSUM]=redcap_frame_checksum((const u8*)args[0],bytes);
    row[MNM_RBS_PRIORITY]=args[6];
    return row;
}

static int redcap_write_span(u32 address,u32 bytes) {
    u32 region[7];
    return address && VirtualQuery((void*)address,region,sizeof region)==sizeof region &&
        region[4]==0x1000 && !(region[5]&0x101) && (region[5]&0xcc) &&
        region[0]<=address && bytes<=region[3] && address-region[0]<=region[3]-bytes;
}

static int redcap_native_append(void* queue,const u32* args,const u32* row,u32* result) {
    if (!redcap_cache || !row || word((u8*)queue+20) || args[11]) return 0;
    const int flight=row[MNM_OBS4_AIR]!=0;
    if (args[9]!=3 && args[9]!=4 && (!flight || (args[9]!=5 && args[9]!=31))) return 0;
    const u32 frame=row[MNM_RBS_SPR_FRAME], x=row[MNM_RBS_CELL], y=row[MNM_RBS_CELL+1],
        z=row[MNM_RBS_CELL+2];
    const u32 width=row[MNM_OBS3_WIDTH], family_id=row[MNM_OBS_FAMILY];
    const BodyFamily* family=&body_families[row[MNM_OBS_FAMILY]];
    if (frame>=family->count || x>=128 || y>=128 ||
        x+width>word((void*)(MAP+4)) || y+width>word((void*)(MAP+8)) ||
        z>=word((void*)(MAP+12)) || z>=32 || row[MNM_RBS_LAYER]>=32 || args[3]!=z*16) return 0;
    // Width two uses the far corner of the footprint for depth in view zero.
    u32 depth_x=(x+width-1)*32+16, depth_y=(y+width-1)*32+16;
    const u32 facing=row[MNM_OBS3_FACING];
    int dx=(int)(row[MNM_RBS_FINE]-x*32+row[MNM_RBS_RESIDUAL]);
    int dy=(int)(row[MNM_RBS_FINE+1]-y*32+row[MNM_RBS_RESIDUAL+1]);
    if (flight) {
        const u32 next_x=row[MNM_OBS4_ROUTE], next_y=row[MNM_OBS4_ROUTE+1];
        if (next_x>=128 || next_y>=128 || next_x+width>word((void*)(MAP+4)) ||
            next_y+width>word((void*)(MAP+8)) || next_x>x+1 || x>next_x+1 ||
            next_y>y+1 || y>next_y+1 ||
            (args[10]&0xffffu)!=((row[MNM_RBS_FINE+2]-16*row[MNM_OBS4_CLIP_LAYER])&0xffffu)) return 0;
        static const int step_x[]={0,-32,-32,-32,0,32,32,32};
        static const int step_y[]={32,32,0,-32,-32,-32,0,32};
        dx=(int)((u32)dx+(u32)step_x[facing]);
        dy=(int)((u32)dy+(u32)step_y[facing]);
        if (dx< -32 || dx>=(int)(width*32+32) || dy< -32 || dy>=(int)(width*32+32)) return 0;
        if (next_x>x) depth_x+=(next_x-x)*32;
        if (next_y>y) depth_y+=(next_y-y)*32;
    } else if ((u32)dx>=width*32 || (u32)dy>=width*32) return 0;
    if (width==2 && family_id==17) {
        if (facing==0 || facing==6) depth_x+=30;
        if (facing==7) {depth_x+=32;depth_y+=30;}
    }
    if (args[1]!=depth_x || args[2]!=depth_y) return 0;
    const u8* asset=family->frames+frame*8;
    if (word(asset)!=row[MNM_RBS_SPR_BYTES] ||
        word(asset+4)!=row[MNM_RBS_SPR_CHECKSUM]) return 0;
    const int sub_x=(int)((u32)dx&31), sub_y=(int)((u32)dy&31);
    const int tile_x=(dx-sub_x)/32, tile_y=(dy-sub_y)/32;
    const u8* entry=redcap_cache+MNM_OBC_HEADER+(sub_x*32+sub_y)*4;
    const int px=(short)half(entry)+32*(tile_x-tile_y);
    int py=(short)half(entry+2)+16*(tile_x+tile_y);
    // Whole tiles and the subcell table round down, while the original
    // signed half-coordinate truncates toward zero for a negative odd sum.
    if (dx+dy<0 && (dx+dy)%2) ++py;
    const u32 sx=row[MNM_RBS_ANCHOR]+(u32)px+row[MNM_RBS_ANI_OFFSET];
    const u32 sy=row[MNM_RBS_ANCHOR+1]+(u32)py+
        row[MNM_RBS_LAYER]*16-row[MNM_RBS_FINE+2]+row[MNM_RBS_ANI_OFFSET+1];
    const u32 height=z*16*82/100;
    if (sx!=args[4] || sy!=args[5] || height!=word((void*)(0x6e818c+args[3]*4))) return 0;
    const int quantum=(int)word((void*)0x5e41ac);
    if (quantum<=0) return 0;
    int shade=(short)args[7];
    if (shade!=-127) shade=shade/quantum*quantum;
    const u32 ordinal=row[MNM_RBS_ORDINAL], base=word(queue), target=word((u8*)queue+4);
    if (ordinal*36>0xffffffffu-base || target!=base+ordinal*36 ||
        target>0xffffffffu-36 || !redcap_write_span(target,36)) return 0;
    put((u8*)target,depth_x+depth_y+height+args[6]);
    put((u8*)target+4,args[0]);
    put((u8*)target+8,sx);
    put((u8*)target+12,sy);
    put((u8*)target+16,(u32)(unsigned short)shade);
    put((u8*)target+20,0);
    put((u8*)target+24,args[9]);
    put((u8*)target+28,(args[10]&0xffffu)|(args[12]<<16));
    put((void*)0x6e8db0,word((void*)0x6e8db0)+1);
    put((u8*)queue+4,target+36);
    put((u8*)queue+8,ordinal+1);
    *result=ordinal;
    return 1;
}

u32 redcap_append(void* queue,const u32* args,u32 actor) {
    const u32 incoming=GetLastError();
    int observed=0;
    u32* row=redcap_prepare(queue,args,actor,&observed);
    u32 result,outgoing=incoming;
    const int native=redcap_native_append(queue,args,row,&result);
    if (native) {
        put(redcap_cache+MNM_OBC_APPENDED,word(redcap_cache+MNM_OBC_APPENDED)+1);
    } else {
        if (redcap_cache && row)
            put(redcap_cache+MNM_OBC_FALLBACK,word(redcap_cache+MNM_OBC_FALLBACK)+1);
        SetLastError(incoming);
        result=((Append)0x4ffd30)(queue,args[0],args[1],args[2],args[3],
            args[4],args[5],args[6],args[7],args[8],args[9],args[10],args[11],args[12],args[13]);
        outgoing=GetLastError();
    }
    if (observed) {
        const u32 ordinal=row[MNM_RBS_ORDINAL];
        const u32 base=word(queue);
        if (result!=ordinal || word((u8*)queue+8)!=ordinal+1 ||
            !readable(base,(ordinal+1)*MNM_WT_QUEUE_ROW)) redcap_loss=1;
        else {
            const u8* original=(const u8*)base+ordinal*MNM_WT_QUEUE_ROW;
            row[MNM_RBS_DRAW]=word(original);
            for (u32 i=0;i<5;++i) row[MNM_RBS_DRAW+1+i]=word(original+8+4*i);
            row[MNM_RBS_NATIVE]=(u32)native;
            row[MNM_RBS_PACKED_FLAGS]=word(original+28);
            /* The owner lane is fixed zero for this ordinary body call. */
            if (row[MNM_RBS_DRAW+4]) redcap_loss=1;
            else ++redcap_count;
        }
    }
    SetLastError(outgoing);
    return result;
}

/* At the guarded CALL the actor is in the caller's local esp+0x1c,
 * beyond fourteen arguments and the saved return PC. */
__attribute__((naked)) static void redcap_body_entry(void) {
    __asm__("movl 88(%esp), %eax\n\t"
            "leal 4(%esp), %edx\n\t"
            "pushl %eax\n\t"
            "pushl %edx\n\t"
            "pushl %ecx\n\t"
            "call _redcap_append\n\t"
            "addl $12, %esp\n\t"
            "retl $56");
}

static int redcap_install(void) {
    if (redcap_installed) return 1;
    const u32 address=0x4fa61d;
    u8* site=(void*)address;
    const u32 original=0x4ffd30-address-5;
    if (!readable(address,5) || site[0]!=0xe8 || word(site+1)!=original) return 0;
    u32 protection,unused;
    if (!VirtualProtect(site,5,0x40,&protection)) return 0;
    put(site+1,(u32)redcap_body_entry-address-5);
    if (!FlushInstructionCache(GetCurrentProcess(),site,5) ||
        !VirtualProtect(site,5,protection,&unused)) {
        put(site+1,original);
        FlushInstructionCache(GetCurrentProcess(),site,5);
        VirtualProtect(site,5,protection,&unused);
        return 0;
    }
    return redcap_installed=1;
}

static u32 body_family_mask(const char* variable) {
    char text[9];
    if (GetEnvironmentVariableA(variable,text,sizeof text)!=8) return 0;
    u32 mask=0;
    for (u32 i=0;i<8;++i) {
        const char c=text[i];
        if (c>='0' && c<='9') mask=(mask<<4)|(u32)(c-'0');
        else if (c>='a' && c<='f') mask=(mask<<4)|(u32)(c-'a'+10);
        else return 0;
    }
    return mask;
}

static int read_body_families(const u8* bytes,u32 size,u32 mask) {
    if (!same(bytes,(const u8*)MNM_OBC_MAGIC,8) || word(bytes+8)!=size ||
        word(bytes+12)!=MNM_OBC_VERSION || word(bytes+16)!=MNM_OBC_BUILD ||
        word(bytes+MNM_OBC_READY) || word(bytes+MNM_OBC_APPENDED) ||
        word(bytes+MNM_OBC_FALLBACK) || word(bytes+36)) return 0;
    const u32 count=word(bytes+20);
    if (!count || count>MNM_OBC_MAX_FAMILIES) return 0;
    const u32 start=MNM_OBC_FAMILIES+count*MNM_OBC_FAMILY_BYTES;
    if (start>=size || (size-start)%8) return 0;
    const u32 frame_count=(size-start)/8;
    BodyFamily parsed[MNM_OBC_MAX_FAMILIES];
    zero((u8*)parsed,sizeof parsed);
    u32 next=0, seen=0;
    for (u32 i=0;i<count;++i) {
        const u8* entry=bytes+MNM_OBC_FAMILIES+i*MNM_OBC_FAMILY_BYTES;
        const u32 family=word(entry), first=word(entry+4), frames=word(entry+8);
        if (family>=MNM_OBC_MAX_FAMILIES || (seen&(1u<<family)) ||
            first!=next || !frames || frames>MNM_OBC_MAX_FRAMES || frames>frame_count-next)
            return 0;
        seen|=1u<<family;
        if (mask&(1u<<family)) parsed[family]=(BodyFamily){bytes+start+8*first,frames};
        next+=frames;
    }
    if (next!=frame_count || !mask || (mask&seen)!=mask || !redcap_install()) return 0;
    copy((u8*)body_families,(const u8*)parsed,sizeof parsed);
    return 1;
}

static void redcap_open_cache(const char* path) {
    const u32 mask=body_family_mask("MNM_REDCAP_BODY_FAMILIES");
    if (!mask) return;
    HANDLE file=CreateFileA(path,0xc0000000,3,0,3,0x80,0);
    if (file==(HANDLE)-1) return;
    const u32 size=GetFileSize(file,0);
    HANDLE mapping=size>=MNM_OBC_FAMILIES+MNM_OBC_FAMILY_BYTES+8 &&
        size<=MNM_OBC_FAMILIES+MNM_OBC_MAX_FAMILIES*(MNM_OBC_FAMILY_BYTES+MNM_OBC_MAX_FRAMES*8)?
        CreateFileMappingA(file,0,4,0,0,0):0;
    CloseHandle(file);
    if (!mapping) return;
    u8* bytes=MapViewOfFile(mapping,2,0,0,size);
    CloseHandle(mapping);
    if (!bytes) return;
    if (!read_body_families(bytes,size,mask)) {
        UnmapViewOfFile(bytes);
        return;
    }
    redcap_cache=bytes;
    put(bytes+MNM_OBC_READY,1);
}

static void redcap_write(const u8* world,u32 ordinal) {
    if (!redcap_trace || redcap_loss) return;
    const u32 size=MNM_RBS_HEADER+redcap_count*MNM_OBS4_ROW+MNM_RBS_TRAILER;
    u8 header[MNM_RBS_HEADER];
    copy(header,(const u8*)MNM_OBS4_MAGIC,8);
    put(header+8,size);
    put(header+12,MNM_OBS4_VERSION);
    put(header+16,MNM_RBS_BUILD);
    put(header+20,ordinal);
    const u8* map=world+MNM_WT_HEADER;
    put(header+24,word(map+MNM_TH_TICK));
    put(header+28,word(map+MNM_TH_GENERATION));
    put(header+32,word(world+MNM_WT_CAMERA));
    put(header+36,redcap_count);
    const u32 trailer[]={ordinal,size};
    u32 n=0;
    if (!WriteFile(redcap_trace,header,sizeof header,&n,0) || n!=sizeof header ||
        !WriteFile(redcap_trace,redcap_rows,redcap_count*MNM_OBS4_ROW,&n,0) || n!=redcap_count*MNM_OBS4_ROW ||
        !WriteFile(redcap_trace,trailer,sizeof trailer,&n,0) || n!=sizeof trailer) {
        CloseHandle(redcap_trace);
        redcap_trace=0;
    }
}
