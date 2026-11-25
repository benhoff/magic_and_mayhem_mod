/* No-CD read-only observation. Projected values only leave the World owner.
 * No retained actor pointers, selection writes, commands or simulation ticks. */
#include "../../protocols/include/mnm/order_lines_v3.h"
static u32* order_lines_words;
static int order_lines_opened;
static u32 order_lines_thread;
typedef void (THIS *OrderLineProjectFn)(void*,u32,u32,u32,void*);
static OrderLineProjectFn order_lines_project=(OrderLineProjectFn)0x4f80f0;
static const u8 order_lines_project_bytes[]={0x51,0x8b,0x41,0x51,0x53,0x99,0x55,0x56};
static void order_lines_open(void){
 if(order_lines_opened)return;order_lines_opened=1;
 if(!readable((void*)0x4f80f0,8)||!equal((void*)0x4f80f0,order_lines_project_bytes,8))return;
 char path[1040];u32 n=GetEnvironmentVariableA("MNM_MENU_CHANNEL",path,1024);
 if(!n||n>=1024)return;copy(path+n,".orders",8);
 HANDLE file=CreateFileA(path,0xc0000000,3,0,3,0x80,0);if(file==(HANDLE)-1)return;
 u32 high=0,size=GetFileSize(file,&high);
 HANDLE mapping=size==MNM_ORDER_PRESENT_BYTES&&!high?CreateFileMappingA(file,0,4,0,0,0):0;
 CloseHandle(file);if(!mapping)return;
 u32* p=MapViewOfFile(mapping,2|4,0,0,MNM_ORDER_PRESENT_BYTES);CloseHandle(mapping);if(!p)return;
 int valid=mnm_order_present_header(p);
 for(u32 i=6;i<MNM_ORDER_PRESENT_HEADER;++i)if(p[i])valid=0;
 for(u32 slot=0;slot<MNM_ORDER_PRESENT_SLOTS;++slot){
  u32* f=p+MNM_ORDER_PRESENT_HEADER+slot*MNM_ORDER_PRESENT_FRAME_WORDS;
  if(!mnm_order_present_frame_header(f))valid=0;
  for(u32 i=4;i<MNM_ORDER_PRESENT_FRAME_WORDS;++i)if(f[i])valid=0;
 }
 if(!valid){UnmapViewOfFile(p);return;}order_lines_words=p;
}
static void order_lines_camera(u32* out){
 const u32 offsets[]={0x11,0x15,0x19,0x1d,0x31,0x39,0x3d,0x41,0x45,0x49,0x4d,0x51,0x55,0x6d};
 for(u32 i=0;i<14;++i)out[i]=get((u8*)0x689930+offsets[i]);
}
static int order_lines_fine(const u32* xyz,const u32* dims){
 return xyz[0]<dims[0]*32&&xyz[1]<dims[1]*32&&xyz[2]<dims[2]*16;
}
static int order_lines_actor(u32 pool,u32 count,u32 slot){
 if(slot>=count)return 0;u8* p=(void*)(pool+slot*0xe4b);
 return get(p)==slot&&get(p+4)&&(int)get(p+0xe4)>0&&get(p+0xa8)<27;
}
static int order_lines_target(u32 pool,u32 count,u32 slot,u32 source,u32 owner,u32* xyz){
 if(slot==source||!order_lines_actor(pool,count,slot))return 0;
 u8* p=(void*)(pool+slot*0xe4b);
 /* Eight per-owner visibility ages: suppress unrevealed foreign targets.
  * This is the recovered visibility input, not complete rendered occlusion. */
 if(get(p+0x174)>=80||(get(p+0x174)!=owner&&!get(p+0x24+owner*4)))return 0;
 for(u32 i=0;i<3;++i)xyz[i]=get(p+0x14+i*4);return 1;
}
static void order_lines_fields(u32* out,u32 pool,u32 count,u32 owner){
 const u32 offsets[]={0,4,0xe4,0x174,0x68,0xa8,0x5ec,0x906,0x64c,0x14,0x18,0x1c,0x96b,0x96f,0x973,0x684};
 for(u32 slot=0;slot<count;++slot){
  u8* p=(void*)(pool+slot*0xe4b);
  for(u32 i=0;i<16;++i)out[slot*17+i]=get(p+offsets[i]);
  out[slot*17+16]=get(p+0x24+owner*4);
 }
}
static void order_lines_sample(void* object,u32 low,u32 high,u32 nonce_low,u32 nonce_high){
 if(!order_lines_words||!(low||high)||!(nonce_low||nonce_high))return;
 u32 error=GetLastError(),thread=GetCurrentThreadId();
 if(order_lines_thread&&thread!=order_lines_thread){SetLastError(error);return;}
 static u32 data[MNM_ORDER_PRESENT_FRAME_WORDS-5];
 for(u32 i=0;i<MNM_ORDER_PRESENT_FRAME_WORDS-5;++i)data[i]=0;
 u32 pool=get((void*)0x6def58),capacity=get((void*)0x6def5c),count=get((void*)0x6df180),owner=get((void*)0x644520);
 u32 map=get((void*)0x689955),mode=*(u8*)0x6de6d5,tick=get((void*)0x6c4830),camera[14];order_lines_camera(camera);
 int ready=object==(void*)0x6cbb78&&readable(object,8)&&get(object)==0x5c5dd8&&get((u8*)object+4)==2&&
  get((void*)0x6f34e0)==(u32)object&&get((void*)0x689920)==5&&!get((void*)0x68991c)&&
  !get((void*)0x6c4634)&&!*(u8*)0x6c4859&&get((void*)0x6903e8)<=1&&owner<8&&
  pool&&capacity&&capacity<=256&&count<=capacity&&readable((void*)pool,capacity*0xe4b)&&readable((void*)map,16)&&mode<=1;
 u32 dims[3]={0},cw=mode?800:640,ch=mode?600:480,n=0,status_count=0;
 if(ready){
  for(u32 i=0;i<3;++i)dims[i]=get((void*)(map+4+i*4));
  ready=dims[0]&&dims[0]<=256&&dims[1]&&dims[1]<=256&&dims[2]&&dims[2]<=32&&
   camera[0]<camera[2]&&camera[1]<camera[3]&&camera[2]<=cw&&camera[3]<=ch&&camera[4]<=3&&
   get((void*)0x689981)==camera[2]-camera[0]&&get((void*)0x689985)==camera[3]-camera[1];
 }
 if(ready){
  if(!order_lines_thread)order_lines_thread=thread;
  static u32 before_fields[256*17],after_fields[256*17];
  order_lines_fields(before_fields,pool,count,owner);
  for(u32 slot=0;slot<count;++slot){
   if(!order_lines_actor(pool,count,slot))continue;
   u8* p=(void*)(pool+slot*0xe4b);
   if(get(p+0x174)!=owner)continue;
   if(get(p+0x5ec)==11){
    u32 sub=get(p+0x684),kind=sub==2?MNM_CREATURE_RETREAT:sub==6?MNM_CREATURE_ESCAPE:sub==7?MNM_CREATURE_RETURN:0;
    u32 from[3];for(u32 i=0;i<3;++i)from[i]=get(p+0x14+i*4);
    if(kind&&order_lines_fine(from,dims)){
     u32* row=data+(MNM_ORDER_PRESENT_STATUS_OFFSET-5)+status_count*8;
     row[0]=slot+1;row[1]=kind;order_lines_project((void*)0x689930,from[0],from[1],from[2],row+2);
     if((int)row[2]>=-65536&&(int)row[2]<=65536&&(int)row[3]>=-65536&&(int)row[3]<=65536){
      row[4]=get(p+0x68)!=0;row[5]=get(p+0xa8);
      u32 target=get(p+0x64c),xyz[3];
      if(kind==MNM_CREATURE_RETREAT&&order_lines_target(pool,count,target,slot,owner,xyz))row[6]=get((void*)(pool+target*0xe4b+0xa8))+1;
      ++status_count;
     }else for(u32 i=0;i<8;++i)row[i]=0;
    }
   }
   if(!get(p+0x68))continue;
   u32 behavior=get(p+0x5ec),follow=get(p+0x906),from[3],to[3],kind=0;
   for(u32 i=0;i<3;++i)from[i]=get(p+0x14+i*4);
   if(behavior==3){kind=MNM_ORDER_LINE_ATTACK;if(!order_lines_target(pool,count,get(p+0x64c),slot,owner,to))continue;}
   else if((behavior==1||behavior==2)&&follow!=0xffffffffu){kind=MNM_ORDER_LINE_FOLLOW;if(!order_lines_target(pool,count,follow,slot,owner,to))continue;}
   else if(behavior==2){
    kind=MNM_ORDER_LINE_MOVE;int valid=1;
    for(u32 i=0;i<3;++i){u32 cell=get(p+0x96b+i*4);if(cell>=dims[i])valid=0;to[i]=cell*(i==2?16u:32u)+(i==2?0u:16u);}
    if(!valid)continue;
   }else continue;
   if(!order_lines_fine(from,dims)||!order_lines_fine(to,dims))continue;
   u32* row=data+35+n*6;row[0]=slot+1;row[1]=kind;
   order_lines_project((void*)0x689930,from[0],from[1],from[2],row+2);
   order_lines_project((void*)0x689930,to[0],to[1],to[2],row+4);
   int valid=1;for(u32 i=2;i<6;++i)if((int)row[i]<-65536||(int)row[i]>65536)valid=0;
   if(!valid){for(u32 i=0;i<6;++i)row[i]=0;continue;}++n;
  }
  u32 after[14];order_lines_camera(after);
  order_lines_fields(after_fields,pool,count,owner);
  if(!equal(before_fields,after_fields,count*17*4))ready=0;
  if(!equal(camera,after,sizeof(camera))||get((void*)0x6def58)!=pool||get((void*)0x6def5c)!=capacity||
     get((void*)0x6df180)!=count||get((void*)0x644520)!=owner||get((void*)0x689955)!=map||
     get((void*)0x6c4830)!=tick||*(u8*)0x6de6d5!=mode||get((void*)0x6f34e0)!=(u32)object||
     get((void*)0x689920)!=5||get((void*)0x68991c)||get((void*)0x6c4634)||*(u8*)0x6c4859||get((void*)0x6903e8)>1)ready=0;
  for(u32 i=0;i<3;++i)if(get((void*)(map+4+i*4))!=dims[i])ready=0;
 }
 if(ready){data[0]=1;data[1]=tick;data[2]=n;data[28]=status_count;data[3]=cw;data[4]=ch;copy(data+5,camera,16);copy(data+9,camera,56);data[23]=owner;data[24]=low;data[25]=high;data[26]=nonce_low;data[27]=nonce_high;}
 else for(u32 i=0;i<MNM_ORDER_PRESENT_FRAME_WORDS-5;++i)data[i]=0;
 u32* p=order_lines_words+MNM_ORDER_PRESENT_HEADER+(low%MNM_ORDER_PRESENT_SLOTS)*MNM_ORDER_PRESENT_FRAME_WORDS;u32 seq=__atomic_load_n(p+4,__ATOMIC_RELAXED);
 __atomic_store_n(p+4,seq+1,__ATOMIC_SEQ_CST);
 for(u32 i=0;i<MNM_ORDER_PRESENT_FRAME_WORDS-5;++i)__atomic_store_n(p+5+i,data[i],__ATOMIC_RELAXED);
 __atomic_store_n(p+4,seq+2,__ATOMIC_RELEASE);SetLastError(error);
}

/* Invoked only at the scene queue boundary, never from the gameplay timer. */
__declspec(dllexport) u32 WIN MenuOrderLinesFrameV2(u32 owner,u32 low,u32 high,u32 nonce_low,u32 nonce_high){
 u32 error=GetLastError();
 if(!owner||owner!=GetCurrentThreadId()||!(low||high)||!(nonce_low||nonce_high)){SetLastError(error);return 0;}
 order_lines_open();order_lines_sample((void*)0x6cbb78,low,high,nonce_low,nonce_high);
 SetLastError(error);return order_lines_words!=0;
}
