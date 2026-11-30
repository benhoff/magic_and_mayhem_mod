/* Prototype for the guarded No-CD World visual selectors. */
#include "../runtime/shadow/win32_min.h"
API void* WIN GetProcAddress(HANDLE,const char*);

typedef u32 (__attribute__((thiscall)) *TickStage)(u32);
typedef void (__attribute__((thiscall)) *Move)(u32,u32,u32,u32);
typedef void (__attribute__((thiscall)) *Expire)(u32);
typedef void (__attribute__((thiscall)) *Trail)(u32,u32);
typedef u32 (__attribute__((thiscall)) *Placement)(u32,u32,u32,u32*,u32*,u32*);

typedef struct {u32 sprite,x,y;} Visual;
typedef void (__attribute__((fastcall)) *Relocate)(u32,u32*,u32*,u32*);
typedef void (__attribute__((thiscall)) *Attachment)(u32,u32,Visual*);
typedef void (__attribute__((thiscall)) *Effect)(u32,Visual*);

static HANDLE trace;
typedef u32 (*VisualCount)(u32);
static VisualCount visual_count;
static u32 trace_count, target_depth, target_attachment, target_effect;
static int forced, seam, trail;

static u32 word(u32 address) {
    const u8* bytes=(const u8*)address;
    return (u32)bytes[0]|(u32)bytes[1]<<8|(u32)bytes[2]<<16|(u32)bytes[3]<<24;
}

static void store(u32 address,u32 value) {
    u8* bytes=(u8*)address;
    for (u32 i=0;i<4;++i) bytes[i]=(u8)(value>>(8*i));
}

static int span(u32 address,u32 size) {
    u32 region[7];
    return address && VirtualQuery((void*)address,region,sizeof region)==sizeof region &&
        region[4]==0x1000 && !(region[5]&0x101) && (region[5]&0xee) && address>=region[0] &&
        size<=region[3] && address-region[0]<=region[3]-size;
}

static int actor_record(u32 actor) {
    const u32 pool=word(0x6def58), capacity=word(0x6def5c);
    if (!pool || actor<pool || (actor-pool)%0xe4bu || capacity>256 || !span(actor,0xe4b)) return 0;
    const u32 slot=(actor-pool)/0xe4bu;
    return slot<capacity && word(actor)==slot && word(actor+4);
}

static u32 count(u32 role) {
    return visual_count?visual_count(role):0;
}

static int matches(u32 role,u32 subject,int eligible,const u32 native[3],const u32 original[3]) {
    const u32 equal=native[0]==original[0] && native[1]==original[1] && native[2]==original[2];
    if (trace && trace_count<8192) {
        ++trace_count;
        const u32 words[]={role,word(0x6c4830),word(0x689961),subject,(u32)eligible,equal,
                           native[0],native[1],native[2],original[0],original[1],original[2]};
        u32 written;
        WriteFile(trace,words,sizeof words,&written,0);
    }
    return eligible && equal;
}

static void __attribute__((fastcall)) combat_hook(u32 actor,u32* x,u32* y,u32* z) {
    const u32 initial_error=GetLastError();
    u32 original[]={*x,*y,*z};
    ((Relocate)0x4eadf0)(actor,original,original+1,original+2);
    SetLastError(initial_error);
    const u32 prior=count(0);
    ((Relocate)target_depth)(actor,x,y,z);
    const u32 error=GetLastError(), actual[]={*x,*y,*z};
    matches(1,word(actor+0x5fc),count(0)!=prior,actual,original);
    SetLastError(error);
}

static void finish_visual(u32 role,u32 subject,int candidate,const Visual* variant,const Visual* stock) {
    const u32 actual[]={variant->sprite!=0,variant->x,variant->y};
    const u32 original[]={stock->sprite!=0,stock->x,stock->y};
    if (variant->sprite!=stock->sprite) {
        u32 mixed[]={!original[0],actual[1],actual[2]};
        matches(role,subject,candidate,mixed,original);
    } else {
        matches(role,subject,candidate,actual,original);
    }
}

static void __attribute__((thiscall)) attachment_hook(u32 actor,u32 index,Visual* out) {
    const u32 initial_error=GetLastError();
    Visual original={word((u32)out),0,0};
    ((Attachment)0x51faa0)(actor,index,&original);
    SetLastError(initial_error);
    const u32 prior=count(1);
    ((Attachment)target_attachment)(actor,index,out);
    const u32 error=GetLastError();
    finish_visual(2,index,count(1)!=prior,out,&original);
    SetLastError(error);
}

static void __attribute__((thiscall)) effect_hook(u32 entry,Visual* out) {
    const u32 initial_error=GetLastError();
    Visual original={0};
    ((Effect)0x487c40)(entry,&original);
    SetLastError(initial_error);
    const u32 prior=count(2);
    ((Effect)target_effect)(entry,out);
    const u32 error=GetLastError();
    finish_visual(3,word(entry+0x28),count(2)!=prior,out,&original);
    SetLastError(error);
}

static u32 __attribute__((thiscall)) placement_hook(u32 map,u32 slot,u32 descriptor,u32* x,u32* y,u32* z) {
    const u32 before[]={*x,*y,*z};
    const u32 result=((Placement)0x4f5230)(map,slot,descriptor,x,y,z);
    const u32 error=GetLastError(), after[]={*x,*y,*z};
    matches(4,slot,result!=0,before,after);
    SetLastError(error);
    return result;
}

static u32 __attribute__((thiscall)) tick_stage(u32 game) {
    const u32 result=((TickStage)0x564b40)(game), error=GetLastError();
    const u32 count=word(0x6def5c),pool=word(0x6def58),tick=word(0x6c4830);
    if (tick>=7 && tick<160 && count<=256 && pool) {
        for (u32 i=0;i<count;++i) {
            const u32 actor=pool+i*0xe4bu;
            if (!actor_record(actor) || !word(actor+0xe4)) continue;
            if (!seam && word(actor+0xa8)==10 && word(actor+8)==0 && word(actor+12)==68) {
                seam=1;
                ((Move)0x50fae0)(actor,79,68,4);
                const u32 a[]={0,68,4},b[]={79,68,4};
                matches(5,i,1,a,b);
            }
            if (!trail && word(actor+0xa8)==5) {
                trail=1;
                ((Trail)0x51fb10)(actor,1);
            }
            if (!forced && word(actor+0xa8)==1 && word(actor+0x108) &&
                !word(actor+0x618) && word(actor+16)>4) {
                forced=1;
                for (u32 peer=0;peer<count;++peer) {
                    const u32 guard=pool+peer*0xe4bu;
                    if (!actor_record(guard) || word(guard+0xa8)!=10 || !word(guard+0xe4) ||
                        word(guard+8)!=5 || word(guard+12)!=70 || word(guard+16)!=4) continue;
                    const u32 home[]={5,70,4};
                    ((Move)0x509630)(guard,word(actor+8),word(actor+12),4);
                    const u32 blocked[]={word(guard+8),word(guard+12),word(guard+16)};
                    matches(7,peer,1,home,blocked);
                    break;
                }
                ((Expire)0x520e70)(actor);
                const u32 a[]={word(actor+8),word(actor+12),word(actor+16)};
                const u32 b[]={word(actor+0x108),word(actor+0x5ec),word(actor+0x5fc)};
                matches(6,i,1,a,b);
            }
        }
    }
    SetLastError(error);
    return result;
}

typedef struct {u32 site, original, native;} CallSite;

static int install(CallSite call) {
    if (!span(call.site,5) || *(const u8*)call.site!=0xe8 ||
        word(call.site+1)!=call.original-call.site-5) return 0;
    u32 protection,unused;
    if (!VirtualProtect((void*)call.site,5,0x40,&protection)) return 0;
    store(call.site+1,call.native-call.site-5);
    if (FlushInstructionCache(GetCurrentProcess(),(void*)call.site,5) &&
        VirtualProtect((void*)call.site,5,protection,&unused)) return 1;
    store(call.site+1,call.original-call.site-5);
    FlushInstructionCache(GetCurrentProcess(),(void*)call.site,5);
    VirtualProtect((void*)call.site,5,protection,&unused);
    return 0;
}

__declspec(dllexport) void WorldSpecialVisualAnchor(void) {}

int WIN DllMain(void* instance,u32 reason,void* reserved) {
    (void)instance;
    (void)reserved;
    if (reason==0 && trace) CloseHandle(trace);
    if (reason!=1) return 1;
    if (GetModuleHandleA(0)!=(void*)0x400000) return 0;
    char path[1024];
    const u32 size=GetEnvironmentVariableA("MNM_SPECIAL_VISUAL_TRACE",path,sizeof path);
    if (size && size<sizeof path) {
        trace=CreateFileA(path,0x40000000,1,0,1,0x80,0);
        if (trace==(HANDLE)-1) return 0;
    }
    const u32 effect_site=0x4f90fbu, alternate_effect_site=0x4f93b2u,
        combat_site=0x4fa102u, attachment_site=0x4fa87eu;
    if (!span(effect_site,5) || !span(alternate_effect_site,5) ||
        !span(combat_site,5) || !span(attachment_site,5)) return 0;
    target_depth=combat_site+5+word(combat_site+1);
    target_attachment=attachment_site+5+word(attachment_site+1);
    target_effect=effect_site+5+word(effect_site+1);
    if (target_effect!=alternate_effect_site+5+word(alternate_effect_site+1)) return 0;
    const u32 originals[]={0x4eadf0,0x51faa0,0x487c40};
    const u32 targets[]={target_depth,target_attachment,target_effect};
    char mode[2];
    const int native=GetEnvironmentVariableA("MNM_SPECIAL_VISUAL_REVIEW_NATIVE",mode,sizeof mode)==1 && mode[0]=='1';
    const void* adapter=GetModuleHandleA("MnmTerrainHandoff.dll");
    if (native) {
        visual_count=(VisualCount)GetProcAddress((HANDLE)adapter,"MnmWorldSpecialVisualCount");
        if (!visual_count) return 0;
    }
    for (u32 k=0;k<3;++k) {
        u32 region[7];
        if ((native && (!adapter || !span(targets[k],1) ||
             VirtualQuery((void*)targets[k],region,sizeof region)!=sizeof region || (void*)region[1]!=adapter)) ||
            (!native && targets[k]!=originals[k])) return 0;
    }
    const CallSite calls[]={
        {combat_site,target_depth,(u32)combat_hook},
        {attachment_site,target_attachment,(u32)attachment_hook},
        {effect_site,target_effect,(u32)effect_hook},
        {alternate_effect_site,target_effect,(u32)effect_hook},
        {0x522077,0x4f5230,(u32)placement_hook},
        {0x46b915,0x564b40,(u32)tick_stage},
    };
    for (u32 i=0;i<sizeof calls/sizeof *calls;++i) if (!install(calls[i])) return 0;
    return 1;
}
