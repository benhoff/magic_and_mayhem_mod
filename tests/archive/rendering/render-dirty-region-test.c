#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../runtime/render/dirty_region.h"
static void check(int ok){if(!ok)abort();}
static unsigned state=0x53c143u;
static unsigned random_word(void){state=state*1664525u+1013904223u;return state;}
static unsigned split_cases,dense_cases,empty_cases;
static void partition_check(const unsigned char* before,const unsigned char* after,unsigned width,unsigned height,unsigned bytes){
    unsigned length=width*height*bytes,regions[COMMAND_DIRTY_REGIONS][4],whole[4];
    unsigned count=command_dirty_regions(before,after,width,height,bytes,regions);
    unsigned char* replayed=malloc(length);unsigned char* covered=calloc(width*height,1);check(replayed && covered);
    memcpy(replayed,before,length);check(count<=32 && (count!=0)==(memcmp(before,after,length)!=0));
    unsigned cost=0;
    for(unsigned i=0;i<count;++i){unsigned* r=regions[i];
        check(r[0]<r[2] && r[2]<=width && r[1]<r[3] && r[3]<=height);
        cost+=(r[2]-r[0])*(r[3]-r[1])*bytes+32;
        for(unsigned y=r[1];y<r[3];++y){
            memcpy(replayed+(y*width+r[0])*bytes,after+(y*width+r[0])*bytes,(r[2]-r[0])*bytes);
            for(unsigned x=r[0];x<r[2];++x)check(!covered[y*width+x]++);
        }
    }
    if(count){check(command_dirty_region(before,after,width,height,bytes,whole));
        unsigned single=(whole[2]-whole[0])*(whole[3]-whole[1])*bytes+32;
        check(cost<=single && (count==1 || cost<single));
    }
    check(!memcmp(replayed,after,length));
    if(count>1)++split_cases;else if(count)++dense_cases;else ++empty_cases;
    free(covered);free(replayed);
}
static void masked_unaligned_check(void){
 for(unsigned bytes=1;bytes<=4;++bytes)for(unsigned width=1;width<=81;++width)for(unsigned align=0;align<4;++align){
  unsigned height=3,length=width*height*bytes;
  unsigned char* a=calloc(length+align,1);unsigned char* b=calloc(length+align,1);unsigned char* m=calloc(length+align,1);check(a&&b&&m);
  unsigned char* before=a+align;unsigned char* after=b+align;unsigned char* mask=m+align;
  for(unsigned pattern=0;pattern<5;++pattern){
   memset(after,0,length);memset(mask,0,length);
   if(pattern==1)mask[length-1]=0x80;
   if(pattern==2)for(unsigned i=0;i<length;i+=17)mask[i]=1;
   if(pattern==3){after[0]=1;mask[length-1]=2;}
   if(pattern==4)for(unsigned i=0;i<length;++i)if(random_word()%9==0)mask[i]=0x40;
   unsigned expected[4]={width,height,0,0},regions[COMMAND_DIRTY_REGIONS][4],actual[4];
   for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x){
    unsigned changed=0;for(unsigned j=0;j<bytes;++j){unsigned at=(y*width+x)*bytes+j;changed|=before[at]!=after[at]||mask[at]!=0;}
    if(changed){if(x<expected[0])expected[0]=x;if(y<expected[1])expected[1]=y;if(x+1>expected[2])expected[2]=x+1;if(y+1>expected[3])expected[3]=y+1;}
   }
   unsigned found=command_dirty_region_mask(before,after,width,height,bytes,mask,actual);
   check(found==(expected[2]!=0));if(found)check(!memcmp(actual,expected,sizeof(actual)));
   unsigned count=command_dirty_regions_mask(before,after,width,height,bytes,mask,regions);check((count!=0)==found&&count<=32);
   if(bytes==2){
    unsigned length_bytes=(length+7)/8;
    unsigned char* bitmap=calloc(length_bytes+align,1);check(bitmap!=0);
    unsigned char* packed=bitmap+align;
    for(unsigned i=0;i<length;++i)if(mask[i])packed[i>>3]|=1u<<(i&7);
    unsigned packed_regions[COMMAND_DIRTY_REGIONS][4];
    struct CommandDirtyMask dirty={packed,1};
    unsigned packed_count=command_dirty_regions_layout(before,after,width,height,bytes,dirty,packed_regions);
    check(packed_count==count && !memcmp(packed_regions,regions,count*sizeof(regions[0])));
#if defined(__i386__) || defined(__x86_64__)
    if(__builtin_cpu_supports("sse2")){
     unsigned wide_count=command_dirty_regions_packed_sse2(before,after,width,height,packed,packed_regions);
     check(wide_count==count && !memcmp(packed_regions,regions,count*sizeof(regions[0])));
    }
#endif
    for(unsigned y=0;y<height;++y){
     unsigned char flags[81],expanded_flags[81];
     command_dirty_row_flags(flags,before,after,y*width*2,width,dirty);
     command_dirty_row_flags(expanded_flags,before,after,y*width*2,width,(struct CommandDirtyMask){mask,0});
     check(!memcmp(flags,expanded_flags,width));
     for(unsigned x=0;x<width;++x){
      unsigned at=(y*width+x)*2;
      check(flags[x]==(before[at]!=after[at] || before[at+1]!=after[at+1] || mask[at] || mask[at+1]));
     }
    }
    free(bitmap);
   }
   for(unsigned i=0;i<length;++i)if(before[i]!=after[i]||mask[i]){
    unsigned x=(i/bytes)%width,y=i/(width*bytes),covered=0;
    for(unsigned j=0;j<count;++j){covered+=x>=regions[j][0]&&x<regions[j][2]&&y>=regions[j][1]&&y<regions[j][3];}
    check(covered==1);
   }
  }
  free(a);free(b);free(m);
 }
}
int main(void){
    masked_unaligned_check();
    unsigned cases=0;
    for(unsigned bytes=1;bytes<=4;++bytes)for(unsigned width=1;width<=19;++width)for(unsigned height=1;height<=13;++height){
        unsigned length=width*height*bytes;
        unsigned char before[1024],after[1024],replayed[1024];
        for(unsigned i=0;i<length;++i)before[i]=(unsigned char)random_word();
        for(unsigned pattern=0;pattern<6;++pattern){
            memcpy(after,before,length);
            if(pattern==1)after[0]^=1;
            if(pattern==2)after[length-1]^=0x80;
            if(pattern==3){after[0]^=1;after[length-1]^=0x80;}
            if(pattern==4)for(unsigned i=0;i<length;++i)after[i]^=0x55;
            if(pattern==5)for(unsigned i=0;i<length;++i)if(random_word()%13==0)after[i]^=0x40;
            unsigned r[4]={0},changed=command_dirty_region(before,after,width,height,bytes,r);
            check(changed==(memcmp(before,after,length)!=0));
            memcpy(replayed,before,length);
            if(changed){
                check(r[0]<r[2] && r[2]<=width && r[1]<r[3] && r[3]<=height);
                for(unsigned y=r[1];y<r[3];++y)memcpy(replayed+(y*width+r[0])*bytes,after+(y*width+r[0])*bytes,(r[2]-r[0])*bytes);
                /* Each edge must include a changed pixel; verify minimality
                 * independently rather than recomputing the same envelope. */
                unsigned edges=0;
                for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)if(memcmp(before+(y*width+x)*bytes,after+(y*width+x)*bytes,bytes)){
                    if(x==r[0])edges|=1;
                    if(x+1==r[2])edges|=2;
                    if(y==r[1])edges|=4;
                    if(y+1==r[3])edges|=8;
                }
                check(edges==15);
            }
            check(!memcmp(replayed,after,length));partition_check(before,after,width,height,bytes);++cases;
        }
    }
    /* Larger odd dimensions, distant changes, every grid cell, unused RGB32
     * high bytes, dense fallback and unrelated random sparse input. */
    for(unsigned bytes=1;bytes<=4;++bytes)for(unsigned pattern=0;pattern<5;++pattern){
        unsigned width=137,height=83,length=width*height*bytes;
        unsigned char* before=malloc(length);unsigned char* after=malloc(length);check(before && after);
        for(unsigned i=0;i<length;++i)before[i]=(unsigned char)random_word();
        memcpy(after,before,length);
        if(pattern==1){after[bytes-1]^=0x80;after[length-1]^=0x80;}
        if(pattern==2)for(unsigned i=0;i<length;++i)after[i]^=0x55;
        if(pattern==3)for(unsigned i=0;i<length;++i)if(random_word()%103==0)after[i]^=1;
        if(pattern==4)for(unsigned y=0;y<8;++y)for(unsigned x=0;x<4;++x)after[((y*10+3)*width+x*34+2)*bytes+bytes-1]^=0x80;
        partition_check(before,after,width,height,bytes);free(after);free(before);++cases;
    }
    check(split_cases && dense_cases && empty_cases);
    printf("{\"success\":true,\"cases\":%u,\"native_formats\":4,\"split_cases\":%u,\"single_cases\":%u,\"unchanged_cases\":%u}\n",cases,split_cases,dense_cases,empty_cases);return 0;
}
