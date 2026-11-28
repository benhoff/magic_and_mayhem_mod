#ifndef MNM_ORDINARY_SNAPSHOT_COPY_H
#define MNM_ORDINARY_SNAPSHOT_COPY_H

#include "../scene/world_packet_equal.h"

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

/* Four 12-byte cells occupy three vectors. Keep the terrain IDs in distinct
 * lanes and bias unsigned IDs so SSE2's signed maximum preserves their order. */
typedef unsigned short MnmOrdinaryTerrainIds __attribute__((vector_size(16)));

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

#endif
