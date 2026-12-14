/* PE32 controls for the copied original leaf and the actual service thunks.
 * The source bytes are extracted from the pinned original by the Python driver. */
#include "../runtime/shadow/win32_min.h"
API HANDLE WIN LoadLibraryA(const char*);
API void* WIN GetProcAddress(HANDLE,const char*);
API int WIN ReadFile(HANDLE,void*,u32,u32*,void*);
API int WIN SetEnvironmentVariableA(const char*,const char*);
__attribute__((aligned(16))) u8 pixel_seed_fx[512],pixel_host_fx[512],pixel_after_fx[512];
__attribute__((aligned(16))) u8 pixel_host_x87[108],pixel_seed_x87[108];
u32 pixel_pending;u16 pixel_unmasked_cw=0x37e;
u32 pixel_saved_sp,pixel_object,pixel_argc=4,pixel_function,pixel_seed_flags,pixel_seed_stack=1;
u32 pixel_args[4],pixel_gpr[8],pixel_after_flags;
void mnm_pixel_probe(void);
#define PIXEL_BYTES (256u*512u)
static u8 *pixels,*alias,*expected;
static volatile u8 original_mapping[0x300000];
static u8 object[0x6200],object_before[0x6200];static u32 row_pointers[256];
static u8 expected_fx[512];static u32 expected_gpr[8],expected_flags,mode,cases,calls,guards;
static const unsigned long long fp_values[8]={0x3ff0000000000000ull,0x4000000000000000ull,0x4010000000000000ull,0x4020000000000000ull,0x4030000000000000ull,0x4040000000000000ull,0x4050000000000000ull,0x4060000000000000ull};
static void copy_bytes(void* d,const void* s,u32 n){u8* out=d;const u8* in=s;for(u32 i=0;i<n;++i)out[i]=in[i];}
static int equal(const void* a,const void* b,u32 n){const u8* x=a;const u8* y=b;for(u32 i=0;i<n;++i)if(x[i]!=y[i])return 0;return 1;}
static void field(u32 offset,u32 value){copy_bytes(object+offset,&value,4);}
static void report(u32 code){
 char path[2048];u32 n=GetEnvironmentVariableA("MNM_SCALAR_TEST_OUTPUT",path,sizeof(path));
 if(n&&n<sizeof(path)){HANDLE f=CreateFileA(path,0x40000000,1,0,2,0x80,0);u32 h[8]={0x534d4e4d,1,code,cases,calls,guards,0,0},wrote=0;if(f!=(HANDLE)-1){WriteFile(f,h,sizeof(h),&wrote,0);if(code==29){WriteFile(f,expected_fx,512,&wrote,0);WriteFile(f,pixel_after_fx,512,&wrote,0);}CloseHandle(f);}}
 ExitProcess(code);
}
#define CHECK(x,c) do{if(!(x))report(c);}while(0)
static i32 WIN store(void* target,u32 value,u32 width){
 CHECK(width==2,41);u32 offset=(u32)target-(u32)pixels;CHECK(offset<=PIXEL_BYTES-2,42);++calls;
 SetLastError(0xbad);
 /* Volatile FP/SIMD state is deliberately changed by the provider. */
 __asm__ volatile("fninit;pcmpeqd %%xmm0,%%xmm0":::"memory");
 if(!mode)return 1;
 alias[offset]=(u8)value;alias[offset+1]=(u8)(value>>8);return 0;
}
void start(void){
 char path[2048];u32 n=GetEnvironmentVariableA("MNM_SCALAR_TEST_BODY",path,sizeof(path)),got=0;
 CHECK(n&&n<sizeof(path),2);HANDLE file=CreateFileA(path,0x80000000,1,0,3,0x80,0);CHECK(file!=(HANDLE)-1,3);
 u32 protection;CHECK((u32)original_mapping<=0x550000&&(u32)original_mapping+sizeof(original_mapping)>=0x6d0000,35);
 CHECK(VirtualProtect((void*)0x550000,65536,0x40,&protection),4);u8* page=(u8*)0x556000;
 CHECK(ReadFile(file,page+0x380,1159,&got,0)&&got==1159,5);CloseHandle(file);
 CHECK(VirtualProtect((void*)0x6c0000,65536,4,&protection),6);
 pixels=VirtualAlloc(0,PIXEL_BYTES,0x3000,4);alias=VirtualAlloc(0,PIXEL_BYTES,0x3000,4);expected=VirtualAlloc(0,PIXEL_BYTES,0x3000,4);CHECK(pixels&&alias&&expected,34);
 u8* original=VirtualAlloc(0,4096,0x3000,0x40);CHECK(original!=0,7);copy_bytes(original,page+0x380,1159);
 n=GetEnvironmentVariableA("MNM_SCALAR_TEST_DLL",path,sizeof(path));CHECK(n&&n<sizeof(path),8);
 HANDLE dll=LoadLibraryA(path);CHECK(dll!=0,9);
 int(*install)(void*)=(int(*)(void*))GetProcAddress(dll,"MinimapScalarInstallForTest");
 u32(*code)(void)=(u32(*)(void))GetProcAddress(dll,"MinimapScalarCloneForTest");
 u32(*count)(u32,u32)=(u32(*)(u32,u32))GetProcAddress(dll,"MinimapScalarCountForTest");
 CHECK(install&&code&&count,10);
 CHECK(SetEnvironmentVariableA("MNM_MINIMAP_SCALAR_STORES","0"),11);CHECK(install((void*)store)==1&&!code(),12);++guards;
 CHECK(SetEnvironmentVariableA("MNM_MINIMAP_SCALAR_STORES","2"),13);CHECK(install((void*)store)==0&&!code(),14);++guards;
 CHECK(SetEnvironmentVariableA("MNM_MINIMAP_SCALAR_STORES","1"),15);CHECK(install(0)==0&&!code(),16);++guards;
 CHECK(SetEnvironmentVariableA("MNM_MINIMAP_SCALAR_STORES",0),36);CHECK(install(0)==1&&!code(),37);++guards;
 for(u32 i=0;i<1159;++i){page[0x380+i]^=1;CHECK(install((void*)store)==0&&!code(),17);page[0x380+i]^=1;CHECK(equal(page+0x380,original,1159),18);++guards;}
 CHECK(install((void*)store)==1&&code(),19);CHECK(install((void*)store)==1,20);++guards;
 CHECK(equal(page+0x387,original+7,1152),21);
 u32 query[7];CHECK(VirtualQuery((void*)code(),query,sizeof(query))==sizeof(query)&&query[5]==0x20,22);
 *(u32*)0x6c5494=64;*(u32*)0x6c5498=64;pixel_object=(u32)object;
 __asm__ volatile("fninit;fld1;fldz;fxsave %0;fnsave %1;frstor %1":"=m"(pixel_seed_fx),"=m"(pixel_seed_x87)::"memory");
 for(u32 view=0;view<4;++view)for(u32 turn=0;turn<48;++turn)for(mode=0;mode<2;++mode){
  __asm__ volatile("fninit":::"memory");for(u32 i=0;i<turn%9;++i)__asm__ volatile("fldl %0"::"m"(fp_values[i]):"memory");
  __asm__ volatile("fxsave %0;fnsave %1;frstor %1":"=m"(pixel_seed_fx),"=m"(pixel_seed_x87)::"memory");
  pixel_pending=!mode&&turn%7==0;if(pixel_pending){pixel_seed_fx[2]|=1;pixel_seed_x87[4]|=1;}
  for(u32 i=0;i<PIXEL_BYTES;++i)pixels[i]=alias[i]=(u8)(i*13+turn*17);
  for(u32 i=0;i<sizeof(object);++i)((volatile u8*)object)[i]=0;
  for(u32 y=0;y<256;++y)row_pointers[y]=(u32)pixels+y*512+128+(turn&1);
  field(0x15,0);field(0x1d,turn&2?96:64);field(0xc5,view);field(0xf3,(u32)(row_pointers+64));field(0x103,64);field(0x107,64);field(0x61a1,(turn*7)%64);field(0x61a5,(turn*11)%64);
  copy_bytes(object_before,object,sizeof(object));pixel_args[0]=(turn*17)%128-32;pixel_args[1]=(turn*29)%128-32;pixel_args[2]=turn%14;pixel_args[3]=0xface0000u|((turn*1527)&65535u);pixel_seed_flags=0x202|(turn&1?0xcd5:0);
  pixel_function=(u32)original;SetLastError(0x77);mnm_pixel_probe();CHECK(GetLastError()==0x77,23);
  copy_bytes(expected,pixels,PIXEL_BYTES);copy_bytes(expected_gpr,pixel_gpr,sizeof(pixel_gpr));copy_bytes(expected_fx,pixel_after_fx,sizeof(expected_fx));expected_flags=pixel_after_flags;
  for(u32 i=0;i<PIXEL_BYTES;++i)pixels[i]=alias[i]=(u8)(i*13+turn*17);
  u32 old,ignored;if(mode)CHECK(VirtualProtect(pixels,PIXEL_BYTES,2,&old),24);
  pixel_function=0x556380;SetLastError(0x77);mnm_pixel_probe();CHECK(GetLastError()==0x77,25);
  if(mode)CHECK(VirtualProtect(pixels,PIXEL_BYTES,old,&ignored),26);
  CHECK(equal(expected_gpr,pixel_gpr,sizeof(pixel_gpr)),27);CHECK(((expected_flags^pixel_after_flags)&0xcd5u)==0,28);CHECK(equal(expected_fx,pixel_after_fx,512),29);
  CHECK(equal(expected,mode?alias:pixels,PIXEL_BYTES),30);CHECK(equal(object,object_before,sizeof(object)),31);
  if(mode)for(u32 i=0;i<PIXEL_BYTES;++i)CHECK(pixels[i]==(u8)(i*13+turn*17),32);
  ++cases;
 }
 for(u32 i=0;i<12;++i)CHECK(count(i,1)>0&&count(i,0)>0,33);
 report(0);
}
