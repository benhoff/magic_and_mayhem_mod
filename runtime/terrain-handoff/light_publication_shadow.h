#include "../../protocols/include/mnm/light_publication_shadow_v2.h"

static u32* lighting_session_shadow;

static void open_light_publication_shadow(void) {
    char flag[2], path[2048];
    if (GetEnvironmentVariableA("MNM_LIGHT_PUBLICATION_SHADOW",flag,sizeof(flag))!=1 ||
        flag[0]!='1') return;
    const u32 length=GetEnvironmentVariableA("MNM_LIGHT_SESSION_FILE",path,sizeof(path));
    if (!length || length>=sizeof(path)) return;
    HANDLE file=CreateFileA(path,0xc0000000,3,0,3,0x80,0);
    if (file==(HANDLE)-1) return;
    HANDLE mapping=GetFileSize(file,0)==MNM_LIGHT_SESSION_BYTES?
        CreateFileMappingA(file,0,4,0,MNM_LIGHT_SESSION_BYTES,0):0;
    CloseHandle(file);
    if (!mapping) return;
    u32* session=MapViewOfFile(mapping,2,0,0,MNM_LIGHT_SESSION_BYTES);
    CloseHandle(mapping);
    if (!session) return;
    const u32* shadow=(const u32*)((const u8*)session+MNM_LPS_OFFSET);
    if (!same((const u8*)session,(const u8*)MNM_LIGHT_DELTA_MAGIC,8) ||
        session[MNM_LS_VERSION]!=MNM_LIGHT_DELTA_VERSION ||
        session[MNM_LS_CAPACITY]!=MNM_LIGHT_V1_MAX_BYTES || session[MNM_LS_TRACE] ||
        session[MNM_LS_MODE]!=1 || shadow[0]!=MNM_LPS_MAGIC) {
        UnmapViewOfFile(session);
        return;
    }
    lighting_session_shadow=session;
}

static void observe_light_publication(const Grid* grid,u32 tick,u32 serial,const u8* field,u32 consumer) {
    if (!lighting_session_shadow) return;
    u32* shadow=(u32*)((u8*)lighting_session_shadow+MNM_LPS_OFFSET);
    const u32 count=shadow[MNM_LPS_COUNT];
    if (count>=MNM_LPS_RECORDS) {
        if (shadow[MNM_LPS_DROPPED]!=0xffffffffu) ++shadow[MNM_LPS_DROPPED];
        return;
    }
    const u32 extent=grid->plane*((grid->layers+1)/2);
    const u32 result=mnm_lps_check(lighting_session_shadow,shadow,tick,grid->width,grid->height,
                                   grid->layers,field,extent);
    u32* row=(u32*)((u8*)shadow+MNM_LPS_JOURNAL)+count*MNM_LPS_WORDS;
    row[0]=generation; row[1]=tick; row[2]=grid->width; row[3]=grid->height; row[4]=grid->layers;
    row[5]=result==MNM_LPS_UNAVAILABLE?0:shadow[MNM_LPS_SEQUENCE];
    row[6]=result==MNM_LPS_UNAVAILABLE?0:shadow[MNM_LPS_GENERATION];
    row[7]=result==MNM_LPS_UNAVAILABLE?0:shadow[MNM_LPS_TICK];
    row[8]=shadow[MNM_LPS_ACCEPTED]; row[9]=result; row[10]=serial;
    row[11]=lighting_session_shadow[MNM_LS_PHASE]; row[12]=consumer;
    __atomic_store_n(shadow+MNM_LPS_COUNT,count+1,__ATOMIC_RELEASE);
}
