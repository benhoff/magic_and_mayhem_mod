/* Private original-game review of guarded World visual selectors and placement. */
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
enum Exercise { BASELINE, COMBAT, RECTANGULAR_SEAM, SIDEWAYS_LANDING };
static enum Exercise exercise;
static int forced, seam, trail;
static u32 combat_target, combat_health;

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

static u32 landing_column(u32 map,u32 x,u32 y,u8** flags) {
    const u32 width=word(map+4),height=word(map+8),layers=word(map+12),base=word(map+0x4c);
    if (!base || width>128 || height>128 || layers>32 || x>=width || y>=height) return 0;
    for (u32 z=0;z<layers;++z) {
        const u32 flag=base+((z*height+y)*width+x)*12+11;
        if (!span(flag,1)) return 0;
        flags[z]=(u8*)flag;
    }
    return layers;
}

static u32 __attribute__((thiscall)) placement_hook(u32 map,u32 slot,u32 descriptor,u32* x,u32* y,u32* z) {
    const u32 before[]={*x,*y,*z};
    const u32 incoming=GetLastError();
    u8* flags[32];
    u8 saved[32];
    const u32 layers=exercise==SIDEWAYS_LANDING && map==0x6c5490?landing_column(map,*x,*y,flags):0;
    /* The original passability predicate at 0x4f3472 rejects flag 0x4000.
       Apply it to the candidate column only while the original search runs. */
    for (u32 layer=0;layer<layers;++layer) {
        saved[layer]=*flags[layer];
        *flags[layer]|=0x40;
    }
    SetLastError(incoming);
    const u32 result=((Placement)0x4f5230)(map,slot,descriptor,x,y,z);
    const u32 error=GetLastError(), after[]={*x,*y,*z};
    for (u32 layer=0;layer<layers;++layer) *flags[layer]=saved[layer];
    if (layers) {
        const u32 blocked[]={layers,0,0};
        matches(8,slot,1,before,blocked);
    }
    matches(4,slot,result!=0,before,after);
    SetLastError(error);
    return result;
}

static void review_cached_combat(u32 hero,u32 foe,u32 tick) {
    if (!hero || !foe || tick<9) return;
    const u32 health=word(foe+0xe4);
    if (combat_target) {
        if (foe==combat_target && health<combat_health) {
            const u32 a[]={combat_health,word(hero),word(foe)};
            const u32 b[]={word(hero+0x5fc),health,word(foe)};
            matches(9,word(foe),1,a,b);
            combat_health=health;
        }
        return;
    }
    if (!health || word(foe+0x618) || word(hero+0x668)) return;
    // Supply an adjacent cached opponent. The original service decides whether
    // to engage, chooses the action and advances combat on its normal clock.
    const u32 destination=hero+0x96b;
    const u32 saved[]={word(destination),word(destination+4),word(destination+8)};
    for (u32 i=0;i<3;++i) store(destination+4*i,word(foe+8+4*i));
    store(hero+0x6a4,word(foe)+1);
    const u32 outcome=((TickStage)0x516d60)(hero);
    for (u32 i=0;i<3;++i) store(destination+4*i,saved[i]);
    if (outcome && word(hero+0x5fc)==20 && word(hero+0x6a8)==word(foe)) {
        combat_target=foe;
        combat_health=health;
        const u32 a[]={word(hero),word(foe),health}, b[]={outcome,20,word(hero+0x6a8)};
        matches(10,word(hero),1,a,b);
    }
}

static u32 __attribute__((thiscall)) tick_stage(u32 game) {
    const u32 result=((TickStage)0x564b40)(game), error=GetLastError();
    const u32 count=word(0x6def5c),pool=word(0x6def58),tick=word(0x6c4830);
    u32 hero=0,foe=0,guard=0,brownie=0;
    if (exercise==RECTANGULAR_SEAM && tick==1) {
        const u32 dimensions[]={word(0x6c5494),word(0x6c5498),word(0x6c549c)};
        matches(11,0,1,dimensions,dimensions);
    }
    if (tick>=7 && tick<160 && count<=256 && pool) {
        for (u32 i=0;i<count;++i) {
            const u32 actor=pool+i*0xe4bu;
            if (!actor_record(actor) || !word(actor+0xe4)) continue;
            const u32 family=word(actor+0xa8),x=word(actor+8),y=word(actor+12),z=word(actor+16);
            if (family==5 && word(actor+0x174)==0) hero=actor;
            if (family==10 && word(actor+0x174)==1) foe=actor;
            if (family==10 && x==5 && y==70 && z==4) guard=actor;
            if (family==1 && word(actor+0x108) && !word(actor+0x618) && z>4) brownie=actor;
            if (!seam && (exercise==BASELINE || exercise==RECTANGULAR_SEAM) &&
                family==10 && x==0 && y==68 && word(actor+0x174)==0) {
                seam=1;
                const u32 last=word(0x6c5494)-1;
                if (exercise==RECTANGULAR_SEAM && word(0x689930+0x25)==0x6c5490)
                    ((Move)0x4f7a00)(0x689930,2,y,4);
                ((Move)0x50fae0)(actor,last,y,4);
                const u32 a[]={0,y,4},b[]={last,y,4};
                matches(5,i,1,a,b);
            }
        }
        if (hero && ((!trail && exercise==BASELINE) || exercise==COMBAT)) {
            trail=1;
            ((Trail)0x51fb10)(hero,1);
        }
        if (exercise==COMBAT) review_cached_combat(hero,foe,tick);
        if (!forced && brownie && (exercise==BASELINE || exercise==SIDEWAYS_LANDING)) {
            forced=1;
            if (guard) {
                const u32 home[]={5,70,4};
                ((Move)0x509630)(guard,word(brownie+8),word(brownie+12),4);
                const u32 blocked[]={word(guard+8),word(guard+12),word(guard+16)};
                matches(7,word(guard),1,home,blocked);
            }
            ((Expire)0x520e70)(brownie);
            const u32 a[]={word(brownie+8),word(brownie+12),word(brownie+16)};
            const u32 b[]={word(brownie+0x108),word(brownie+0x5ec),word(brownie+0x5fc)};
            matches(6,word(brownie),1,a,b);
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
    char exercise_name[24];
    const u32 exercise_length=GetEnvironmentVariableA("MNM_SPECIAL_VISUAL_EXERCISE",exercise_name,sizeof exercise_name);
    if (exercise_length==6 && exercise_name[0]=='c') exercise=COMBAT;
    if (exercise_length==16 && exercise_name[0]=='r') exercise=RECTANGULAR_SEAM;
    if (exercise_length==16 && exercise_name[0]=='s') exercise=SIDEWAYS_LANDING;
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
