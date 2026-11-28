#include "../shadow/win32_min.h"
#include "protocol.h"
API HANDLE WIN CreateFileMappingA(HANDLE,void*,u32,u32,u32,const char*);
API void* WIN MapViewOfFile(HANDLE,u32,u32,u32,u32);
API u32 WIN GetFileSize(HANDLE,u32*);
API u32 WIN GetTickCount(void);
API void WIN Sleep(u32);
static void copy(void* d,const void* s,u32 n){u8* a=d;const u8* b=s;while(n--)*a++=*b++;}
static int same(const void* a,const void* b,u32 n){const u8* x=a;const u8* y=b;while(n--)if(*x++!=*y++)return 0;return 1;}
static int audio_memory_readable(const void*,u32,int);
static u32* channel;static volatile u32 busy,dead;static u32 next;
typedef i32 (WIN *Create)(void*,void**,void*);static Create legacy;
#define INVALID ((i32)0x80070057)
#define UNSUPPORTED ((i32)0x80004001)
#define FAILED ((i32)0x80004005)
static i32 unsupported(void){
    if(channel){u32 old=__atomic_load_n(channel+31,__ATOMIC_RELAXED);
        while((old>>24)!=255u && !__atomic_compare_exchange_n(channel+31,&old,old+0x1000000u,0,__ATOMIC_RELAXED,__ATOMIC_RELAXED)){}
    }return UNSUPPORTED;
}
struct NativeWave {u8* pcm;u32 bytes,duration;u8 format[18];};
struct NativeProfileReply {void* bytes;u32 capacity;};
struct PanState {
    i32 value;
    u32 acknowledged;
    u32 heartbeat;
};

static i32 request_impl(u32 op,u32 id,u32 value,u32 length,const u8* format,u32 flags,
                        const void* data,u32* result,struct NativeWave* wave,
                        struct NativeProfileReply* profile,struct PanState* pan){
    if(!channel || __atomic_load_n(&dead,__ATOMIC_ACQUIRE) || !__atomic_load_n(channel+20,__ATOMIC_ACQUIRE))return FAILED;
    if(__atomic_exchange_n(&busy,1,__ATOMIC_ACQUIRE))return (i32)0x887800aa;
    i32 status=FAILED;
    if(__atomic_load_n(&dead,__ATOMIC_ACQUIRE) || !__atomic_load_n(channel+20,__ATOMIC_ACQUIRE))goto unlock;
    if(pan && pan->acknowledged && (u32)pan->value==value){
        const u32 heartbeat=__atomic_load_n(channel+19,__ATOMIC_ACQUIRE);
        /* A fresh poll permits one reuse. A stalled broker must still pass
           through the normal request timeout on a subsequent identical call. */
        if(heartbeat!=pan->heartbeat){
            pan->heartbeat=heartbeat;
            status=0;
            goto unlock;
        }
    }
    if(length>MNM_AUDIO_PAYLOAD)goto done;
    u32 serial=++next;if(!serial){__atomic_store_n(&dead,1,__ATOMIC_RELEASE);goto done;}
    channel[5]=op;channel[6]=id;channel[7]=value;channel[8]=length;
    for(u32 i=9;i<16;++i)channel[i]=0;channel[15]=flags;
    if(format){u16 v;u32 d;copy(&v,format,2);channel[14]=v;copy(&v,format+2,2);channel[10]=v;
        copy(&d,format+4,4);channel[9]=d;copy(&d,format+8,4);channel[13]=d;
        copy(&v,format+12,2);channel[12]=v;copy(&v,format+14,2);channel[11]=v;}
    if(data && length)copy((u8*)channel+128,data,length);
    __atomic_store_n(channel+4,serial,__ATOMIC_RELEASE);
    u32 start=GetTickCount();
    while(__atomic_load_n(channel+16,__ATOMIC_ACQUIRE)!=serial){
        if(!__atomic_load_n(channel+20,__ATOMIC_ACQUIRE) || GetTickCount()-start>1000){__atomic_store_n(&dead,1,__ATOMIC_RELEASE);goto done;}
        /* Catch a hot host reply before paying another Wine sleep. This is
           bounded even for a stalled peer; retain the deadline/retirement and
           cooperative sleep above/below rather than busy-waiting indefinitely. */
        for(u32 spin=0;spin<4096 && __atomic_load_n(channel+16,__ATOMIC_ACQUIRE)!=serial;++spin)
            __asm__ __volatile__("pause" ::: "memory");
        if(__atomic_load_n(channel+16,__ATOMIC_ACQUIRE)!=serial)Sleep(1);
    }
    status=(i32)channel[17];if(!status && result)*result=channel[18];
    if(!status && profile){
        u32 count=channel[24];
        if((op!=MNM_AUDIO_PROFILE_STRING && op!=MNM_AUDIO_PROFILE_SECTION) || !count || count>profile->capacity || count>16384){
            __atomic_store_n(&dead,1,__ATOMIC_RELEASE);status=FAILED;goto done;
        }
        const u8* bytes=(const u8*)channel+128;u32 returned=channel[18];
        if(bytes[count-1] || (op==MNM_AUDIO_PROFILE_STRING && (returned>=profile->capacity || count!=returned+1)) ||
           (op==MNM_AUDIO_PROFILE_SECTION && (count<2 || bytes[count-2] || returned>profile->capacity-2))){
            __atomic_store_n(&dead,1,__ATOMIC_RELEASE);status=FAILED;goto done;
        }
        copy(profile->bytes,(u8*)channel+128,count);
    }
    if(!status && wave){
        u32 bytes=channel[18];
        if(op!=MNM_AUDIO_LOAD_WAVE || !bytes || bytes>MNM_AUDIO_PAYLOAD || channel[24]!=bytes || channel[30]){
            __atomic_store_n(&dead,1,__ATOMIC_RELEASE);status=FAILED;goto done;
        }
        u8* pcm=HeapAlloc(GetProcessHeap(),0,bytes);if(!pcm){status=(i32)0x8007000e;goto done;}
        copy(pcm,(u8*)channel+128,bytes);wave->pcm=pcm;wave->bytes=bytes;wave->duration=channel[29];
        u16 tag=(u16)channel[27],channels=(u16)(channel[27]>>16);
        u16 alignment=(u16)channel[28],bits=(u16)(channel[28]>>16),extra=0;
        copy(wave->format,&tag,2);copy(wave->format+2,&channels,2);
        copy(wave->format+4,channel+25,4);copy(wave->format+8,channel+26,4);
        copy(wave->format+12,&alignment,2);copy(wave->format+14,&bits,2);copy(wave->format+16,&extra,2);
    }
done:
    if(pan){
        pan->acknowledged=!status;
        if(!status){
            __atomic_store_n(&pan->value,(i32)value,__ATOMIC_RELAXED);
            pan->heartbeat=__atomic_load_n(channel+19,__ATOMIC_ACQUIRE);
        }
    }
    if(status)__atomic_add_fetch(channel+23,1,__ATOMIC_RELAXED);
unlock:
    __atomic_store_n(&busy,0,__ATOMIC_RELEASE);
    return status;
}
static i32 request_wave(u32 op,u32 id,u32 value,u32 length,const u8* format,u32 flags,
                        const void* data,u32* result,struct NativeWave* wave,struct NativeProfileReply* profile){
    return request_impl(op,id,value,length,format,flags,data,result,wave,profile,0);
}
static i32 request(u32 op,u32 id,u32 value,u32 length,const u8* format,u32 flags,const void* data,u32* result){
    return request_wave(op,id,value,length,format,flags,data,result,0,0);
}
#include "wave_loading.h"
struct Object {void** table;volatile u32 refs;u32 kind,id,bytes,flags,playing;u8 format[18];i32 volume;struct PanState pan;u8* staging;u32 locked;};
static void* device_table[11];static void* buffer_table[21];
static struct Object* object(u32 kind){struct Object* o=HeapAlloc(GetProcessHeap(),8,sizeof(*o));if(o){o->refs=1;o->kind=kind;o->table=kind==1?device_table:buffer_table;}return o;}
static i32 WIN query(struct Object* o,const u8* guid,void** out){
    static const u8 unknown[16]={0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
    static const u8 sound[16]={0x83,0xfa,0x9a,0x27,0x81,0x49,0xce,0x11,0xa5,0x21,0,0x20,0xaf,0x0b,0xe5,0x60};
    static const u8 buffer[16]={0x85,0xfa,0x9a,0x27,0x81,0x49,0xce,0x11,0xa5,0x21,0,0x20,0xaf,0x0b,0xe5,0x60};
    if(!out || !guid)return INVALID;*out=0;
    if(!same(guid,unknown,16) && !same(guid,o->kind==1?sound:buffer,16)){unsupported();return (i32)0x80004002;}
    __atomic_add_fetch(&o->refs,1,__ATOMIC_RELAXED);*out=o;return 0;
}
static u32 WIN addref(struct Object* o){return __atomic_add_fetch(&o->refs,1,__ATOMIC_RELAXED);}
static u32 WIN release(struct Object* o){u32 refs=__atomic_sub_fetch(&o->refs,1,__ATOMIC_ACQ_REL);if(!refs){if(o->id)request(MNM_AUDIO_RELEASE,o->id,0,0,0,0,0,0);if(o->staging)HeapFree(GetProcessHeap(),0,o->staging);HeapFree(GetProcessHeap(),0,o);}return refs;}
static i32 WIN caps(struct Object* o,u32* out){
    if(!out || out[0]!=(o->kind==1?96u:20u))return INVALID;
    for(u32 i=1;i<out[0]/4;++i)out[i]=0;
    if(o->kind==1){out[1]=15;out[2]=100;out[3]=200000;}
    else {out[1]=o->flags;out[2]=o->bytes;}
    return 0;
}
static i32 WIN create_buffer(struct Object* device,u32* desc,void** out,void* outer){
    (void)device;if(!out)return INVALID;*out=0;
    if(!desc || desc[0]!=20 || desc[3] || outer)return INVALID;
    u32 primary=desc[1]==0x81;if(primary && (desc[2] || desc[4]))return INVALID;
    if(!primary && (!desc[4] || desc[1]!=0xea))return unsupported();
    struct Object* o=object(primary?2:3);if(!o)return (i32)0x8007000e;
    o->flags=desc[1];o->bytes=desc[2];
    i32 status=0;
    if(!primary){copy(o->format,(void*)desc[4],18);if(o->format[16] || o->format[17])status=unsupported();
        else status=request(MNM_AUDIO_CREATE,0,0,o->bytes,o->format,o->flags,0,&o->id);}
    if(status){release(o);return status;}*out=o;return 0;
}
static i32 WIN duplicate(struct Object* device,struct Object* source,void** out){
    (void)device;if(!out)return INVALID;*out=0;
    if(!source || source->table!=buffer_table || source->kind!=3)return INVALID;
    struct Object* o=object(3);if(!o)return (i32)0x8007000e;
    o->bytes=source->bytes;o->flags=source->flags;o->volume=source->volume;o->pan.value=__atomic_load_n(&source->pan.value,__ATOMIC_RELAXED);copy(o->format,source->format,18);
    i32 status=request(MNM_AUDIO_DUPLICATE,source->id,0,0,0,0,0,&o->id);
    if(status){release(o);return status;}*out=o;return 0;
}
static i32 WIN cooperate(struct Object* o,void* window,u32 level){(void)o;return window && level==2?0:unsupported();}
static i32 WIN compact(struct Object* o){(void)o;return 0;}
static i32 WIN get_speakers(struct Object* o,u32* value){(void)o;if(!value)return INVALID;*value=4;return 0;}
static i32 WIN set_speakers(struct Object* o,u32 value){(void)o;(void)value;return unsupported();}
static i32 WIN initialize(struct Object* o,void* guid){(void)o;(void)guid;return unsupported();}
static i32 WIN position(struct Object* o,u32* read,u32* write){
    if(o->kind!=3)return unsupported();
    if((!read&&!write) || (read&&!audio_memory_readable(read,4,1)) || (write&&!audio_memory_readable(write,4,1)))return INVALID;
    u32 cursor=0;i32 result=request(MNM_AUDIO_CURSOR,o->id,0,0,0,0,0,&cursor);
    if(!result){if(read)*read=cursor;if(write)*write=cursor;}return result;
}
static i32 WIN get_format(struct Object* o,void* format,u32 size,u32* written){if(written)*written=18;if(!format)return written?0:INVALID;if(size<18)return INVALID;copy(format,o->format,18);return 0;}
static i32 WIN get_volume(struct Object* o,i32* out){if(!out)return INVALID;if(o->kind==2)return request(MNM_AUDIO_PRIMARY_GET_VOLUME,0,0,0,0,0,0,(u32*)out);*out=o->volume;return 0;}
static i32 WIN get_pan(struct Object* o,i32* out){if(!out)return INVALID;*out=__atomic_load_n(&o->pan.value,__ATOMIC_RELAXED);return 0;}
static i32 WIN get_frequency(struct Object* o,u32* out){if(!audio_memory_readable(out,4,1))return INVALID;if(o->kind==3)return request(MNM_AUDIO_GET_FREQUENCY,o->id,0,0,0,0,0,out);copy(out,o->format+4,4);return 0;}
static i32 WIN get_status(struct Object* o,u32* out){if(!out)return INVALID;if(o->kind==2)return request(MNM_AUDIO_PRIMARY_STATUS,0,0,0,0,0,0,out);return request(MNM_AUDIO_STATUS,o->id,0,0,0,0,0,out);}
static i32 WIN buffer_init(struct Object* o,void* device,void* desc){(void)o;(void)device;(void)desc;return unsupported();}
static i32 WIN lock(struct Object* o,u32 offset,u32 length,void** a,u32* na,void** b,u32* nb,u32 flags){
    if(o->kind!=3 || offset || flags)return unsupported();
    if(!a || !na || !length || length>o->bytes || o->staging || (!!b!=!!nb))return INVALID;
    o->staging=HeapAlloc(GetProcessHeap(),8,length);if(!o->staging)return (i32)0x8007000e;
    o->locked=length;*a=o->staging;*na=length;if(b){*b=0;*nb=0;}return 0;
}
static i32 WIN unlock(struct Object* o,void* a,u32 na,void* b,u32 nb){
    if(!o->staging || a!=o->staging || na>o->locked || b || nb)return INVALID;
    i32 status=na?request(MNM_AUDIO_UPLOAD,o->id,0,na,0,0,a,0):0;
    HeapFree(GetProcessHeap(),0,o->staging);o->staging=0;o->locked=0;return status;
}
static i32 WIN play(struct Object* o,u32 a,u32 b,u32 flags){if(a || b || flags>1)return unsupported();if(o->kind==2)return request(MNM_AUDIO_PRIMARY_PLAY,0,flags,0,0,0,0,0);return request(MNM_AUDIO_PLAY,o->id,flags,0,0,0,0,0);}
static i32 WIN stop(struct Object* o){if(o->kind==2)return request(MNM_AUDIO_PRIMARY_STOP,0,0,0,0,0,0,0);return request(MNM_AUDIO_STOP,o->id,0,0,0,0,0,0);}
static i32 WIN reset(struct Object* o,u32 pos){if(o->kind!=3)return unsupported();return request(MNM_AUDIO_SEEK,o->id,pos,0,0,0,0,0);}
static i32 WIN set_format(struct Object* o,const u8* f){if(o->kind!=2)return unsupported();if(!f)return INVALID;if(f[16] || f[17])return unsupported();i32 status=request(MNM_AUDIO_PRIMARY_FORMAT,0,0,0,f,0,0,0);if(!status)copy(o->format,f,18);return status;}
static i32 WIN set_volume(struct Object* o,i32 volume){if(volume< -10000 || volume>0)return INVALID;i32 status=request(o->kind==2?MNM_AUDIO_PRIMARY_VOLUME:MNM_AUDIO_VOLUME,o->id,(u32)volume,0,0,0,0,0);if(!status)o->volume=volume;return status;}
static i32 WIN set_pan(struct Object* o,i32 pan){
    if(pan< -10000 || pan>10000)return INVALID;
    if(o->kind==2)return unsupported();
    return request_impl(MNM_AUDIO_PAN,o->id,(u32)pan,0,0,0,0,0,0,0,&o->pan);
}
static i32 WIN frequency(struct Object* o,u32 value){if(o->kind!=3)return unsupported();return request(MNM_AUDIO_FREQUENCY,o->id,value,0,0,0,0,0);}
static i32 WIN restore(struct Object* o){return request(MNM_AUDIO_RESTORE,o->kind==3?o->id:0,0,0,0,0,0,0);}
static void tables(void){
    device_table[0]=query;device_table[1]=addref;device_table[2]=release;device_table[3]=create_buffer;device_table[4]=caps;device_table[5]=duplicate;
    device_table[6]=cooperate;device_table[7]=compact;device_table[8]=get_speakers;device_table[9]=set_speakers;device_table[10]=initialize;
    buffer_table[0]=query;buffer_table[1]=addref;buffer_table[2]=release;buffer_table[3]=caps;buffer_table[4]=position;buffer_table[5]=get_format;
    buffer_table[6]=get_volume;buffer_table[7]=get_pan;buffer_table[8]=get_frequency;buffer_table[9]=get_status;buffer_table[10]=buffer_init;
    buffer_table[11]=lock;buffer_table[12]=play;buffer_table[13]=reset;buffer_table[14]=set_format;buffer_table[15]=set_volume;
    buffer_table[16]=set_pan;buffer_table[17]=frequency;buffer_table[18]=stop;buffer_table[19]=unlock;buffer_table[20]=restore;
}
static i32 WIN create_sound(void* guid,void** out,void* outer){
    // Ownership is selected once for the whole device. No fallback on owned voices.
    if(guid || outer || !out || request(MNM_AUDIO_PING,0,0,0,0,0,0,0)){
        if(channel)__atomic_add_fetch(channel+22,1,__ATOMIC_RELAXED);
        return legacy?legacy(guid,out,outer):FAILED;
    }
    *out=object(1);if(*out)__atomic_add_fetch(channel+21,1,__ATOMIC_RELAXED);
    return *out?0:(i32)0x8007000e;
}
__declspec(dllexport) void AudioAnchor(void){}
i32 WIN NativeDirectSoundCreate(void* guid,void** out,void* outer){return create_sound(guid,out,outer);}
__declspec(dllexport) i32 WIN AudioCreateForTest(void** out){tables();return create_sound(0,out,0);}
__declspec(dllexport) i32 WIN AudioWaveForTest(const char* path,void* pcm,u32 capacity,u8* format,u32* duration){
    u32 instance[8]={0};if(!wave_open(instance,path))return FAILED;
    u32 bytes=wave_size(instance),result=0;
    if(pcm && capacity>=bytes && format && duration && wave_format(instance,format) && wave_duration(instance,duration))
        result=wave_read(instance,&pcm,capacity);
    wave_close(instance);return result==(u32)bytes?(i32)bytes:FAILED;
}
#include "music.h"
#include "profile_reads.h"
#include "file_sizes.h"
int WIN DllMain(void* instance,u32 reason,void* reserved){
    (void)instance;(void)reserved;if(reason!=1)return 1;tables();if(!music_init())return 0;
#ifndef MNM_AUDIO_SELFTEST
    if(music_words && (u32)GetModuleHandleA(0)==0x400000 && !music_install(0x400000))return 0;
#endif
    char path[512];u32 size=GetEnvironmentVariableA("MNM_AUDIO_CHANNEL",path,sizeof(path));if(!size || size>=sizeof(path))return 1;
    HANDLE file=CreateFileA(path,0xc0000000,3,0,3,0x80,0);if(file==(HANDLE)-1)return 1;
    if(GetFileSize(file,0)!=MNM_AUDIO_SIZE){CloseHandle(file);return 1;}
    HANDLE mapping=CreateFileMappingA(file,0,4,0,MNM_AUDIO_SIZE,0);CloseHandle(file);if(!mapping)return 1;
    channel=MapViewOfFile(mapping,2,0,0,MNM_AUDIO_SIZE);CloseHandle(mapping);
    if(!channel || !same(channel,"MNMAUD01",8) || channel[2]!=MNM_AUDIO_VERSION || channel[3]!=MNM_AUDIO_SIZE){channel=0;return 1;}
#ifndef MNM_AUDIO_SELFTEST
    u32 base=(u32)GetModuleHandleA(0),protection,ignored;
    static const u8 thunk[6]={0xff,0x25,0x1c,0x50,0x5c,0};
    if(base!=0x400000 || !same((void*)(base+0x197566),thunk,6))return 1;
    void** iat=(void**)(base+0x1c501c);
    if(!VirtualProtect(iat,4,4,&protection))return 1;
    if(*iat==(void*)&NativeDirectSoundCreate){
        legacy=0;__atomic_or_fetch(channel+31,MNM_AUDIO_FACTORY_NATIVE_ONLY,__ATOMIC_RELEASE);
    }else legacy=(Create)*iat;
    __atomic_store_n(iat,(void*)&create_sound,__ATOMIC_RELEASE);VirtualProtect(iat,4,protection,&ignored);
    if(channel[31]&MNM_AUDIO_CAP_NATIVE_WAVE){
        if(wave_install(base))__atomic_or_fetch(channel+31,MNM_AUDIO_WAVE_INSTALLED,__ATOMIC_RELEASE);
        else{__atomic_add_fetch(channel+23,1,__ATOMIC_RELAXED);__atomic_store_n(&dead,1,__ATOMIC_RELEASE);}
    }
    if(channel[31]&MNM_AUDIO_CAP_PROFILE_READS){
        if(profile_install(base))__atomic_or_fetch(channel+31,MNM_AUDIO_PROFILE_INSTALLED,__ATOMIC_RELEASE);
        else{__atomic_add_fetch(channel+23,1,__ATOMIC_RELAXED);__atomic_store_n(&dead,1,__ATOMIC_RELEASE);}
    }
    if(channel[31]&MNM_AUDIO_CAP_FILE_SIZES){
        if(file_sizes_install(base))__atomic_or_fetch(channel+31,MNM_AUDIO_FILE_SIZES_INSTALLED,__ATOMIC_RELEASE);
        else{__atomic_add_fetch(channel+23,1,__ATOMIC_RELAXED);__atomic_store_n(&dead,1,__ATOMIC_RELEASE);}
    }
#endif
    return 1;
}
