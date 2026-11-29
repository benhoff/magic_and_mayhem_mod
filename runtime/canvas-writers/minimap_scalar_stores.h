/* Optional fixed-build pure WORD-store splices. All geometry, clipping,
 * iteration and ordering remain original. Private alias ownership stays in
 * NativeDrawCpuStoreV1. Ordinary storage retains its exact WORD store. */
struct MnmScalarSite {u32 at,base,index,scale,value;void(*entry)(void);};
extern void mnm_scalar_0(void);
extern void mnm_scalar_1(void);
extern void mnm_scalar_2(void);
extern void mnm_scalar_3(void);
extern void mnm_scalar_4(void);
extern void mnm_scalar_5(void);
extern void mnm_scalar_6(void);
extern void mnm_scalar_7(void);
extern void mnm_scalar_8(void);
extern void mnm_scalar_9(void);
extern void mnm_scalar_10(void);
extern void mnm_scalar_11(void);
static u32 scalar_installed;
static u8* scalar_code;
#ifdef MNM_MINIMAP_WRITER_SELFTEST
static u32 scalar_handled[12],scalar_forwarded[12];
#define SCALAR_COUNT(name,id) (++scalar_##name[id])
#else
#define SCALAR_COUNT(name,id) ((void)(id))
#endif
static const struct MnmScalarSite scalar_sites[12]={
 {0x5564d8,7,2,2,5,mnm_scalar_0},
 {0x55650b,7,2,2,5,mnm_scalar_1},
 {0x556547,7,4,2,5,mnm_scalar_2},
 {0x556576,5,7,2,4,mnm_scalar_3},
 {0x556684,5,2,1,7,mnm_scalar_4},
 {0x5566b2,5,4,1,7,mnm_scalar_5},
 {0x5566e9,5,4,1,2,mnm_scalar_6},
 {0x556709,5,7,1,4,mnm_scalar_7},
 {0x556764,7,2,1,5,mnm_scalar_8},
 {0x556792,7,5,1,4,mnm_scalar_9},
 {0x5567c9,5,4,1,2,mnm_scalar_10},
 {0x5567e9,5,4,1,7,mnm_scalar_11},
};
void mnm_map_scalar_store(const u32* r,u32 id){
 u32 error=GetLastError();if(id>=12)ExitProcess(124);
 const struct MnmScalarSite* s=scalar_sites+id;
 u16* target=(u16*)(r[s->base]+r[s->index]*s->scale);u16 value=(u16)r[s->value];
#ifndef MNM_MINIMAP_WRITER_SELFTEST
 if(map_compare_base)map_compare_write((u32)target-(u32)map_compare_base,value);
#endif
 i32 result=cpu_store?cpu_store(target,value,2):1;
 if(!result)SCALAR_COUNT(handled,id);
 else if(result==1){*target=value;SCALAR_COUNT(forwarded,id);}
 else ExitProcess(124);
 SetLastError(error);
}
struct MnmScalarEdit {u32 offset,old_bytes,new_bytes,kind,argument,target;};
static const struct MnmScalarEdit scalar_edits[]={
 {0x6f,0x2,0x6,0x2,0x6,0x5563fe},
 {0x80,0x2,0x6,0x2,0xd,0x556413},
 {0xa2,0x2,0x6,0x2,0x6,0x556431},
 {0xb3,0x2,0x6,0x2,0xd,0x556446},
 {0xcd,0x2,0x6,0x2,0x4,0x556479},
 {0xd0,0x2,0x6,0x2,0x4,0x556463},
 {0xd3,0x2,0x6,0x2,0x5,0x556485},
 {0xe1,0x2,0x5,0x1,0x0,0x556485},
 {0xf7,0x2,0x5,0x1,0x0,0x556485},
 {0x142,0x2,0x6,0x2,0xd,0x5564dc},
 {0x158,0x4,0x5,0x0,0x0,0x0},
 {0x177,0x2,0x6,0x2,0xd,0x55650f},
 {0x18b,0x4,0x5,0x0,0x1,0x0},
 {0x1b3,0x2,0x6,0x2,0xd,0x55654f},
 {0x1c7,0x4,0x5,0x0,0x2,0x0},
 {0x1e2,0x2,0x6,0x2,0xd,0x55657c},
 {0x1f6,0x4,0x5,0x0,0x3,0x0},
 {0x1fa,0x2,0x5,0x1,0x0,0x556580},
 {0x206,0x6,0x6,0x2,0xe,0x5567fd},
 {0x275,0x2,0x6,0x2,0xd,0x55662d},
 {0x2b7,0x6,0x6,0x2,0xf,0x5567ed},
 {0x2ee,0x2,0x6,0x2,0xd,0x55668c},
 {0x304,0x4,0x5,0x0,0x4,0x0},
 {0x31b,0x2,0x6,0x2,0xd,0x5566b6},
 {0x332,0x4,0x5,0x0,0x5,0x0},
 {0x355,0x2,0x6,0x2,0xd,0x5566f1},
 {0x369,0x4,0x5,0x0,0x6,0x0},
 {0x375,0x2,0x6,0x2,0xd,0x55670d},
 {0x389,0x4,0x5,0x0,0x7,0x0},
 {0x397,0x6,0x6,0x2,0xd,0x5567fd},
 {0x3ce,0x2,0x6,0x2,0xd,0x55676c},
 {0x3e4,0x4,0x5,0x0,0x8,0x0},
 {0x3fb,0x2,0x6,0x2,0xd,0x556796},
 {0x412,0x4,0x5,0x0,0x9,0x0},
 {0x435,0x2,0x6,0x2,0xd,0x5567d1},
 {0x449,0x4,0x5,0x0,0xa,0x0},
 {0x455,0x2,0x6,0x2,0xd,0x5567ed},
 {0x469,0x4,0x5,0x0,0xb,0x0},
 {0x477,0x6,0x6,0x2,0xc,0x5565ae},
};
static u32 scalar_offset(u32 original){
 u32 at=original;for(u32 i=0;i<sizeof(scalar_edits)/sizeof(*scalar_edits);++i){const struct MnmScalarEdit* e=scalar_edits+i;if(e->offset<original)at+=e->new_bytes-e->old_bytes;}return at;
}
static int scalar_install(void){
 if(scalar_installed)return 1;
 char flag[2];u32 n=GetEnvironmentVariableA("MNM_MINIMAP_SCALAR_STORES",flag,2);
 if(n==1&&flag[0]=='0')return 1;
 if(n&&(n!=1||flag[0]!='1'))return 0;
 if(!cpu_store)return n?0:1;
 const u32 original=0x556380,bytes=1159,expected=0xefe1c5d0;
 if(!span(original,bytes,0))return 0;
 u32 hash=0x811c9dc5;for(u32 i=0;i<bytes;++i)hash=(hash^((const u8*)original)[i])*0x1000193;
 if(hash!=expected)return 0;
 u32 size=scalar_offset(bytes);if(size>4096)return 0;
 u8* clone=VirtualAlloc(0,4096,0x3000,0x40);if(!clone)return 0;
 u32 old=0,out=0;
 for(u32 i=0;i<sizeof(scalar_edits)/sizeof(*scalar_edits);++i){const struct MnmScalarEdit* e=scalar_edits+i;
  while(old<e->offset)clone[out++]=((const u8*)original)[old++];
  if(out!=scalar_offset(old))ExitProcess(124);
  u32 target=e->kind==0?(u32)scalar_sites[e->argument].entry:e->target;
  if(e->kind&&target>=original&&target<original+bytes)target=(u32)clone+scalar_offset(target-original);
  if(e->kind==2){clone[out]=0x0f;clone[out+1]=0x80|e->argument;*(u32*)(clone+out+2)=target-(u32)(clone+out+6);}
  else {clone[out]=e->kind==1?0xe9:0xe8;*(u32*)(clone+out+1)=target-(u32)(clone+out+5);}
  out+=e->new_bytes;old+=e->old_bytes;
 }
 while(old<bytes)clone[out++]=((const u8*)original)[old++];
 if(out!=size)ExitProcess(124);
 u32 previous,ignored;if(!VirtualProtect(clone,4096,0x20,&previous)||!FlushInstructionCache(GetCurrentProcess(),clone,4096))return 0;
 /* The seven-byte prologue has no internal target. Other original entries
  * remain untouched; only this function entry redirects to its leaf clone. */
 if(!VirtualProtect((void*)original,7,0x40,&previous))return 0;
 jump((u8*)original,clone,7);
 if(!VirtualProtect((void*)original,7,previous,&ignored)||!FlushInstructionCache(GetCurrentProcess(),(void*)original,7))ExitProcess(123);
 scalar_code=clone;scalar_installed=1;return 1;
}
#ifdef MNM_MINIMAP_WRITER_SELFTEST
__declspec(dllexport) int MinimapScalarInstallForTest(CpuStore service){cpu_store=service;return scalar_install();}
__declspec(dllexport) u32 MinimapScalarCloneForTest(void){return (u32)scalar_code;}
__declspec(dllexport) u32 MinimapScalarCountForTest(u32 id,u32 handled){return id<12?(handled?scalar_handled[id]:scalar_forwarded[id]):0;}
#endif
