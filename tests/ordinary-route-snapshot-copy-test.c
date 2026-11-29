/* Exact unaligned extents and warm FEX copy/CRC timing using a captured route. */
#include "rts-controls-freestanding32.h"
#include "../runtime/combat-observe/ordinary_snapshot_copy.h"
#include "../protocols/include/mnm/ordinary_route_v1.h"
#include "../protocols/include/mnm/route_world_window.h"
#include "../protocols/include/mnm/world_continuous_checksum.h"

enum { row_bytes=MNM_ROUTE_WINDOW_SIDE*12, repeats=32, window_repeats=256 };
static unsigned row_count;
static unsigned char grid[MNM_ROUTE_WINDOW_MAX_LAYERS*10000*12+1];
static unsigned char expected_cells[MNM_ROUTE_WINDOW_MAX_LAYERS*MNM_ROUTE_WINDOW_SIDE*row_bytes];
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
    assert(count>MNM_OR_WORLD_OFFSET+92 &&
           (!memcmp(capture+MNM_OR_WORLD_OFFSET,"MNMWLD02",8) ||
            !memcmp(capture+MNM_OR_WORLD_OFFSET,"MNMWLD03",8)));
    return count;
}

static unsigned clock_us(unsigned clock) {
    unsigned time[2];
    int result;
    __asm__ volatile("int $0x80":"=a"(result):"a"(265),"b"(clock),"c"(time):"memory");
    assert(result==0);
    return time[0]*1000000u+time[1]/1000;
}

static unsigned timestamp_us(void) { return clock_us(1); }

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

static unsigned __attribute__((target("sse2"), noinline))
mnm_ordinary_window_terrain_count(const unsigned char* cells, unsigned bytes) {
    const MnmOrdinaryTerrainIds first={65535,0,0,0,0,0,65535,0};
    const MnmOrdinaryTerrainIds second={0,0,0,0,65535,0,0,0};
    const MnmOrdinaryTerrainIds third={0,0,65535,0,0,0,0,0};
    const MnmOrdinaryTerrainIds sign={32768,32768,32768,32768,32768,32768,32768,32768};
    MnmOrdinaryTerrainIds largest=sign;
    while(bytes>=48){
        MnmOrdinaryTerrainIds ids=
            (((MnmOrdinaryTerrainIds)*(const MnmWorldBytes16*)cells)&first) |
            (((MnmOrdinaryTerrainIds)*(const MnmWorldBytes16*)(cells+16))&second) |
            (((MnmOrdinaryTerrainIds)*(const MnmWorldBytes16*)(cells+32))&third);
        ids^=sign;
        __asm__("pmaxsw %1,%0":"+x"(largest):"x"(ids));
        cells+=48;
        bytes-=48;
    }
    largest^=sign;
    unsigned id=0;
    for(unsigned lane=0;lane<8;lane+=2)
        if(largest[lane]>id)id=largest[lane];
    for(;bytes>=12;cells+=12,bytes-=12){
        const unsigned tail=cells[0]|((unsigned)cells[1]<<8);
        if(tail>id)id=tail;
    }
    return id+1;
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

static unsigned cell_window_oracle(unsigned left,unsigned top,unsigned layers){
    unsigned maximum=0;
    unsigned char* out=expected_cells;
    for(unsigned z=0;z<layers;++z)
        for(unsigned y=0;y<MNM_ROUTE_WINDOW_SIDE;++y)
            for(unsigned x=0;x<MNM_ROUTE_WINDOW_SIDE;++x){
                const unsigned char* in=grid+1+12*(z*10000+(top+y)%100*100+(left+x)%100);
                memcpy(out,in,12);
                out+=12;
                const unsigned id=in[0]|(unsigned)in[1]<<8;
                if(id>maximum)maximum=id;
            }
    return maximum+1;
}

static void check_window(void){
    for(unsigned i=1;i<sizeof(grid);++i)grid[i]=(unsigned char)((i*37)^(i>>11));
    // Keep ordinary terrain IDs below non-ID words to catch incorrect lane selection.
    for(unsigned i=2;i<sizeof(grid);i+=12)grid[i]&=15;
    const unsigned positions[]={0,59,60,63,76,96,97,98,99};
    const unsigned high_ids[]={0,4096,32768,65535};
    for(unsigned layers=MNM_ROUTE_WINDOW_MIN_LAYERS;layers<=MNM_ROUTE_WINDOW_MAX_LAYERS;++layers)
        for(unsigned x=0;x<sizeof(positions)/sizeof(*positions);++x)
            for(unsigned y=0;y<sizeof(positions)/sizeof(*positions);++y){
                const unsigned bytes=layers*MNM_ROUTE_WINDOW_SIDE*row_bytes;
                const unsigned left=positions[x],top=positions[y];
                const unsigned row=(top+y)%100,column=(left+(x*7+y)%MNM_ROUTE_WINDOW_SIDE)%100;
                unsigned char* cell=grid+1+12*((layers-1)*10000+row*100+column);
                const unsigned low=cell[0],high=cell[1],id=high_ids[(x+y)%4];
                if(id){cell[0]=(unsigned char)id;cell[1]=(unsigned char)(id>>8);}
                const unsigned count=cell_window_oracle(left,top,layers);
                output_packet[0]=0xa5;
                output_packet[bytes+1]=0xa5;
                assert(mnm_ordinary_copy_cell_window(output_packet+1,grid+1,left,top,layers)==count);
                assert(mnm_world_packet_equal_sse2(output_packet+1,expected_cells,bytes));
                assert(output_packet[0]==0xa5&&output_packet[bytes+1]==0xa5);
                cell[0]=(unsigned char)low;
                cell[1]=(unsigned char)high;
            }
    printf("matched wrapped windows %u\n",2*9*9);
}

static unsigned separate_window(unsigned char* out,const unsigned char* source,
                                 unsigned left,unsigned top,unsigned layers){
    unsigned char* start=out;
    const unsigned side=MNM_ROUTE_WINDOW_SIDE;
    const unsigned first=side<100-left?side:100-left;
    const unsigned tail=side-first;
    for(unsigned z=0;z<layers;++z)for(unsigned y=0;y<side;++y){
        const unsigned row=(top+y)%100;
        const unsigned char* in=source+12*(z*10000+row*100);
        mnm_ordinary_snapshot_copy(out,in+left*12,first*12);
        if(tail)mnm_ordinary_snapshot_copy(out+first*12,in,tail*12);
        out+=side*12;
    }
    return mnm_ordinary_window_terrain_count(start,layers*side*row_bytes);
}

typedef unsigned (*WindowCopy)(unsigned char*,const unsigned char*,unsigned,unsigned,unsigned);
static void measure_window(WindowCopy operation,const char* label,unsigned left,unsigned top,
                           unsigned layers,unsigned count,const unsigned char* cells){
    const unsigned start=timestamp_us(),cpu_start=clock_us(3);
    for(unsigned i=0;i<window_repeats;++i)
        checksum=operation(output_packet,grid+1,left,top,layers);
    const unsigned cpu=clock_us(3)-cpu_start;
    printf(label,timestamp_us()-start);
    printf("thread CPU %u us\n",cpu);
    assert(checksum==count);
    assert(mnm_world_packet_equal_sse2(output_packet,cells,layers*MNM_ROUTE_WINDOW_SIDE*row_bytes));
}

static void benchmark_window(const unsigned char* packet,unsigned layers){
    const unsigned prefix=92+400+layers*4;
    const unsigned cells=layers*MNM_ROUTE_WINDOW_SIDE*row_bytes;
    const unsigned terrain=mnm_world_packet_word(packet+76);
    const unsigned char* actor=packet+prefix+cells+terrain;
    const unsigned left=(mnm_world_packet_word(actor+8)+100-MNM_ROUTE_WINDOW_RADIUS)%100;
    const unsigned top=(mnm_world_packet_word(actor+12)+100-MNM_ROUTE_WINDOW_RADIUS)%100;
    const unsigned char* original=packet+prefix;
    const unsigned char* input=original;
    for(unsigned z=0;z<layers;++z)
        for(unsigned y=0;y<MNM_ROUTE_WINDOW_SIDE;++y)
            for(unsigned x=0;x<MNM_ROUTE_WINDOW_SIDE;++x){
                memcpy(grid+1+12*(z*10000+(top+y)%100*100+(left+x)%100),input,12);
                input+=12;
            }
    const unsigned count=mnm_ordinary_window_terrain_count(original,cells);
    assert(count==(terrain==8?mnm_world_packet_word(actor-4):terrain/356));
    for(unsigned group=0;group<8;++group){
        if(group&1){
            measure_window(mnm_ordinary_copy_cell_window,"fused %u us\n",left,top,layers,count,original);
            measure_window(separate_window,"separate %u us\n",left,top,layers,count,original);
        }else{
            measure_window(separate_window,"separate %u us\n",left,top,layers,count,original);
            measure_window(mnm_ordinary_copy_cell_window,"fused %u us\n",left,top,layers,count,original);
        }
    }
}

int main(void) {
    assert(mnm_world_packet_sse2() && mnm_cont_crc32c_accelerated());
    check_extents();
    check_terrain_count();
    check_window();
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
    benchmark_window(source,layers);
    return 0;
}
