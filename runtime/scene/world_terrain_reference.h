/* A warm compatible body uses the source definition already committed to
 * this WRITING World. Only a descriptor is emitted. */
#define TERRAIN_STYLE_SLOTS 1024u
static struct TerrainStyle {
    const struct SourcePacket* source;
    u32 frame, shade, palette;
} terrain_styles[TERRAIN_STYLE_SLOTS];
static int (*terrain_native_row)(u32,u32,u32,u32,u32);
static u32 terrain_queue;
static int terrain_binding_checked;

static void terrain_references_begin(u32 receiver) {
    if (!continuous_map || !batch_enabled) return;
    if (!terrain_binding_checked) {
        terrain_binding_checked=1;
        char path[2];
        if (GetEnvironmentVariableA("MNM_NATIVE_TERRAIN_PLAN_CHANNEL",path,sizeof path)>sizeof path) {
            void* observer=GetModuleHandleA("MnmTerrainHandoff.dll");
            if (observer)
                terrain_native_row=(int(*)(u32,u32,u32,u32,u32))GetProcAddress(observer,"MnmTerrainNativeRow");
        }
    }
    if (!terrain_native_row) return;
    terrain_queue=receiver;
    zero(terrain_styles,sizeof terrain_styles);
}

static struct TerrainStyle* terrain_reference_style(const struct Frame* f,const u32* regs,u32 thread) {
    if (!terrain_native_row || !thread || !batch_guard_open || thread!=batch_owner ||
        f->tag!=16 || f->caller!=0x5003c9 || pal_file || queue_probe_mode || caller_state_file ||
        !terrain_native_row(thread,terrain_queue,regs[1],f->args[0],0)) return 0;
    const u32 hash=(f->args[0]>>4)^(f->args[0]>>14)^(f->args[3]*31)^f->args[4];
    return terrain_styles+(hash&(TERRAIN_STYLE_SLOTS-1));
}

static int terrain_source_matches(const struct Frame* f,const struct SourcePacket* source,u32 size) {
    const u32 frame=f->args[0];
    u32 begin,end;
    if (!mnm_readable_window(frame,40,&begin,&end) || get((const void*)frame)!=size ||
        !mnm_readable_in_window(frame,size,begin,end) ||
        !continuous_equal(source->data,(const u8*)frame,28) ||
        !continuous_equal(source->data+32,(const u8*)frame+32,size-32))
        return 0;

    const u32 ordinal=f->args[4];
    if (ordinal>18) return 0;
    u32 node=get((const void*)(frame+28));
    for (u32 i=0;i<=ordinal;++i) {
        if ((!node || node<begin || node>end || 12>end-node) &&
            !mnm_readable_window(node,12,&begin,&end)) return 0;
        if (i<ordinal) node=get((const void*)node);
    }
    const u32 shift=get((const void*)(node+4)), neutral=get((const void*)(node+8));
    if (shift>7 || neutral>127) return 0;
    i32 quantized=(i32)f->args[3]>>shift;
    if (quantized<0 && shift) ++quantized;
    const i32 table=(i32)neutral+quantized;
    if (table<0 || table>254) return 0;
    const u32 offset=12+(u32)table*1024;
    if (offset>~0u-node || !mnm_readable_in_window(node+offset,1024,begin,end)) return 0;
    const u8* packed=source->data+size;
    const u8* colours=(const u8*)(node+offset);
    for (u32 i=0;i<256;++i)
        if (packed[i*2]!=colours[i*4] || packed[i*2+1]!=colours[i*4+1]) return 0;
    return 1;
}

static int terrain_reference_emit(const struct TerrainStyle* style,const struct Frame* f,
                                  u32* regs,u8* fx,u32 thread) {
    const struct SourcePacket* source=style->source;
    if (!source || style->frame!=f->args[0] || style->shade!=f->args[3] ||
        style->palette!=f->args[4] || source->size<552) return 0;
    const u32 size=source->size-512;
    struct Surface* s=bound();
    if (!batch_identity(s) || batch_count>=MNM_WORLD_BATCH_MAX ||
        !terrain_source_matches(f,source,size)) return 0;

    u32 r[24]={0};
    r[2]=MNM_PRODUCER_RASTER;
    extent(r,s);
    clip(r);
    r[8]=f->args[1]; r[9]=f->args[2]; r[15]=2; r[16]=f->args[3];
    r[17]=1; r[19]=size; r[20]=512; r[22]=f->caller;
    MnmWorldGenericState state;
    const MnmWorldGenericInput in={source->data,size,f->args[0],s->pixels,r[12],r[13],
        s->stride,3,1,(i32)r[10],(i32)r[11],(i32)r[8],(i32)r[9]};
    const int fused=__atomic_load_n(&continuous_terrain_fused,__ATOMIC_ACQUIRE);
    const u32 address=in.frame_address;
    const u32 slot=((address>>4)^(address>>12))&(TERRAIN_VALIDATION_SLOTS-1);
    MnmWorldTerrainValidation* entry=0;
    if (fused && __atomic_load_n(&continuous_terrain_validation_reuse,__ATOMIC_ACQUIRE))
        entry=mnm_world_terrain_validation_entry(terrain_validations+slot,address);
    const MnmWorldTerrainReuse reuse={entry,continuous_equal,copy};
    if (mnm_world_generic_prepare_cached(&in,(const u32*)0x5f1e50,fx,&state,fused,0,entry?&reuse:0))
        return 0;
    r[21]=state.eax;
    while (__sync_lock_test_and_set(&continuous_emit_lock,1)) {}
    const int emitted=continuous_append_raster_reference(r,source->sequence,source->size,thread);
    __sync_lock_release(&continuous_emit_lock);
    if (!emitted) return 0;
    if (!batch_accept_digest(r,s,hooks[16].address,source->hash)) {fail(42,16);ExitProcess(95);}
    ++s->dirty;
    mnm_world_generic_commit(&state,(u32*)0x5f1e50,regs,fx);
    terrain_native_row(thread,terrain_queue,regs[1],f->args[0],1);
    return 1;
}
