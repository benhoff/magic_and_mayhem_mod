/* Exact unaligned extents and warm FEX copy/CRC timing using a captured route. */
#include "rts-controls-freestanding32.h"
#include "../runtime/combat-observe/ordinary_snapshot_copy.h"
#include "../protocols/include/mnm/ordinary_route_v1.h"
#include "../protocols/include/mnm/route_world_window.h"
#include "../protocols/include/mnm/world_continuous_checksum.h"

enum { row_bytes=MNM_ROUTE_WINDOW_SIDE*12, repeats=32 };
static unsigned row_count;
static unsigned char capture[MNM_OR_SIZE];
static unsigned char output_packet[MNM_OR_WORLD_CAP];
static volatile unsigned checksum;

static unsigned read_capture(void) {
    int fd;
    const char name[]="capture.bin";
    __asm__ volatile("int $0x80":"=a"(fd):"a"(5),"b"(name),"c"(0),"d"(0):"memory");
    assert(fd>=0);
    unsigned count=0;
    while(count<sizeof(capture)){
        int got;
        __asm__ volatile("int $0x80":"=a"(got):"a"(3),"b"(fd),"c"(capture+count),
                         "d"(sizeof(capture)-count):"memory");
        assert(got>=0);
        if(!got)break;
        count+=(unsigned)got;
    }
    assert(count>MNM_OR_WORLD_OFFSET+92 && !memcmp(capture+MNM_OR_WORLD_OFFSET,"MNMWLD02",8));
    return count;
}

static unsigned timestamp_us(void) {
    unsigned time[2];
    int result;
    __asm__ volatile("int $0x80":"=a"(result):"a"(265),"b"(1),"c"(time):"memory");
    assert(result==0);
    return time[0]*1000000u+time[1]/1000;
}

static void prior_copy(unsigned char* out,const unsigned char* source,unsigned bytes) {
    unsigned words=bytes/4;
    __asm__ volatile("rep movsl":"+S"(source),"+D"(out),"+c"(words)::"memory");
    memcpy(out,source,bytes%4);
}

typedef void (*Copy)(unsigned char*,const unsigned char*,unsigned);

static void packet_copy(Copy copy_packet, const unsigned char* source, unsigned bytes) {
    const unsigned prefix=92+400+4*(row_count/MNM_ROUTE_WINDOW_SIDE);
    copy_packet(output_packet,source,prefix);
    for(unsigned row=0;row<row_count;++row){
        const unsigned offset=prefix+row*row_bytes;
        copy_packet(output_packet+offset,source+offset,row_bytes);
    }
    const unsigned tail=prefix+row_count*row_bytes;
    copy_packet(output_packet+tail,source+tail,bytes-tail);
}

static void measure(Copy operation,const char* label,const unsigned char* source,unsigned bytes) {
    unsigned start=timestamp_us();
    for(unsigned index=0;index<repeats;++index) packet_copy(operation,source,bytes);
    printf(label,timestamp_us()-start);
    assert(mnm_world_packet_equal_sse2(source,output_packet,bytes));
}

static unsigned char* guard_page(void) {
    const unsigned page=4096;
    unsigned char* span=mmap(0,2*page,PROT_READ|PROT_WRITE,MAP_ANONYMOUS|MAP_PRIVATE,-1,0);
    assert((unsigned)span<0xfffff000u);
    int result;
    __asm__ volatile("int $0x80":"=a"(result):"a"(125),"b"(span+page),"c"(page),"d"(0):"memory");
    assert(result==0);
    return span+page;
}

static void check_extents(void) {
    unsigned char source[300], target[300];
    for(unsigned index=0;index<sizeof(source);++index) source[index]=(unsigned char)(index*29);
    for(unsigned skew=0;skew<16;++skew)
        for(unsigned bytes=0;bytes<=256;++bytes){
            memset(target,0,sizeof(target));
            mnm_ordinary_snapshot_copy(target+1+skew,source+16-skew,bytes);
            assert(!memcmp(target+1+skew,source+16-skew,bytes));
            for(unsigned index=0;index<=skew;++index) assert(!target[index]);
            for(unsigned index=1+skew+bytes;index<sizeof(target);++index) assert(!target[index]);
        }
    unsigned char* source_end=guard_page();
    unsigned char* target_end=guard_page();
    for(unsigned bytes=0;bytes<=256;++bytes){
        memcpy(source_end-bytes,source,bytes);
        mnm_ordinary_snapshot_copy(target_end-bytes,source_end-bytes,bytes);
        assert(!memcmp(target_end-bytes,source_end-bytes,bytes));
    }
}

static void check_terrain_count(void) {
    const unsigned ids[]={1,4095,4096,32768,65535};
    unsigned char* end=guard_page();
    for(unsigned cells=0;cells<=11;++cells){
        unsigned char* span=end-cells*12;
        memset(span,255,cells*12);
        for(unsigned i=0;i<cells;++i) span[i*12]=span[i*12+1]=0;
        assert(mnm_ordinary_window_terrain_count(span,cells*12)==1);
        for(unsigned i=0;i<cells;++i){
            unsigned char* cell=span+i*12;
            for(unsigned j=0;j<sizeof(ids)/sizeof(*ids);++j){
                cell[0]=(unsigned char)ids[j];
                cell[1]=(unsigned char)(ids[j]>>8);
                assert(mnm_ordinary_window_terrain_count(span,cells*12)==ids[j]+1);
            }
            cell[0]=cell[1]=0;
        }
    }
}

int main(void) {
    assert(mnm_world_packet_sse2() && mnm_cont_crc32c_accelerated());
    check_extents();
    check_terrain_count();
    const unsigned file_bytes=read_capture();
    const unsigned char* source=capture+MNM_OR_WORLD_OFFSET;
    const unsigned layers=mnm_world_packet_word(source+20);
    assert(layers==24||layers==25);
    row_count=MNM_ROUTE_WINDOW_SIDE*layers;
    unsigned bytes=92;
    for(unsigned field=0;field<7;++field) bytes+=mnm_world_packet_word(source+64+field*4);
    assert(bytes>=92+400+4*layers+row_bytes*row_count && bytes<=file_bytes-MNM_OR_WORLD_OFFSET);
    const unsigned expected=mnm_cont_crc32c_portable(source,bytes);
    assert(expected==mnm_world_packet_word(capture+4*OR_WORLD_HASH));
    printf("packet bytes %u\n",bytes);
    for(unsigned group=0;group<8;++group){
        if(group&1){
            measure(mnm_ordinary_snapshot_copy,"wide %u us\n",source,bytes);
            measure(prior_copy,"prior %u us\n",source,bytes);
        }else{
            measure(prior_copy,"prior %u us\n",source,bytes);
            measure(mnm_ordinary_snapshot_copy,"wide %u us\n",source,bytes);
        }
        unsigned start=timestamp_us();
        for(unsigned index=0;index<repeats;++index){
            checksum=mnm_cont_crc32c(output_packet,bytes);
            assert(checksum==expected);
        }
        printf("crc %u us\n",timestamp_us()-start);
    }
    return 0;
}
