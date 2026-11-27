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

#endif
