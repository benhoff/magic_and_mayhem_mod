#ifndef MNM_ORDINARY_SNAPSHOT_COPY_H
#define MNM_ORDINARY_SNAPSHOT_COPY_H

#include "../scene/world_packet_equal.h"
#include "../../protocols/include/mnm/route_world_window.h"

/* The automatic route already requires SSE2. All buffers can start at an
 * unaligned address. Preserve the exact extent, including partial vectors. */
static void __attribute__((target("sse2"), noinline))
mnm_ordinary_snapshot_copy(unsigned char* out, const unsigned char* source, unsigned bytes) {
    while(bytes>=64){
        *(MnmWorldBytes16*)out=*(const MnmWorldBytes16*)source;
        *(MnmWorldBytes16*)(out+16)=*(const MnmWorldBytes16*)(source+16);
        *(MnmWorldBytes16*)(out+32)=*(const MnmWorldBytes16*)(source+32);
        *(MnmWorldBytes16*)(out+48)=*(const MnmWorldBytes16*)(source+48);
        out+=64;
        source+=64;
        bytes-=64;
    }
    while(bytes>=16){
        *(MnmWorldBytes16*)out=*(const MnmWorldBytes16*)source;
        out+=16;
        source+=16;
        bytes-=16;
    }
    while(bytes--) *out++=*source++;
}

/* Four 12-byte cells occupy three vectors. The ID lanes from each
 * vector are disjoint, so one unsigned maximum covers the entire window. */
typedef unsigned short MnmOrdinaryTerrainIds __attribute__((vector_size(16)));

static inline __attribute__((target("sse2"), always_inline)) void
mnm_ordinary_copy_cell_span(unsigned char* out,const unsigned char* source,unsigned cells,
                            MnmOrdinaryTerrainIds* largest,unsigned* tail_max){
    const MnmOrdinaryTerrainIds first={65535,0,0,0,0,0,65535,0};
    const MnmOrdinaryTerrainIds second={0,0,0,0,65535,0,0,0};
    const MnmOrdinaryTerrainIds third={0,0,65535,0,0,0,0,0};
    const MnmOrdinaryTerrainIds sign={32768,32768,32768,32768,32768,32768,32768,32768};
    MnmOrdinaryTerrainIds maximum=*largest;
    for(;cells>=4;cells-=4,out+=48,source+=48){
        const MnmWorldBytes16 a=*(const MnmWorldBytes16*)source;
        const MnmWorldBytes16 b=*(const MnmWorldBytes16*)(source+16);
        const MnmWorldBytes16 c=*(const MnmWorldBytes16*)(source+32);
        *(MnmWorldBytes16*)out=a;
        *(MnmWorldBytes16*)(out+16)=b;
        *(MnmWorldBytes16*)(out+32)=c;
        const MnmOrdinaryTerrainIds ids=(((MnmOrdinaryTerrainIds)a&first) |
                                        ((MnmOrdinaryTerrainIds)b&second) |
                                        ((MnmOrdinaryTerrainIds)c&third))^sign;
        __asm__("pmaxsw %1,%0":"+x"(maximum):"x"(ids));
    }
    *largest=maximum;
    typedef unsigned CellWord __attribute__((aligned(1), may_alias));
    for(;cells;--cells,out+=12,source+=12){
        const unsigned low=*(const CellWord*)source;
        *(CellWord*)out=low;
        *(CellWord*)(out+4)=*(const CellWord*)(source+4);
        *(CellWord*)(out+8)=*(const CellWord*)(source+8);
        const unsigned id=low&65535u;
        if(id>*tail_max)*tail_max=id;
    }
}

static unsigned __attribute__((target("sse2"), noinline))
mnm_ordinary_copy_cell_window(unsigned char* out,const unsigned char* grid,
                              unsigned left,unsigned top,unsigned layers){
    const unsigned side=MNM_ROUTE_WINDOW_SIDE;
    const unsigned first=side<100-left?side:100-left;
    const unsigned tail=side-first;
    const MnmOrdinaryTerrainIds sign={32768,32768,32768,32768,32768,32768,32768,32768};
    MnmOrdinaryTerrainIds largest=sign;
    unsigned tail_max=0;
    for(unsigned z=0;z<layers;++z){
        unsigned row=top;
        for(unsigned y=0;y<side;++y){
            const unsigned char* source=grid+12*(z*10000+row*100);
            mnm_ordinary_copy_cell_span(out,source+left*12,first,&largest,&tail_max);
            if(tail)mnm_ordinary_copy_cell_span(out+first*12,source,tail,&largest,&tail_max);
            out+=side*12;
            if(++row==100)row=0;
        }
    }
    largest^=sign;
    for(unsigned lane=0;lane<8;lane+=2)
        if(largest[lane]>tail_max)tail_max=largest[lane];
    return tail_max+1;
}

#endif
