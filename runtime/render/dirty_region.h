/* All loads remain unaligned-safe. Native equality includes every storage
 * byte and every nonzero dirty flag, including same-value pending writes. */
static unsigned command_dirty_word(const unsigned char* p){
 return (unsigned)p[0]|(unsigned)p[1]<<8|(unsigned)p[2]<<16|(unsigned)p[3]<<24;
}
static unsigned command_dirty_half(const unsigned char* p){return (unsigned)p[0]|(unsigned)p[1]<<8;}
static int command_clean16(const unsigned char* before,const unsigned char* after,const unsigned char* mask){
 unsigned changed=0;
 for(unsigned i=0;i<16;i+=4){changed|=command_dirty_word(before+i)^command_dirty_word(after+i);if(mask)changed|=command_dirty_word(mask+i);}
 return changed==0;
}
static int command_dirty_pixel(const unsigned char* a,const unsigned char* b,const unsigned char* mask,unsigned bytes){
 if(bytes==2)return ((command_dirty_half(a)^command_dirty_half(b))|(mask?command_dirty_half(mask):0))!=0;
 if(bytes==4)return ((command_dirty_word(a)^command_dirty_word(b))|(mask?command_dirty_word(mask):0))!=0;
 for(unsigned i=0;i<bytes;++i)if(a[i]!=b[i]||(mask&&mask[i]))return 1;
 return 0;
}
/* A packed mask has one bit per image byte. A WORD starts at an even
 * offset, so its two bits are always in the same bitmap byte. */
struct CommandDirtyMask {const unsigned char* data;int packed;};
static unsigned command_dirty_bits2(const unsigned char* mask,unsigned at){
 return mask[at>>3]&(3u<<(at&7));
}
static unsigned command_dirty_bits16(const unsigned char* mask,unsigned at){
 unsigned index=at>>3,shift=at&7;
 unsigned bits=(unsigned)mask[index]|(unsigned)mask[index+1]<<8;
 if(shift)bits|=(unsigned)mask[index+2]<<16;
 return (bits>>shift)&0xffffu;
}
#if defined(__i386__) || defined(__x86_64__)
typedef unsigned char CommandDirtyBytes16 __attribute__((vector_size(16),aligned(1),may_alias));
typedef char CommandDirtyBits16 __attribute__((vector_size(16)));
static int __attribute__((target("sse2"),noinline))
command_dirty_packed64(const unsigned char* before,const unsigned char* after,const unsigned char* mask,unsigned at){
 const unsigned char* bits=mask+(at>>3);
 const unsigned shift=at&7;
 /* This group covers exactly 64 image bytes. At a shifted start the
  * first and ninth bitmap bytes contribute only their in-range bits. */
 if((command_dirty_word(bits)>>shift) || command_dirty_word(bits+4) ||
    (shift && (bits[8]&((1u<<shift)-1))))return 1;
 const CommandDirtyBytes16* a=(const CommandDirtyBytes16*)(before+at);
 const CommandDirtyBytes16* b=(const CommandDirtyBytes16*)(after+at);
 const CommandDirtyBytes16 changes=(a[0]^b[0])|(a[1]^b[1])|(a[2]^b[2])|(a[3]^b[3]);
 return __builtin_ia32_pmovmskb128((CommandDirtyBits16)(changes==0))!=65535;
}
#endif
static inline int command_dirty_block(const unsigned char* before,const unsigned char* after,
 struct CommandDirtyMask mask,unsigned at){
 if(mask.packed)return !command_clean16(before+at,after+at,0) || command_dirty_bits16(mask.data,at);
 return !command_clean16(before+at,after+at,mask.data?mask.data+at:0);
}
static inline int command_dirty_at(const unsigned char* before,const unsigned char* after,
 struct CommandDirtyMask mask,unsigned at,unsigned bytes){
 if(mask.packed)return command_dirty_half(before+at)!=command_dirty_half(after+at) || command_dirty_bits2(mask.data,at);
 return command_dirty_pixel(before+at,after+at,mask.data?mask.data+at:0,bytes);
}
/* The color plane is copied by row. Write the existing one-byte wire flags. */
static inline void command_dirty_row_flags(unsigned char* out,const unsigned char* before,const unsigned char* after,
 unsigned offset,unsigned width,struct CommandDirtyMask mask){
 if(mask.packed){
  for(unsigned x=0;x<width;++x){
   unsigned at=offset+x*2;
   out[x]=command_dirty_half(before+at)!=command_dirty_half(after+at) || command_dirty_bits2(mask.data,at);
  }
 }else{
  for(unsigned x=0;x<width;++x){
   unsigned at=offset+x*2;
   out[x]=command_dirty_pixel(before+at,after+at,mask.data?mask.data+at:0,2);
  }
 }
}
/* An envelope needs only the first and last dirty pixel of each row.
 * Skip clean storage blocks at both edges; never rescan the dirty interior.
 * A nonzero pending-byte mask remains dirty even when values compare equal.
 * All loads stay within this row's requested half-open pixel interval. */
static inline __attribute__((always_inline)) int command_dirty_scan(const unsigned char* before,
 const unsigned char* after,unsigned stride,unsigned bytes,struct CommandDirtyMask mask,
 unsigned x0,unsigned y0,unsigned x1,unsigned y1,unsigned region[4],int wide_packed){
#if !defined(__i386__) && !defined(__x86_64__)
 (void)wide_packed;
#endif
 unsigned left=x1,top=y1,right=0,bottom=0,block=bytes==1?16:bytes==2?8:bytes==4?4:0;
 for(unsigned y=y0;y<y1;++y){
  unsigned first=x0,last=x1;
  while(first<last){
   unsigned at=y*stride+first*bytes;
#if defined(__i386__) || defined(__x86_64__)
   /* Check a dense edge before trying the wider clean-block skip. */
   if(wide_packed){
    if(command_dirty_at(before,after,mask,at,2))break;
    if(last-first>=32 && !command_dirty_packed64(before,after,mask.data,at)){first+=32;continue;}
   }
#endif
   if(block && block<=last-first && !command_dirty_block(before,after,mask,at)){first+=block;continue;}
   if(!wide_packed && command_dirty_at(before,after,mask,at,bytes))break;
   ++first;
  }
  if(first==last)continue;
  while(last>first+1){
#if defined(__i386__) || defined(__x86_64__)
   if(wide_packed){
    if(command_dirty_at(before,after,mask,y*stride+(last-1)*2,2))break;
    if(last-first>32 && !command_dirty_packed64(before,after,mask.data,y*stride+(last-32)*2)){last-=32;continue;}
   }
#endif
   if(block && block<=last-first-1){
    unsigned at=y*stride+(last-block)*bytes;
    if(!command_dirty_block(before,after,mask,at)){last-=block;continue;}
   }
   unsigned at=y*stride+(last-1)*bytes;
   if(!wide_packed && command_dirty_at(before,after,mask,at,bytes))break;
   --last;
  }
  if(first<left)left=first;
  if(y<top)top=y;
  if(last>right)right=last;
  bottom=y+1;
 }
 if(!right)return 0;
 region[0]=left;region[1]=top;region[2]=right;region[3]=bottom;return 1;
}
static inline int command_dirty_region_mask(const unsigned char* before,const unsigned char* after,
 unsigned width,unsigned height,unsigned bytes,const unsigned char* mask,unsigned region[4]){
 return command_dirty_scan(before,after,width*bytes,bytes,(struct CommandDirtyMask){mask,0},0,0,width,height,region,0);
}
static inline int command_dirty_region(const unsigned char* before,const unsigned char* after,
 unsigned width,unsigned height,unsigned bytes,unsigned region[4]){
 return command_dirty_region_mask(before,after,width,height,bytes,0,region);
}

/* A finite partition of the dirty envelope. Each cell has a tight rectangle;
 * choose it only when pixel bytes plus the 32-byte UPDATE envelope cost less
 * than the single rectangle. Dense input retains one UPDATE. No wire change. */
#define COMMAND_DIRTY_REGIONS 32u
static inline __attribute__((always_inline)) unsigned command_dirty_regions_plan(const unsigned char* before,
    const unsigned char* after,unsigned width,unsigned height,unsigned bytes,struct CommandDirtyMask mask,
    unsigned regions[COMMAND_DIRTY_REGIONS][4],int wide_packed){
    unsigned whole[4];
    if(!command_dirty_scan(before,after,width*bytes,bytes,mask,0,0,width,height,whole,wide_packed))return 0;
    unsigned count=0,cost=0,stride=width*bytes;
    for(unsigned cy=0;cy<8;++cy)for(unsigned cx=0;cx<4;++cx){
        unsigned x0=whole[0]+(whole[2]-whole[0])*cx/4,x1=whole[0]+(whole[2]-whole[0])*(cx+1)/4;
        unsigned y0=whole[1]+(whole[3]-whole[1])*cy/8,y1=whole[1]+(whole[3]-whole[1])*(cy+1)/8;
        unsigned part[4];
        if(command_dirty_scan(before,after,stride,bytes,mask,x0,y0,x1,y1,part,wide_packed)){
            unsigned left=part[0],top=part[1],right=part[2],bottom=part[3];
            regions[count][0]=left;regions[count][1]=top;regions[count][2]=right;regions[count++][3]=bottom;
            cost+=(right-left)*(bottom-top)*bytes+32;
        }
    }
    if(cost>=(whole[2]-whole[0])*(whole[3]-whole[1])*bytes+32){
        for(unsigned i=0;i<4;++i)regions[0][i]=whole[i];
        return 1;
    }
    return count;
}
static inline unsigned command_dirty_regions_layout(const unsigned char* before,const unsigned char* after,
    unsigned width,unsigned height,unsigned bytes,struct CommandDirtyMask mask,unsigned regions[COMMAND_DIRTY_REGIONS][4]){
    return command_dirty_regions_plan(before,after,width,height,bytes,mask,regions,0);
}
#if defined(__i386__) || defined(__x86_64__)
static inline unsigned command_dirty_regions_packed_sse2(const unsigned char* before,const unsigned char* after,
    unsigned width,unsigned height,const unsigned char* mask,unsigned regions[COMMAND_DIRTY_REGIONS][4]){
    return command_dirty_regions_plan(before,after,width,height,2,(struct CommandDirtyMask){mask,1},regions,1);
}
#endif
static inline unsigned command_dirty_regions_mask(const unsigned char* before,const unsigned char* after,
    unsigned width,unsigned height,unsigned bytes,const unsigned char* mask,unsigned regions[COMMAND_DIRTY_REGIONS][4]){
    return command_dirty_regions_layout(before,after,width,height,bytes,(struct CommandDirtyMask){mask,0},regions);
}
static unsigned command_dirty_regions(const unsigned char* before,const unsigned char* after,
    unsigned width,unsigned height,unsigned bytes,unsigned regions[COMMAND_DIRTY_REGIONS][4]){
    return command_dirty_regions_mask(before,after,width,height,bytes,0,regions);
}
