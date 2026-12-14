/* No-CD particle producer 545990, called at 4fd146 after cell traversal.
 * Snapshot the pool before traversal. Renderer state must never consume the
 * original RNG or dereference an original object on the host. */
#include "../../reconstruction/rendering/kind8_class.h"

static int live_scene_particle_extent(u32 object,u32 method,u32* result) {
    u32 offset=0;
    switch (method) {
        case 0x54a9e0: case 0x54a9f0: *result=4; return 1;
        case 0x54aa60: case 0x54aad0: offset=0x34; break;
        case 0x54aa70: offset=0x38; break;
        case 0x54aac0: offset=0x30; break;
        case 0x54ab20: offset=0x20; break;
        case 0x54ab30: offset=0x24; break;
        case 0x54ad10: case 0x54ad20: {
            if (!readable(object+0x5a,4)) return 0;
            const u32 frame=word((void*)(object+0x5a));
            if (frame && !readable(frame,12)) return 0;
            *result=frame?word((void*)(frame+(method==0x54ad10?4:8))):0;
            return 1;
        }
        default: return 0;
    }
    if (!readable(object+offset,4)) return 0;
    *result=word((void*)(object+offset));
    return 1;
}

static u32 live_scene_particle_colour(u32 object,u32 width,u32 height,u8* result) {
    const u32 shape=object+0x1c;
    static const u32 modes[]={MNM_LSW_PT_COLOUR_COPY,MNM_LSW_PT_QUARTER_DESTINATION,
                              MNM_LSW_PT_HALF,MNM_LSW_PT_QUARTER_SOURCE};
    if (!width || width>2 || !height || height>2 || !readable(shape,22))
        return MNM_LSW_PT_UNSUPPORTED;
    const u32 mode=word((void*)shape);
    if (mode>3) return MNM_LSW_PT_UNSUPPORTED;
    const u32 count=width*height, plane=word((void*)(shape+18));
    if (plane && !readable(plane,count*6)) return MNM_LSW_PT_UNSUPPORTED;
    u32 values[2]={0,0};
    for (u32 i=0;i<count;++i) {
        const u8* source=(const u8*)(plane?plane+i*6:shape+12);
        const u32 r=half(source),g=half(source+2),b=half(source+4);
        if (r>31 || g>63 || b>31) return MNM_LSW_PT_UNSUPPORTED;
        values[i/2]|=(r<<11|g<<5|b)<<(16*(i%2));
    }
    put(result,values[0]);put(result+4,values[1]);
    return modes[mode];
}

static u32 live_scene_particle_additive(u32 object,u32 player,
        const struct MnmKind8Class type,u32 width,u32 height,u8* result) {
    const u32 shape=object+type.shape_offset;
    if (!width || width>2 || !height || height>2 || !readable(shape,20))
        return MNM_LSW_PT_UNSUPPORTED;
    if (type.method==MNM_K8_OWNER) {
        if (!readable(object+0x60,4)) return MNM_LSW_PT_UNSUPPORTED;
        const u32 owner=word((void*)(object+0x60));
        if (owner) {
            if (!readable(owner+0xe4,4)) return MNM_LSW_PT_UNSUPPORTED;
            if (word((void*)(owner+0xe4))) {
                if (player>=8) return MNM_LSW_PT_SILENT;
                const u32 visibility=owner+0x24+4*player;
                if (!readable(visibility,4)) return MNM_LSW_PT_UNSUPPORTED;
                if (!word((void*)visibility)) return MNM_LSW_PT_SILENT;
            }
        }
    }
    put(result,half((const u8*)(shape+8)) | half((const u8*)(shape+12))<<16);
    put(result+4,half((const u8*)(shape+16)));
    return MNM_LSW_PT_ADDITIVE;
}

static int live_scene_particle_owner_visible(u32 object,u32 owner_offset,u32 player,u32 frames,u32* visible) {
    *visible=0;
    if (player>=8 || !frames) return 1;
    if (!readable(object+owner_offset,4)) return 0;
    const u32 actor=word((void*)(object+owner_offset));
    if (!actor || !readable(actor+0x24+player*4,4)) return 0;
    *visible=word((void*)(actor+0x24+player*4))!=0;
    return 1;
}

static int live_scene_particle_bag(u32 bag,u32* art_out,u32* frames_out) {
    *art_out=0; *frames_out=0;
    const u32 header=word((void*)bag);
    if (!header) return 1;
    if (!readable(header,16) || word((void*)(header+8))!=4) return 0;
    const u32 frames=word((void*)(header+12));
    const u32 art=frames?live_scene_art(bag,frames):0;
    if (frames && !art) return 0;
    *art_out=art; *frames_out=frames;
    return 1;
}

static int live_scene_particle_gib_frame(u32 object,u32* art_out,u32* frames_out,u32* frame_out,
        u32* bytes_out,u32* hash_out,u32* shade_out,u32* palette_out,u32* phase_out) {
    if (!readable(object,0x7a)) return -1;
    const u32 cat=word((void*)(object+0x76));
    if (cat>=64) return -1;
    const u32 bag=0x6f1d58u+cat*0x24u;
    if (!readable(bag,16)) return -1;
    const u32 header=word((void*)bag);
    const u32 frame_ptr=word((void*)(object+0x5a));
    if (!header || !frame_ptr) return 0; /* silent no-op in 0x54a4a0 */
    if (!readable(header,16) || word((void*)(header+8))!=4) return -1;
    const u32 frames=word((void*)(header+12));
    const u32 table=word((void*)(bag+8)), data=word((void*)(bag+12));
    if (!frames || frames>8192 || !data || !readable(table,frames*4)) return -1;
    u32 found=~0u;
    for (u32 i=0;i<frames;++i) {
        const u32 off=word((void*)(table+i*4));
        if (off<=~0u-data && data+off==frame_ptr) {found=i; break;}
    }
    if (found==~0u || !readable(frame_ptr,40)) return -1;
    const u32 fbytes=word((const u8*)frame_ptr);
    if (fbytes<40 || fbytes>128*1024 || !readable(frame_ptr,fbytes)) return -1;
    const u32 art=live_scene_art(bag,frames);
    if (!art) return -1;
    const int dur=(int)word((void*)0x5e1428);
    if (dur<=0) return -1;
    int phase=((int)word((void*)(object+0x56))*100)/dur;
    if (cat==13) phase/=2;
    if (phase<0) phase=0;
    *art_out=art; *frames_out=frames; *frame_out=found;
    *bytes_out=fbytes; *hash_out=mnm_lsw_frame_hash((const u8*)frame_ptr,fbytes);
    *shade_out=word((void*)(object+0x46));
    *palette_out=word((void*)(object+0x72));
    *phase_out=(u32)phase;
    return 1;
}

static int live_scene_particle_ext(u8** end,const u8* limit) {
    const u32 pool=0x6cbb8a;
    const u32 count=word((void*)(pool+MNM_LSW_PT_MAX*4));
    if (count>MNM_LSW_PT_MAX || !word((void*)0x5e1404) || word((void*)0x6e1f88)) return 0;
    u32 cure_art=0, cure_frames=0, subvert_art=0, subvert_frames=0;
    if (!live_scene_particle_bag(0x6f2268,&cure_art,&cure_frames) ||
        !live_scene_particle_bag(0x6f21e8,&subvert_art,&subvert_frames)) return 0;
    u8* header=*end;
    if (limit<header || (u32)(limit-header)<MNM_LSW_PARTICLE_EXT_HEADER) return 0;
    u8* out=header+MNM_LSW_PARTICLE_EXT_HEADER;
    const u32 player=word((void*)0x644520);
    u32 ext_count=0;
    for (u32 slot=0;slot<count;++slot) {
        const u32 object=word((void*)(pool+slot*4));
        if (!readable(object,16)) return 0;
        const u32 table=word((void*)object);
        if (!readable(table,16)) return 0;
        const u32 method=word((void*)(table+12));
        u32 width,height;
        if (!live_scene_particle_extent(object,word((void*)(table+4)),&width) ||
            !live_scene_particle_extent(object,word((void*)(table+8)),&height)) return 0;
        if (table==0x5c74fc && method==0x549730) {
            u32 vis=0;
            if (!live_scene_particle_owner_visible(object,0x10,player,cure_frames,&vis)) return 0;
            if ((u32)(limit-out)<MNM_LSW_PARTICLE_EXT_ROW) return 0;
            zero(out,MNM_LSW_PARTICLE_EXT_ROW);
            put(out+4*MNM_LSW_PE_SLOT,slot);
            put(out+4*MNM_LSW_PE_KIND,MNM_LSW_PE_KIND_CURE);
            put(out+4*MNM_LSW_PE_FLAGS,vis?1u:0u);
            out+=MNM_LSW_PARTICLE_EXT_ROW;
            ++ext_count;
        } else if (table==0x5c7514 && method==0x549ba0) {
            u32 vis=0;
            if (!live_scene_particle_owner_visible(object,0x10,player,subvert_frames,&vis)) return 0;
            if ((u32)(limit-out)<MNM_LSW_PARTICLE_EXT_ROW) return 0;
            zero(out,MNM_LSW_PARTICLE_EXT_ROW);
            put(out+4*MNM_LSW_PE_SLOT,slot);
            put(out+4*MNM_LSW_PE_KIND,MNM_LSW_PE_KIND_SUBVERT);
            put(out+4*MNM_LSW_PE_FLAGS,vis?1u:0u);
            out+=MNM_LSW_PARTICLE_EXT_ROW;
            ++ext_count;
        } else if (table==0x5c752c && method==0x54a4a0) {
            u32 art,frames,frame,fbytes,fhash,shade,pal,phase;
            const int ok=live_scene_particle_gib_frame(object,&art,&frames,&frame,&fbytes,&fhash,&shade,&pal,&phase);
            if (ok<0) return 0;
            if (ok>0) {
                if ((u32)(limit-out)<MNM_LSW_PARTICLE_EXT_ROW) return 0;
                zero(out,MNM_LSW_PARTICLE_EXT_ROW);
                put(out+4*MNM_LSW_PE_SLOT,slot);
                put(out+4*MNM_LSW_PE_KIND,MNM_LSW_PE_KIND_FADING_GIB);
                put(out+4*MNM_LSW_PE_W0,art);
                put(out+4*MNM_LSW_PE_W1,frames);
                put(out+4*MNM_LSW_PE_W2,frame);
                put(out+4*MNM_LSW_PE_W3,fbytes);
                put(out+4*MNM_LSW_PE_W4,fhash);
                put(out+4*MNM_LSW_PE_SHADE,shade);
                put(out+4*MNM_LSW_PE_PALETTE,pal);
                put(out+4*MNM_LSW_PE_PHASE,phase);
                out+=MNM_LSW_PARTICLE_EXT_ROW;
                ++ext_count;
            }
        } else if (width>2 || height>2) {
            const struct MnmKind8Class type=mnm_kind8_class(table,method);
            if (type.method==MNM_K8_COLOUR && width>=1 && width<=MNM_LSW_PE_MAX_DIM &&
                height>=1 && height<=MNM_LSW_PE_MAX_DIM) {
                const u32 shape=object+0x1c;
                if (!readable(shape,22)) return 0;
                const u32 mode=word((void*)shape);
                const u32 npix=width*height;
                const u32 plane=word((void*)(shape+18));
                if (mode>3 || (plane && !readable(plane,npix*6))) return 0;
                const u32 pwords=(npix+1u)/2u;
                if ((u32)(limit-out)<MNM_LSW_PARTICLE_EXT_ROW+pwords*4u) return 0;
                zero(out,MNM_LSW_PARTICLE_EXT_ROW+pwords*4u);
                put(out+4*MNM_LSW_PE_SLOT,slot);
                put(out+4*MNM_LSW_PE_KIND,MNM_LSW_PE_KIND_COLOUR);
                put(out+4*MNM_LSW_PE_FLAGS,mode);
                put(out+4*MNM_LSW_PE_PAYLOAD_WORDS,pwords);
                u8* pix=out+MNM_LSW_PARTICLE_EXT_ROW;
                for (u32 i=0;i<npix;++i) {
                    const u8* src=(const u8*)(plane?plane+i*6:shape+12);
                    const u32 r=half(src), g=half(src+2), b=half(src+4);
                    if (r>31 || g>63 || b>31) return 0;
                    const u32 val=r<<11|g<<5|b;
                    pix[2*i]=(u8)(val&0xff);
                    pix[2*i+1]=(u8)(val>>8);
                }
                out+=MNM_LSW_PARTICLE_EXT_ROW+pwords*4u;
                ++ext_count;
            } else if ((type.method==MNM_K8_ADDITIVE || type.method==MNM_K8_INHERITED || type.method==MNM_K8_OWNER) &&
                       width>=1 && width<=MNM_LSW_PE_MAX_DIM && height>=1 && height<=MNM_LSW_PE_MAX_DIM) {
                const u32 shape=object+type.shape_offset;
                if (!readable(shape,20)) return 0;
                int visible=1;
                if (type.method==MNM_K8_OWNER) {
                    if (!readable(object+0x60,4)) return 0;
                    const u32 owner=word((void*)(object+0x60));
                    if (owner) {
                        if (!readable(owner+0xe4,4)) return 0;
                        if (word((void*)(owner+0xe4))) {
                            if (player>=8) visible=0;
                            else {
                                const u32 vis_addr=owner+0x24+4*player;
                                if (!readable(vis_addr,4)) return 0;
                                if (!word((void*)vis_addr)) visible=0;
                            }
                        }
                    }
                }
                if (visible) {
                    if ((u32)(limit-out)<MNM_LSW_PARTICLE_EXT_ROW) return 0;
                    zero(out,MNM_LSW_PARTICLE_EXT_ROW);
                    put(out+4*MNM_LSW_PE_SLOT,slot);
                    put(out+4*MNM_LSW_PE_KIND,MNM_LSW_PE_KIND_ADDITIVE);
                    put(out+4*MNM_LSW_PE_W0,half((const u8*)(shape+8)));
                    put(out+4*MNM_LSW_PE_W1,half((const u8*)(shape+12)));
                    put(out+4*MNM_LSW_PE_W2,half((const u8*)(shape+16)));
                    out+=MNM_LSW_PARTICLE_EXT_ROW;
                    ++ext_count;
                }
            }
        }
    }
    put(header+4*MNM_LSW_PE_CURE_ART,cure_art);
    put(header+4*MNM_LSW_PE_CURE_FRAMES,cure_frames);
    put(header+4*MNM_LSW_PE_SUBVERT_ART,subvert_art);
    put(header+4*MNM_LSW_PE_SUBVERT_FRAMES,subvert_frames);
    put(header+4*MNM_LSW_PE_COUNT,ext_count);
    *end=out;
    return 1;
}

static int live_scene_particle_state(u8** end,int raster_words,int ext_mode) {
    const u32 pool=0x6cbb8a, rng=0x6574c8, bag=0x6f2150;
    const u32 count=word((void*)(pool+MNM_LSW_PT_MAX*4));
    if (count>MNM_LSW_PT_MAX || !word((void*)0x5e1404) || word((void*)0x6e1f88))
        return 0;
    const u32 art_header=word((void*)bag);
    if (art_header && (!readable(art_header,16) || word((void*)(art_header+8))!=4))
        return 0;
    const u32 frames=art_header?word((void*)(art_header+12)):0;
    const u32 art=frames?live_scene_art(bag,frames):0;
    if ((frames && !art) || !readable(rng,8+MNM_LSW_PT_RNG_BYTES) ||
        word((void*)rng)>=MNM_LSW_PT_RNG_WORDS || word((void*)(rng+4))>=MNM_LSW_PT_RNG_WORDS)
        return 0;
    u8* out=*end;
    put(out+4*MNM_LSW_PT_COUNT,count);
    put(out+4*MNM_LSW_PT_LEFT,word((void*)0x6e0008));
    put(out+4*MNM_LSW_PT_TOP,word((void*)0x6cbb6c));
    put(out+4*MNM_LSW_PT_RIGHT,word((void*)0x6a49b8));
    put(out+4*MNM_LSW_PT_BOTTOM,word((void*)0x656618));
    put(out+4*MNM_LSW_PT_FLY_ART,art);
    put(out+4*MNM_LSW_PT_FLY_FRAMES,frames);
    put(out+4*MNM_LSW_PT_RNG_FIRST,word((void*)rng));
    put(out+4*MNM_LSW_PT_RNG_SECOND,word((void*)(rng+4)));
    out+=MNM_LSW_PT_HEADER_BYTES;
    copy(out,(const u8*)(rng+8),MNM_LSW_PT_RNG_BYTES);
    out+=MNM_LSW_PT_RNG_BYTES;
    const u32 player=word((void*)0x644520);
    const u32 row_bytes=raster_words?MNM_LSW_PT_RASTER_ROW_BYTES:MNM_LSW_PT_ROW_BYTES;
    for (u32 slot=0;slot<count;++slot,out+=row_bytes) {
        const u32 object=word((void*)(pool+slot*4));
        if (!readable(object,16)) return 0;
        const u32 table=word((void*)object);
        if (!readable(table,16)) return 0;
        const u32 method=word((void*)(table+12));
        u32 width,height;
        if (!live_scene_particle_extent(object,word((void*)(table+4)),&width) ||
            !live_scene_particle_extent(object,word((void*)(table+8)),&height)) return 0;
        u32 raster=MNM_LSW_PT_UNSUPPORTED, visible=0;
        if (raster_words) zero(out+MNM_LSW_PT_ROW_BYTES,row_bytes-MNM_LSW_PT_ROW_BYTES);
        if (table==0x5c74e4 && method==0x5492b0) {
            if (!readable(object+0x1c,4)) return 0;
            raster=MNM_LSW_PT_FLY;
            if (player<8 && frames) {
                const u32 actor=word((void*)(object+0x1c));
                if (!readable(actor+0x24+player*4,4) || !actor) return 0;
                visible=word((void*)(actor+0x24+player*4))!=0;
            }
        } else if ((table==0x5c74cc && method==0x54ac00) ||
                   (table==0x5c7438 && method==0x54ac30) ||
                   ((table==0x5c7450 || table==0x5c7470) && method==0x54ac40)) {
            raster=MNM_LSW_PT_SILENT;
        } else if (ext_mode && ((table==0x5c74fc && method==0x549730) ||
                                (table==0x5c7514 && method==0x549ba0))) {
            raster=MNM_LSW_PT_EXTENDED;
        } else if (ext_mode && table==0x5c752c && method==0x54a4a0) {
            const u32 cat=readable(object,0x7a)?word((void*)(object+0x76)):64u;
            const u32 bag=cat<64u?0x6f1d58u+cat*0x24u:0u;
            const u32 hdr=(bag && readable(bag,4))?word((void*)bag):0u;
            const u32 fp=readable(object+0x5a,4)?word((void*)(object+0x5a)):0u;
            raster=(!hdr || !fp)?MNM_LSW_PT_SILENT:MNM_LSW_PT_EXTENDED;
        } else if (raster_words) {
            const struct MnmKind8Class type=mnm_kind8_class(table,method);
            if (type.method==MNM_K8_COLOUR) {
                raster=live_scene_particle_colour(object,width,height,out+MNM_LSW_PT_ROW_BYTES);
                if (ext_mode && raster==MNM_LSW_PT_UNSUPPORTED && width>=1 && width<=MNM_LSW_PE_MAX_DIM &&
                    height>=1 && height<=MNM_LSW_PE_MAX_DIM)
                    raster=MNM_LSW_PT_EXTENDED;
            }
            if (type.method==MNM_K8_ADDITIVE || type.method==MNM_K8_INHERITED || type.method==MNM_K8_OWNER) {
                raster=live_scene_particle_additive(object,player,type,width,height,out+MNM_LSW_PT_ROW_BYTES);
                if (ext_mode && raster==MNM_LSW_PT_UNSUPPORTED && width>=1 && width<=MNM_LSW_PE_MAX_DIM &&
                    height>=1 && height<=MNM_LSW_PE_MAX_DIM) {
                    raster=MNM_LSW_PT_EXTENDED;
                    if (type.method==MNM_K8_OWNER && readable(object+0x60,4)) {
                        const u32 owner=word((void*)(object+0x60));
                        if (owner && readable(owner+0xe4,4) && word((void*)(owner+0xe4))) {
                            if (player>=8 || !readable(owner+0x24+4*player,4) || !word((void*)(owner+0x24+4*player)))
                                raster=MNM_LSW_PT_SILENT;
                        }
                    }
                }
            }
        }
        copy(out+4*MNM_LSW_PT_X,(const u8*)(object+4),12);
        put(out+4*MNM_LSW_PT_WIDTH,width);
        put(out+4*MNM_LSW_PT_HEIGHT,height);
        put(out+4*MNM_LSW_PT_RASTER,raster);
        put(out+4*MNM_LSW_PT_VISIBLE,visible);
    }
    *end=out;
    return 1;
}
