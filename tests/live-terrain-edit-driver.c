/* Private PE32 test only. Request one original cell reset from its normal
 * engine thread after World reaches a populated map. The observed mutation
 * still runs the original 004eb8a0 implementation. This DLL is never staged
 * by the player. */
#include "../runtime/shadow/win32_min.h"

typedef u32 (__attribute__((thiscall)) *Call)(void*);
typedef u32 (__attribute__((thiscall)) *View)(void*,void*);
static char witness_path[1024];
static int attempted;
static int transition_fixture, panned;
static int body_fixture;
static u32 flight_view;
static View original_view;

typedef struct {u8* actor; u32 x,y;} BodyPose;

static u32 word(const void* p) {
    const u8* b=p;
    return (u32)b[0] | (u32)b[1]<<8 | (u32)b[2]<<16 | (u32)b[3]<<24;
}
static u32 half(const u8* p) {
    return (u32)p[0] | (u32)p[1]<<8;
}
static void put(void* p,u32 value) {
    u8* bytes=p;
    for (u32 i=0;i<4;++i) bytes[i]=(u8)(value>>(8*i));
}

/* The sight trace reads the original visibility words. Fixture orders use the game services. */
static HANDLE wraith_trace;
static u32 wraith_records, wraith_last_tick=0xffffffffu;
__attribute__((used)) static u32 wraith_body_target;

static int wraith_readable(u32 address,u32 length) {
    u32 region[7];
    return address && VirtualQuery((void*)address,region,sizeof region)==sizeof region &&
        region[4]==0x1000 && !(region[5]&0x101) && length<=region[3] &&
        address>=region[0] && address-region[0]<=region[3]-length;
}
static const u8* wraith_actor(u32 address) {
    const u32 pool=word((void*)0x6def58), count=word((void*)0x6def5c);
    if (!pool || address<pool || (address-pool)%0xe4bu) return 0;
    const u32 slot=(address-pool)/0xe4bu;
    if (slot>=count || slot>=256 || !wraith_readable(address,0xe4b)) return 0;
    const u8* actor=(const u8*)address;
    return word(actor)==slot && word(actor+4) && word(actor+0xa8)==13?actor:0;
}

static void wraith_record(const u8* actor,u32 ordinal) {
    if (!wraith_trace || wraith_records>=4096 || !actor) return;
    const u32 viewer=word((void*)0x644520);
    const u32 words[]={
        word((void*)0x6c4830),word(actor),ordinal,word(actor+0x174),viewer,
        word(actor+8),word(actor+12),word(actor+16),word(actor+0x8c),
        viewer<8?word(actor+0x24+viewer*4):0,word(actor+0xe4),word((void*)0x5e1404),
    };
    u32 written;
    if (WriteFile(wraith_trace,words,sizeof words,&written,0) && written==sizeof words)
        ++wraith_records;
    else {
        CloseHandle(wraith_trace);
        wraith_trace=0;
    }
}

__attribute__((used)) static void wraith_body(u32 queue,u32 address) {
    const u32 error=GetLastError();
    if (queue==0x689930u+0x229u)
        wraith_record(wraith_actor(address),word((void*)(queue+8)));
    SetLastError(error);
}
__attribute__((naked)) static void wraith_body_entry(void) {
    __asm__("pushl %ecx\n\t"
            "movl 92(%esp), %eax\n\t"
            "pushl %eax\n\t"
            "pushl %ecx\n\t"
            "call _wraith_body\n\t"
            "addl $8, %esp\n\t"
            "popl %ecx\n\t"
            "jmp *_wraith_body_target");
}
static void install_wraith_probe(void) {
    u8* site=(void*)0x4fa61d;
    const u32 target=(u32)site+5+word(site+1);
    u32 region[7],protection,unused;
    const void* dll=GetModuleHandleA("MnmTerrainHandoff.dll");
    if (site[0]!=0xe8 || !dll ||
        VirtualQuery((void*)target,region,sizeof region)!=sizeof region ||
        (void*)region[1]!=dll || !VirtualProtect(site,5,0x40,&protection)) return;
    wraith_body_target=target;
    put(site+1,(u32)&wraith_body_entry-(u32)site-5);
    if (!FlushInstructionCache(GetCurrentProcess(),site,5) ||
        !VirtualProtect(site,5,protection,&unused)) {
        put(site+1,target-(u32)site-5);
        FlushInstructionCache(GetCurrentProcess(),site,5);
        VirtualProtect(site,5,protection,&unused);
        wraith_body_target=0;
    }
}
typedef void (__attribute__((thiscall)) *MoveActor)(void*,u32,u32,u32);
static int wraith_motion;
static u32 wraith_steps;

static void update_wraith_fixture(void) {
    const u32 tick=word((void*)0x6c4830),pool=word((void*)0x6def58),count=word((void*)0x6def5c);
    if (!pool || pool>0xffffffffu-256u*0xe4bu || !tick || tick>18 || count>256) return;
    for (u32 slot=0;slot<count;++slot) {
        const u32 address=pool+slot*0xe4bu;
        if (!wraith_readable(address,0xe4b)) continue;
        u8* actor=(void*)address;
        if (!word(actor+4) || !word(actor+0xe4) || word(actor+0x174)!=0) continue;
        if (word(actor+0xa8)==22) {
            if (!(wraith_steps&1u)) {
                ((MoveActor)0x509630)(actor,34,69,4);
                wraith_steps|=1u;
            }
            if (tick>=9 && !(wraith_steps&2u)) {
                ((MoveActor)0x509630)(actor,9,9+60,4);
                wraith_steps|=2u;
            }
            if (tick>=16 && !(wraith_steps&4u)) {
                ((MoveActor)0x509630)(actor,34,69,4);
                wraith_steps|=4u;
            }
        } else if (word(actor+0xa8)==13 && tick>=7 && !(wraith_steps&8u) &&
                   word(actor+8)==9 && word(actor+12)==66) {
            ((MoveActor)0x50fae0)(actor,8,66,4);
            wraith_steps|=8u;
        }
    }
}

static void wraith_snapshot(void) {
    const u32 tick=word((void*)0x6c4830), pool=word((void*)0x6def58), count=word((void*)0x6def5c);
    if (tick==wraith_last_tick || !pool || pool>0xffffffffu-256u*0xe4bu) return;
    wraith_last_tick=tick;
    for (u32 i=0;i<count && i<256;++i)
        wraith_record(wraith_actor(pool+i*0xe4bu),0xffffffffu);
}

static void bring_together(const BodyPose* left,const BodyPose* right,u32 span) {
    if (!left->actor || !right->actor) return;
    put(left->actor+20,word(left->actor+8)*32+span-1);
    put(left->actor+24,word(left->actor+12)*32);
    put(right->actor+20,word(right->actor+8)*32);
    put(right->actor+24,word(right->actor+12)*32+span-1);
}

/* Keep the allocated bodies on their original tiles. Move each pair's fine
 * poses toward adjacent corners and exercise the Crocodile depth cases for
 * this draw. Restore these fields before returning to simulation. */
static u8* stage_body_poses(BodyPose* poses) {
    const u32 pool=word((void*)0x6def58), count=word((void*)0x6def5c);
    if (!pool || pool>0xffffffffu-256u*0xe4bu) return 0;
    u8* crocodile=0;
    for (u32 i=0;i<count && i<256;++i) {
        const u32 address=pool+i*0xe4bu;
        u32 region[7];
        if (VirtualQuery((void*)address,region,sizeof region)!=sizeof region ||
            region[4]!=0x1000 || (region[5]&0x101) || !(region[5]&0xcc) ||
            region[0]>address || region[3]<0x60cu || address-region[0]>region[3]-0x60cu)
            continue;
        u8* actor=(u8*)address;
        if (!word(actor+4) || word(actor)!=i || word(actor+16)!=4) continue;
        const u32 type=word(actor+0xa8), x=word(actor+8), y=word(actor+12);
        if (type==10 && x==7 && y==67)
            poses[0]=(BodyPose){actor,word(actor+20),word(actor+24)};
        if (type==14 && x==8 && y==66)
            poses[1]=(BodyPose){actor,word(actor+20),word(actor+24)};
        if (type==2 && x==6 && y==63)
            poses[2]=(BodyPose){actor,word(actor+20),word(actor+24)};
        if (type==7 && x==8 && y==61)
            poses[3]=(BodyPose){actor,word(actor+20),word(actor+24)};
        if (type==17 && x==12 && y==68) crocodile=actor;
    }
    bring_together(&poses[0],&poses[1],32);
    bring_together(&poses[2],&poses[3],64);
    return crocodile;
}
static void witness(u32 ordinal,u32 before,u32 after) {
    HANDLE file=CreateFileA(witness_path,0x40000000,1,0,1,0x80,0);
    if (file==(HANDLE)-1) return;
    const u32 words[]={ordinal,before,after,word((void*)0x6c4830)};
    u32 written;
    WriteFile(file,words,sizeof(words),&written,0);
    CloseHandle(file);
}
static void request_reset(void) {
    const u32 w=word((void*)0x6c5494), h=word((void*)0x6c5498), z=word((void*)0x6c549c);
    const u32 base=word((void*)0x6c54dc);
    if (w<8 || w>128 || h<8 || h>128 || z<4 || z>32 || !base ||
        word((void*)0x6c54a0)!=w*h || word((void*)0x6c54a4)!=w*h*z) return;
    const u32 intercepted=0x46f4c9+word((void*)0x46f4c5);
    u32 region[7];
    if (*(const u8*)0x46f4c4!=0xe8 ||
        !GetModuleHandleA("MnmTerrainHandoff.dll") ||
        VirtualQuery((const void*)intercepted,region,sizeof(region))!=sizeof(region) ||
        (void*)region[1]!=GetModuleHandleA("MnmTerrainHandoff.dll")) return;
    for (u32 layer=2; layer+1<z; ++layer)
        for (u32 y=2; y+2<h; ++y)
            for (u32 x=2; x+2<w; ++x) {
                const u32 ordinal=(layer*h+y)*w+x;
                u8* cell=(u8*)(base+ordinal*12);
                const u32 kind=half(cell);
                if (!kind || half(cell+2)!=0xffff || half(cell+4)!=0xffff ||
                    half(cell+6)!=0xffff || (half(cell+10)&0x200b)) continue;
                attempted=1;
                ((Call)intercepted)(cell);
                witness(ordinal,kind,half(cell));
                return;
            }
}
static u32 __attribute__((fastcall)) view(void* receiver,void* unused,void* viewport) {
    (void)unused;
    BodyPose poses[4]={0};
    u8* crocodile=0;
    u32 facing=0;
    const u32 tick=word((void*)0x6c4830);
    if (body_fixture && tick>=1 && tick<=7) {
        const u32 error=GetLastError();
        crocodile=stage_body_poses(poses);
        if (crocodile) {
            const u32 depth_facings[]={0,6,7,3};
            facing=word(crocodile+0x608);
            put(crocodile+0x608,depth_facings[(tick-1)/2]);
        }
        SetLastError(error);
    }
    const int occlusion_fixture=transition_fixture && tick==85;
    u32 player=0,force=0;
    if (occlusion_fixture) {
        /* Use the viewer and force-visible input of the retained Forest pan.
         * The subsequent original visibility pass computes which rows hide. */
        player=word((const u8*)receiver+0x65);
        force=word((const void*)0x5e41b0);
        put((u8*)receiver+0x65,2);
        put((void*)0x5e41b0,1);
    }
    const u32 result=original_view(receiver,viewport);
    const u32 error=GetLastError();
    if (occlusion_fixture) {
        put((u8*)receiver+0x65,player);
        put((void*)0x5e41b0,force);
    }
    for (u32 i=0;i<4;++i) if (poses[i].actor) {
        put(poses[i].actor+20,poses[i].x);
        put(poses[i].actor+24,poses[i].y);
    }
    if (crocodile) put(crocodile+0x608,facing);
    SetLastError(error);
    return result;
}

static void install_view_fixture(void) {
    u8* site=(void*)0x4fd112;
    const u32 target=(u32)site+5+word(site+1);
    const void* terrain=GetModuleHandleA("MnmTerrainHandoff.dll");
    u32 region[7],protection,unused;
    if (site[0]!=0xe8 || !terrain ||
        VirtualQuery((void*)target,region,sizeof region)!=sizeof region ||
        (void*)region[1]!=terrain || !VirtualProtect(site,5,0x40,&protection))
        return;
    original_view=(View)target;
    put(site+1,(u32)&view-(u32)site-5);
    if (!FlushInstructionCache(GetCurrentProcess(),site,5) ||
        !VirtualProtect(site,5,protection,&unused)) {
        put(site+1,target-(u32)site-5);
        FlushInstructionCache(GetCurrentProcess(),site,5);
        VirtualProtect(site,5,protection,&unused);
        original_view=0;
    }
}

static u32 __attribute__((fastcall)) world(void* receiver,void* unused) {
    (void)unused;
    if ((body_fixture || transition_fixture) && !original_view) {
        const u32 error=GetLastError();
        install_view_fixture();
        SetLastError(error);
    }
    const u32 entry_error=GetLastError();
    if (wraith_trace && !wraith_body_target) install_wraith_probe();
    if (wraith_trace && receiver==(void*)0x6cbb78) {
        if (wraith_motion) update_wraith_fixture();
        wraith_snapshot();
    }
    SetLastError(entry_error);
    const u32 result=((Call)0x4724c0)(receiver);
    const u32 error=GetLastError();
    if (receiver==(void*)0x6cbb78 && word((void*)0x6c4830)>=2) {
        const u32 tick=word((void*)0x6c4830);
        u8* camera=(void*)0x689930;
        if (transition_fixture && word(camera+0x21)==0x6c5490 && word(camera+0x31)==0) {
            typedef void (__attribute__((thiscall)) *Scroll)(void*,int,int);
            const Scroll scroll=(Scroll)0x4f7c60;
            if (!panned && tick>=68 && tick<74) {
                scroll(camera,-256,-256);
                panned=1;
            }
            if (panned==1 && tick==84) {
                scroll(camera,96,96);
                panned=2;
            }
        }
        if (!attempted && (!transition_fixture || (panned && tick>=74))) request_reset();
        /* Ask the active original camera to turn after World has initialized.
         * The ordinary queued tail refreshes animations and minimap state. */
        const u32 current=word(camera+0x31);
        if (flight_view && word(camera+0x21)==0x6c5490 && current<4 &&
            current!=flight_view && !word(camera+0x221) && !word(camera+0x225))
            put(camera+(flight_view==3?0x225:0x221),1);
    }
    SetLastError(error);
    return result;
}
__declspec(dllexport) void TerrainEditDriverAnchor(void) {}
int WIN DllMain(void* instance,u32 reason,void* reserved) {
    (void)instance; (void)reserved;
    if (reason==0 && wraith_trace) CloseHandle(wraith_trace);
    if (reason!=1) return 1;
    char probe_path[1024];
    const u32 probe_length=GetEnvironmentVariableA("MNM_WRAITH_FIXTURE_TRACE",probe_path,sizeof probe_path);
    if (probe_length && probe_length<sizeof probe_path) {
        wraith_trace=CreateFileA(probe_path,0x40000000,1,0,1,0x80,0);
        if (wraith_trace==(HANDLE)-1) return 0;
    }
    char motion_mode[2];
    wraith_motion=wraith_trace &&
        GetEnvironmentVariableA("MNM_WRAITH_FIXTURE_MOTION",motion_mode,sizeof motion_mode)==1 &&
        motion_mode[0]=='1';
    char body_mode[2];
    body_fixture=GetEnvironmentVariableA("MNM_TERRAIN_BODY_FIXTURE_POSE",body_mode,sizeof body_mode)==1
        && body_mode[0]=='1';
    char view_mode[2];
    if (GetEnvironmentVariableA("MNM_TERRAIN_FLIGHT_FIXTURE_VIEW",view_mode,sizeof view_mode)==1 &&
        view_mode[0]>='1' && view_mode[0]<='3') flight_view=(u32)(view_mode[0]-'0');
    char transition[2];
    transition_fixture=GetEnvironmentVariableA("MNM_TERRAIN_EDIT_FIXTURE_TRANSITION",transition,sizeof transition)==1 &&
        transition[0]=='1';
    const u32 length=GetEnvironmentVariableA("MNM_TERRAIN_EDIT_FIXTURE_RESULT",witness_path,sizeof(witness_path));
    u8* site=(void*)0x46b7de;
    if (!length || length>=sizeof(witness_path) || GetModuleHandleA(0)!=(void*)0x400000 ||
        site[0]!=0xe8 || word(site+1)!=0x6cdd) return 0;
    u32 old,unused;
    if (!VirtualProtect(site,5,0x40,&old)) return 0;
    const u32 relative=(u32)&world-0x46b7e3;
    for (u32 i=0; i<4; ++i) site[i+1]=(u8)(relative>>(8*i));
    FlushInstructionCache(GetCurrentProcess(),site,5);
    return VirtualProtect(site,5,old,&unused);
}
