#pragma once
#include <stdint.h>

typedef struct {
    uint32_t first, last, run_start, run_end;
} MnmWorldTerrainRuns;

typedef struct {
    uint16_t row, start, end;
} MnmWorldTerrainRun;

static inline uint32_t mnm_world_run_word(const uint8_t* p){
    return p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;
}

/* Checked run stream shared by the host catalog and the legacy state model.
 * A summary stores the latest opaque run through each row. */
static inline int mnm_world_generic_frame(const uint8_t* frame,uint32_t bytes,
                                          uint32_t width,uint32_t height,uint32_t family,uint32_t indexed,
                                          MnmWorldTerrainRuns* visible,MnmWorldTerrainRun* summary){
    if(!frame||!width||width>2048||!height||height>2048)return 0;
    const uint32_t table=40+height*8;
    if(table>bytes)return 0;
    uint32_t end=bytes;
    for(unsigned i=0;i<2;++i){
        const uint32_t extra=mnm_world_run_word(frame+32+i*4);
        if(extra&&(extra<table||extra>bytes))return 0;
        if(extra&&extra<end)end=extra;
    }
    const uint32_t colour_start=mnm_world_run_word(frame+44);
    if(colour_start<table||colour_start>end)return 0;
    uint32_t previous_control=0,previous_pixel=0;
    MnmWorldTerrainRun terminal={0,0,0};
    for(uint32_t row=0;row<height;++row){
        uint32_t control=mnm_world_run_word(frame+40+row*8),pixel=mnm_world_run_word(frame+44+row*8);
        const uint32_t row_start=control;
        if(control<table||control>=colour_start||pixel<colour_start||pixel>end||
           (family!=4&&row&&(control!=previous_control||pixel!=previous_pixel)))return 0;
        uint32_t x=0,opaque=0;
        while(x<width){
            if(control>=colour_start)return 0;
            const uint32_t count=frame[control++];
            if(count>width-x||(opaque&&!count))return 0;
            if(opaque){const uint32_t step=indexed?1u:2u;if(count>(end-pixel)/step)return 0;pixel+=count*step;}
            x+=count;opaque=!opaque;
        }
        if((summary||(visible&&row>=visible->first&&row<visible->last))&&control-row_start>1){
            /* A row either ends in an opaque run or in one trailing skip.
             * A single skip leaves the previous opaque run in scratch. */
            const uint32_t end_x=width-(opaque?frame[control-1]:0);
            terminal.row=(uint16_t)row;
            terminal.start=(uint16_t)(end_x-frame[control-1-opaque]);
            terminal.end=(uint16_t)end_x;
        }
        if(summary)summary[row]=terminal;
        previous_control=control;previous_pixel=pixel;
    }
    if(visible&&!summary){
        visible->run_start=terminal.start;
        visible->run_end=terminal.end;
    }
    return 1;
}
