#pragma once
/* Little-endian owned byte records. No game/host pointers or C++ object layouts.
 * A sequence.ready u32 marker commits the complete corresponding input file.
 * Input:128-byte header,128 relation bytes,11u32 states,creatures*28,
 * objects*32,five byte buffers. Header word offsets are authoritative.
 * Result:changed u32,11u32 states,five buffers. Reply32-byte header binds source.
 */
#define MNM_LIGHT_V1_MAGIC "MNMLIT01"
#define MNM_LIGHT_V1_REPLY "MNMLRP01"
#define MNM_LIGHT_V1_HEADER 128u
#define MNM_LIGHT_V1_MAX_BYTES (8u*1024u*1024u)
#define MNM_LIGHT_V1_MAX_SOURCES 65536u
#define MNM_LIGHT_V1_BUILD 0x40209ca7u
static inline unsigned int mnm_light_checksum(const unsigned char* p,unsigned int n){
 unsigned int h=2166136261u;
 unsigned int a=n<120u?n:120u;
 for(unsigned int i=0;i<a;++i)h=(h^p[i])*16777619u;
 unsigned int b=n<124u?n:124u;
 for(unsigned int i=a;i<b;++i)h=h*16777619u;
 for(unsigned int i=b;i<n;++i)h=(h^p[i])*16777619u;
 return h;
}
