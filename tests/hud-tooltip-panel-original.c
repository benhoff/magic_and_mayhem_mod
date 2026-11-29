#pragma code_seg(".text$z")
#include "original-pe32-image.h"
#include "../reconstruction/rendering/word_backend_state.h"

/* Reserve the mapped original image before Wine allocates low-address heaps. */
__asm__(".section .text$a,\"xr\"\n.globl _original_reservation\n_original_reservation:\n.space 8388608\n");

extern void draw_tooltip(void*,u32,u32,u16*);
extern void tooltip_test_return(void);

static u8 atlas[2904], receiver[0x190];
static u16 plane[514*194];
static const u32 sizes[][2]={
    {9,9},{15,17},{16,16},{17,15},{23,42},{64,30},{81,40},
    {112,35},{143,42},{151,53},{243,93},{512,192}
};

static HANDLE file(const char* variable,u32 access,u32 disposition){
    char path[1024];
    const u32 length=GetEnvironmentVariableA(variable,path,sizeof path);
    original_require(length && length<sizeof path,20);
    HANDLE f=CreateFileA(path,access,0,0,disposition,0,0);
    original_require(f!=(HANDLE)-1,21);
    return f;
}

static void write(HANDLE f,const void* data,u32 size){
    u32 count=0;
    original_require(WriteFile(f,data,size,&count,0) && count==size,22);
}

void start(void){
    original_map();
    HANDLE input=file("MNM_TOOLTIP_ATLAS",0x80000000,3);
    u32 count=0;
    original_require(GetFileSize(input,0)==sizeof atlas &&
        ReadFile(input,atlas,sizeof atlas,&count,0) && count==sizeof atlas,23);
    CloseHandle(input);

    *(u32*)0x6e2108=(u32)atlas;
    *(u32*)0x6e2110=(u32)(atlas+24);
    *(u32*)0x6e2114=(u32)(atlas+60);
    /* Leave the measured raster span and both word backends unchanged.
       Stop before the original continuation calls its unrelated font API. */
    u8* stop=(u8*)0x4dc06c;
    const u8 expected[]={0x8b,0x4c,0x24,0x14,0x6a,0x00};
    for(u32 i=0;i<sizeof expected;++i)original_require(stop[i]==expected[i],24);
    const u32 target=(u32)&tooltip_test_return-(u32)stop-5;
    stop[0]=0xe9;
    original_copy(stop+1,&target,4);
    original_require(FlushInstructionCache(GetCurrentProcess(),stop,5),25);

    HANDLE output=file("MNM_TOOLTIP_REFERENCE",0x40000000,1);
    for(u32 backend=0;backend<2;++backend){
        *(u32*)0x6903dc=backend?0x597086:0x596cb8;
        for(u32 i=0;i<sizeof sizes/sizeof *sizes;++i){
            const u32 width=sizes[i][0],height=sizes[i][1],stride=width+2;
            const u32 words=stride*(height+2);
            for(u32 j=0;j<words;++j)plane[j]=(u16)(j*7919+0x471c);
            u16* pixels=plane+stride+1;
            u32 before[16];
            for(u32 j=0;j<16;++j)before[j]=7919*j+height;
            original_copy((void*)0x5f1e50,before,sizeof before);
            const u8* corner=atlas+60+original_word(atlas,sizeof atlas,24+3*4);
            const MnmWordBackendInput last={corner,original_word(corner,316,0),(u32)corner,
                (u32)pixels,width,height,stride,*(u32*)0x6903dc-0x400000,0,0,(i32)width-1,(i32)height-1};
            MnmWordBackendState candidate;
            original_require(!mnm_word_backend_state(&last,before,&candidate),26);
            typedef void (__attribute__((fastcall)) *Frame)(u16*,u32,u32);
            typedef void (__attribute__((fastcall)) *Clip)(u32,u32,u32,u32);
            ((Frame)0x57dc20)(pixels,stride,height);
            ((Clip)0x57dc60)(0,0,width,height);
            draw_tooltip(receiver,width,height,pixels);
            for(u32 j=0;j<16;++j)
                original_require(((const u32*)0x5f1e50)[j]==candidate.words[j],30+j);
            const u32 header[]={backend,width,height,stride};
            write(output,header,sizeof header);
            write(output,plane,words*2);
        }
    }
    CloseHandle(output);
    ExitProcess(0);
}
