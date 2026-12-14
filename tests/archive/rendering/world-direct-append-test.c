typedef unsigned u32;
typedef unsigned char u8;
typedef unsigned long long u64;
#include "../runtime/scene/world_source_copy.h"

enum { RECORD_BYTES=96, RECORDS=3700, SLOT_BYTES=RECORDS*RECORD_BYTES+64 };
static u8 slot[SLOT_BYTES+4];
static u32 canonical[24], source_id=2;
static volatile u32 emitter_tid=1;
static volatile u32 state=1;
static u32 sequence, bytes, continuous_written, stopped;
static volatile u32 check;

static void copy(void *destination,const void *source,u32 length) {
    mnm_world_source_copy(destination,source,length,1);
}
static u32 producer_record_budget(void) {return 49152;}
static u32 byte_budget=16*1024*1024;
static u32 producer_byte_budget(void) {return byte_budget;}
static int continuous_defer(u32 *r, const void *payload, u32 n) {
    (void)r;(void)payload;(void)n;
    return state!=1 || emitter_tid!=1;
}
static void canvas_producers_close(void) {stopped=1;}
static void continuous_failure(u32 reason,u32 kind) {(void)reason;(void)kind;stopped=1;}
static const void *file, *continuous_map=slot;
static int journal_write(const void *p,u32 n) {
    if (state!=1 || continuous_written>SLOT_BYTES || n>SLOT_BYTES-continuous_written) return 0;
    copy(slot+continuous_written,p,n);
    continuous_written+=n;
    return 1;
}
#define MNM_PRODUCER_CHECKPOINT 10
static u32 oracle;
#include "emit-raw.inc"

__attribute__((noinline)) static void reference(u32 *r,u32 source_sequence,u32 n) {
    u32 wire[24];copy(wire,r,96);wire[4]=source_sequence;emit_raw(wire,0,0);
    r[0]=96+n;r[1]=wire[1];r[18]=n;
}
enum { MNM_CONT_SLOT_HEADER=0, MNM_CONT_WRITING=1, MNM_CONT_SOURCE_BYTES=SLOT_BYTES };
static int raster_world_open=1, batch_guard_open=1;
static u32 batch_owner=1;
static u8 *continuous_slot(void) {return slot;}
static u32 continuous_load(const u8 *p,u32 offset) {(void)p;(void)offset;return state;}
static void put(void* p,u32 v){u8* b=p;b[0]=v;b[1]=v>>8;b[2]=v>>16;b[3]=v>>24;}
#include "candidate.inc"
__attribute__((noinline)) static void direct(u32 *r,u32 src,u32 n) {
    if (!continuous_append_raster_reference(r,src,n,1)) stopped=1;
}
static int guards(void) {
    u32 *r=canonical;
    r[0]=73;r[1]=61;r[4]=83;r[18]=728;
    for(unsigned which=0;which<9;++which){
        sequence=3;bytes=continuous_written=64;stopped=0;
        raster_world_open=batch_guard_open=1;batch_owner=1;state=1;byte_budget=16*1024*1024;slot[64]=0xd3;
        switch(which){
        case 0: stopped=1;break;
        case 1: raster_world_open=0;break;
        case 2: batch_guard_open=0;break;
        case 3: state=0;break;
        case 4: continuous_written=67;break;
        case 5: sequence=producer_record_budget();break;
        case 6: bytes=continuous_written=SLOT_BYTES-95;break;
        case 7: byte_budget=bytes+95;break;
        case 8: batch_owner=2;break;
        }
        u32 used=bytes,written=continuous_written,seq=sequence;
        if(continuous_append_raster_reference(r,2,728,1)||bytes!=used||continuous_written!=written||
           sequence!=seq||r[1]!=61||r[0]!=73||r[18]!=728||r[4]!=83||slot[64]!=0xd3)return 1;
    }
    stopped=0;state=1;batch_owner=1;byte_budget=16*1024*1024;raster_world_open=batch_guard_open=1;
    for(unsigned offset=0;offset<4;++offset){
        sequence=3;bytes=continuous_written=64+offset;
        slot[63+offset]=0xd3;slot[160+offset]=0x5c;
        if(!continuous_append_raster_reference(r,2,728,1)||slot[63+offset]!=0xd3||
           slot[160+offset]!=0x5c||r[0]!=824||r[1]!=4||r[4]!=83||r[18]!=728)return 2;
        if(slot[64+offset]!=96||slot[68+offset]!=4||slot[80+offset]!=2||slot[136+offset]!=0)return 3;
    }
    return 0;
}
static int exact_record(void) {
    u32 input[24], expected[24];
    u8 wire[96];
    for(unsigned i=0;i<24;++i) input[i]=(i+9)*0x93d8071u;
    input[2]=9;
    for(unsigned i=0;i<24;++i) expected[i]=input[i];
    sequence=7;bytes=continuous_written=67;
    reference(expected,3,728);
    copy(wire,slot+67,96);
    sequence=7;bytes=continuous_written=67;
    if(!continuous_append_raster_reference(input,3,728,1))return 1;
    for(unsigned i=0;i<24;++i) if(input[i]!=expected[i])return 1;
    for(unsigned i=0;i<96;++i) if(slot[67+i]!=wire[i])return 1;
    return 0;
}

static u64 clock_ns(void) {
    u32 time[2];
    int status;
    __asm__ volatile("int $0x80" : "=a"(status)
        : "0"(265), "b"(3), "c"(time) : "memory", "cc");
    if (status) return 0;
    return (u64)time[0]*1000000000u+time[1];
}

static void report(u32 cost) {
    char reversed[16],text[16];u32 n=0;
    do {reversed[n++]='0'+cost%10;cost/=10;} while(cost);
    for(u32 i=0;i<n;++i)text[i]=reversed[n-i-1];
    text[n]='\n';
    int written_bytes;
    __asm__ volatile("int $0x80" : "=a"(written_bytes)
        : "0"(4),"b"(1),"c"(text),"d"(n+1) : "memory","cc");
}

static int run(void) {
    if(guards() || exact_record())return 3;
    canonical[2]=9;canonical[4]=83;canonical[19]=216;canonical[20]=512;
    for(u32 block=0;block<24;++block) {
        void (*append)(u32*,u32,u32)=((block^(block>>1))&1)?direct:reference;
        const u64 begin=clock_ns();
        for(u32 rep=0;rep<128;++rep) {
            sequence=3;bytes=continuous_written=64;
            for(u32 i=0;i<RECORDS;++i) {
                canonical[8]=i;
                append(canonical,source_id,728);
            }
            check+=slot[64+8];
        }
        const u64 end=clock_ns();
        if(!begin || end<=begin || stopped || bytes!=SLOT_BYTES || continuous_written!=SLOT_BYTES ||
           canonical[0]!=824 || canonical[4]!=83 || canonical[18]!=728) return 1;
        for(u32 i=0;i<RECORDS;++i) {
            const u32* row=(const u32*)(slot+64+i*96);
            if(row[0]!=96 || row[1]!=i+4 || row[2]!=9 || row[4]!=2 || row[8]!=i ||
               row[18]!=0 || row[19]!=216 || row[20]!=512) return 2;
        }
        report((u32)((end-begin)/128));
    }
    return 0;
}
__attribute__((noreturn)) void _start(void) {
    const int status=run();
    __asm__ volatile("int $0x80" : : "a"(1),"b"(status) : "memory");
    __builtin_unreachable();
}
