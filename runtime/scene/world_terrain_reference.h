#include "../../protocols/include/mnm/world_terrain_draws_v1.h"
#include "../../protocols/include/mnm/world_terrain_assets_v1.h"
#include "../../protocols/include/mnm/world_terrain_splice_witness_v1.h"
/* A warm compatible body uses the source definition already committed to
 * this WRITING World. Only a descriptor is emitted. */
#define TERRAIN_STYLE_SLOTS 1024u
static struct TerrainStyle {
    const struct SourcePacket* source;
    u32 frame, shade, palette, native_handle, native_sequence;
} terrain_styles[TERRAIN_STYLE_SLOTS];
static int (*terrain_native_row)(u32,u32,u32,u32,u32);
static const u8* (*terrain_native_source)(u32,u32,u32,u32,u32,u32,u32,u32*);
static const u8* (*terrain_native_source_v2)(u32,u32,u32,u32,u32,u32,u32,u32*,u32*);
static u32 (*terrain_native_rank)(u32,u32);
static struct {
    u32 offset, end, rank, count, sequence;
    int direct;
} terrain_plan_run;
static u32 terrain_direct_context[MNM_TD_CONTEXT_BYTES/4];
static u32 terrain_cell_context[MNM_TA_CONTEXT_BYTES/4];
static u32 terrain_direct_seen[(MNM_TD_MAX_ROWS+31)/32];
static u32 terrain_queue;
static int terrain_binding_checked;

static HANDLE terrain_splice_witness_file;
static u32 (*terrain_splice_witness)[MNM_TSW_WORDS];
static u32 terrain_splice_witness_count;

static void terrain_splice_witness_open(void) {
    char mode[2];
    if (GetEnvironmentVariableA(MNM_TSW_WIRE,mode,sizeof mode)!=1 || mode[0]!='1' ||
        !continuous_resident || !continuous_public_bind) return;
    char name[1024];
    path(name,"terrain-splice-shipping-",0,".bin");
    HANDLE file=CreateFileA(name,0x40000000,1,0,1,0x80,0);
    if (file==(HANDLE)-1) return;
    u32 header[]={0,0,continuous_nonce_low,continuous_nonce_high};
    copy(header,MNM_TSW_MAGIC,8);
    terrain_splice_witness=HeapAlloc(producer_heap(),0,MNM_TD_MAX_ROWS*sizeof *terrain_splice_witness);
    if (!terrain_splice_witness || !write(file,header,sizeof header)) {
        if (terrain_splice_witness) HeapFree(producer_heap(),0,terrain_splice_witness);
        terrain_splice_witness=0;
        CloseHandle(file);
        return;
    }
    terrain_splice_witness_file=file;
}

static void terrain_splice_witness_close(void) {
    if (!terrain_splice_witness_file) return;
    CloseHandle(terrain_splice_witness_file);
    HeapFree(producer_heap(),0,terrain_splice_witness);
    terrain_splice_witness_file=0;
    terrain_splice_witness=0;
    terrain_splice_witness_count=0;
}

/* Matched bounded diagnostic of the PE32 queue owner's CPU and wall time.
 * The native batch wait happens after the second timestamp. */
static HANDLE terrain_profile_file;
static struct QueueProbeClock terrain_profile_start;
static unsigned long long terrain_profile_frequency;
static int terrain_profile_active;


static void terrain_profile_open(void) {
    char path[1024];
    const u32 n=GetEnvironmentVariableA("MNM_TERRAIN_SOURCE_PROFILE",path,sizeof path);
    if (!n || n>=sizeof path || !QueryPerformanceFrequency(&terrain_profile_frequency)) return;
    HANDLE file=CreateFileA(path,0x40000000,1,0,1,0x80,0);
    if (file!=(HANDLE)-1) terrain_profile_file=file;
}

static void terrain_profile_close(void) {
    terrain_splice_witness_close();
    if (terrain_profile_file) CloseHandle(terrain_profile_file);
    terrain_profile_file=0;
}

static void terrain_profile_begin(void) {
    terrain_profile_active=terrain_profile_file && batch_guard_open && !continuous_generation_high &&
        continuous_generation_low<=32 &&
        queue_probe_clock(&terrain_profile_start);
}

static void terrain_profile_end(void) {
    if (terrain_splice_witness_count && GetCurrentThreadId()==batch_owner) {
        if (!write(terrain_splice_witness_file,terrain_splice_witness,
                   terrain_splice_witness_count*sizeof *terrain_splice_witness))
            terrain_splice_witness_close();
        terrain_splice_witness_count=0;
    }
    if (!terrain_profile_active || GetCurrentThreadId()!=batch_owner) return;
    terrain_profile_active=0;
    struct QueueProbeClock end;
    if (!queue_probe_clock(&end)) return;
    const unsigned long long row[]={continuous_generation_low,terrain_profile_frequency,end.wall-terrain_profile_start.wall,
        end.kernel-terrain_profile_start.kernel,end.user-terrain_profile_start.user};
    if (!write(terrain_profile_file,row,sizeof row)) terrain_profile_close();
}

static void terrain_references_begin(u32 receiver) {
    if (!continuous_map || !batch_enabled) return;
    if (!terrain_binding_checked) {
        terrain_binding_checked=1;
        terrain_profile_open();
        terrain_splice_witness_open();
        char path[2];
        if (GetEnvironmentVariableA("MNM_NATIVE_TERRAIN_PLAN_CHANNEL",path,sizeof path)>sizeof path ||
            GetEnvironmentVariableA(MNM_TS_WIRE,path,sizeof path)>sizeof path) {
            void* observer=GetModuleHandleA("MnmTerrainHandoff.dll");
            if (observer) {
                terrain_native_row=(int(*)(u32,u32,u32,u32,u32))GetProcAddress(observer,"MnmTerrainNativeRow");
                if (GetEnvironmentVariableA(MNM_TS_WIRE,path,sizeof path)>sizeof path) {
                    terrain_native_source=(const u8*(*)(u32,u32,u32,u32,u32,u32,u32,u32*))
                        GetProcAddress(observer,"MnmTerrainNativeSource");
                    terrain_native_source_v2=(const u8*(*)(u32,u32,u32,u32,u32,u32,u32,u32*,u32*))
                        GetProcAddress(observer,"MnmTerrainNativeSourceV2");
                    if ((GetEnvironmentVariableA("MNM_NATIVE_TERRAIN_ASSEMBLY",path,sizeof path)==1 && path[0]=='1') ||
                        (GetEnvironmentVariableA("MNM_NATIVE_TERRAIN_ONE_WAY_PLAN",path,sizeof path)==1 && path[0]=='1'))
                        terrain_native_rank=(u32(*)(u32,u32))GetProcAddress(observer,"MnmTerrainNativeRankV1");
                }
            }
        }
    }
    if (!terrain_native_row) return;
    terrain_queue=receiver;
    zero(terrain_styles,sizeof terrain_styles);
    terrain_direct_context[3]=terrain_cell_context[3]=0;
    terrain_plan_run.count=0;
}

static int terrain_black_call(const struct Frame* f) {
    return f->tag==12 && f->caller==0x5003b9;
}

static int terrain_clipped_call(const struct Frame* f) {
    return f->tag==17 && f->caller==0x5003eb;
}

static struct TerrainStyle* terrain_reference_style(const struct Frame* f,const u32* regs,u32 thread) {
    if (!terrain_native_row || !thread || !batch_guard_open || thread!=batch_owner ||
        (!(f->tag==16 && f->caller==0x5003c9) && !terrain_black_call(f) && !terrain_clipped_call(f)) ||
        pal_file || queue_probe_mode || caller_state_file ||
        !terrain_native_row(thread,terrain_queue,regs[1],f->args[0],0)) return 0;
    const u32 key=terrain_black_call(f)?MNM_TD_BLACK_STYLE:(f->args[4]<<16)|(f->args[3]&0xffff);
    const u32 hash=(f->args[0]>>4)^(f->args[0]>>14)^(key*31);
    return terrain_styles+(hash&(TERRAIN_STYLE_SLOTS-1));
}

static int terrain_source_matches(const struct Frame* f,const u8* canonical,u32 size) {
    const u32 frame=f->args[0];
    u32 begin,end;
    if (!mnm_readable_window(frame,40,&begin,&end) || get((const void*)frame)!=size ||
        !mnm_readable_in_window(frame,size,begin,end) ||
        !continuous_equal(canonical,(const u8*)frame,28) ||
        !continuous_equal(canonical+32,(const u8*)frame+32,size-32))
        return 0;

    if (terrain_black_call(f)) return get((void*)(frame+28))!=0xffffffffu;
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
    const u32 step=terrain_clipped_call(f)?2:4;
    const u32 offset=12+(u32)table*256*step;
    if (offset>~0u-node || !mnm_readable_in_window(node+offset,256*step,begin,end)) return 0;
    const u8* packed=canonical+size;
    const u8* colours=(const u8*)(node+offset);
    for (u32 i=0;i<256;++i)
        if (packed[i*2]!=colours[i*step] || packed[i*2+1]!=colours[i*step+1]) return 0;
    return 1;
}

static u32 terrain_definition(struct TerrainStyle* style,u32 handle,u32 crc,u32 size) {
    if (style->native_handle==handle) return style->native_sequence;
    const u32 payload=size+MNM_TS_PALETTE;
    u8* slot=continuous_slot();
    if (continuous_load(slot,0)!=MNM_CONT_WRITING || bytes!=continuous_written || stopped ||
        sequence>producer_record_budget()-2 || bytes>producer_byte_budget()-192 ||
        bytes>MNM_CONT_SOURCE_BYTES-192 || source_packet_count>=MNM_PRODUCER_V3_SOURCES ||
        payload>MNM_PRODUCER_V3_SOURCE_BYTES-source_packet_bytes) return 0;
    u32 definition[24]={0};
    definition[0]=96;
    definition[1]=sequence+1;
    definition[2]=MNM_PRODUCER_PAYLOAD_SOURCE;
    definition[8]=handle;
    definition[9]=crc;
    definition[14]=MNM_PRODUCER_RASTER;
    definition[16]=MNM_TS_REFERENCE;
    definition[17]=1;
    definition[19]=size;
    definition[20]=MNM_TS_PALETTE;
    if (!continuous_write(definition,96)) return 0;
    bytes+=96;
    ++sequence;
    source_packets[source_packet_count++]=(struct SourcePacket){0};
    source_packet_bytes+=payload;
    style->native_handle=handle;
    return style->native_sequence=sequence;
}

static int terrain_placement_emit(u32 r[24],const u32 plan[4],u32 thread,int refreshed,int direct) {
    const u32 turn=plan[0],id=plan[1];
    if (!turn || !id || id>MNM_TD_MAX_ROWS || r[21] || (u32)(i32)(short)r[16]!=r[16] ||
        !r[3] || !r[5] || r[5]>2048 || !r[6] || r[6]>2048 || r[7]<r[5] || r[7]>4096 ||
        r[10]>=r[12] || r[12]>r[5] || r[11]>=r[13] || r[13]>r[6]) return 0;
    const u32 context[]={MNM_TD_CONTEXT_BYTES,0,MNM_TD_CONTEXT,turn,
        r[3],r[5],r[6],r[7],r[10],r[11],r[12],r[13],r[8]-plan[2],r[9]-plan[3]};
    const int start=terrain_direct_context[3]==0;
    const u32 bit=1u<<((id-1)%32);
    u32* seen=terrain_direct_seen+(id-1)/32;
    if (!start && ((*seen&bit) || !continuous_equal((const u8*)terrain_direct_context,
                                                   (const u8*)context,sizeof context)))
        return 0;
    const u32 kind=r[15]==3?MNM_TD_CLIPPED_PLACEMENT:refreshed?MNM_TD_BLUE_PLACEMENT:MNM_TD_PLACEMENT;
    const u32 rank=terrain_native_rank && r[15]==2 && !refreshed?terrain_native_rank(turn,id):0;
    const int extend=rank && !start && terrain_plan_run.count && terrain_plan_run.end==bytes &&
        terrain_plan_run.sequence==sequence && rank==terrain_plan_run.rank+terrain_plan_run.count &&
        terrain_plan_run.direct==direct;
    const u32 placement_bytes=direct?MNM_TD_SHORT_BYTES:MNM_TD_PLACEMENT_BYTES;
    const u32 needed=extend?
        (terrain_plan_run.count==1?MNM_TD_RUN_BYTES-placement_bytes:0):
        placement_bytes+(start?MNM_TD_CONTEXT_BYTES:0);
    if (stopped || !raster_world_open || !batch_guard_open || thread!=batch_owner ||
        continuous_load(continuous_slot(),0)!=MNM_CONT_WRITING || bytes!=continuous_written ||
        sequence>=producer_record_budget() || bytes>producer_byte_budget()-needed ||
        bytes>MNM_CONT_SOURCE_BYTES-needed)
        return 0;
    if (start) {
        if (!continuous_write(context,sizeof context)) return 0;
        copy(terrain_direct_context,context,sizeof context);
        zero(terrain_direct_seen,sizeof terrain_direct_seen);
    }
    if (extend) {
        /* Only the current WRITING slot can change. Any interleaved record
         * advances bytes and seals the previous run at its exact position. */
        u8* record=continuous_slot()+MNM_CONT_SLOT_HEADER+terrain_plan_run.offset;
        if (terrain_plan_run.count==1) {
            const u32 tail[]={terrain_plan_run.rank,2};
            const u32 written=direct?0:1;
            if (!continuous_write(tail+written,(2-written)*4)) {fail(42,16);ExitProcess(95);}
            put(record,MNM_TD_RUN_BYTES);
            put(record+8,direct?MNM_TD_SHORT_RUN:MNM_TD_RUN);
            put(record+12,terrain_plan_run.rank);
        } else {
            put(record+16,terrain_plan_run.count+1);
        }
        ++terrain_plan_run.count;
        terrain_plan_run.end=bytes+needed;
    } else {
        const u32 offset=continuous_written;
        const u32 placement[]={placement_bytes,sequence+1,direct?(MNM_TD_SHORT_TAG|id):kind,id};
        if (!continuous_write(placement,placement_bytes)) {fail(42,16);ExitProcess(95);}
        terrain_plan_run.offset=offset;
        terrain_plan_run.end=bytes+needed;
        terrain_plan_run.rank=rank;
        terrain_plan_run.count=rank!=0;
        terrain_plan_run.direct=direct;
    }
    *seen|=bit;
    r[1]=++sequence;
    terrain_plan_run.sequence=sequence;
    r[18]=r[19]+r[20];
    r[0]=96+r[18];
    bytes+=needed;
    return 1;
}

static int terrain_cell_placement_emit(u32 r[24],const u32 cell[4],u32 handle,u32 thread,int direct,
                                       u32* shipping) {
    if (r[15]!=2 || r[21] || (u32)(i32)(short)r[16]!=r[16] ||
        !r[3] || !r[5] || r[5]>2048 || !r[6] || r[6]>2048 || r[7]<r[5] || r[7]>4096 ||
        r[10]>=r[12] || r[12]>r[5] || r[11]>=r[13] || r[13]>r[6]) return 0;
    i32 x,y;
    if (!mnm_ta_project(cell[2],cell[3],cell[1],&x,&y)) return 0;
    const u32 context[]={MNM_TA_CONTEXT_BYTES,0,MNM_TA_CONTEXT,cell[2],r[3],r[5],r[6],r[7],
        r[10],r[11],r[12],r[13],r[8]-(u32)x,r[9]-(u32)y,cell[3]};
    const int start=terrain_cell_context[3]==0;
    if (!start && !continuous_equal((const u8*)terrain_cell_context,(const u8*)context,sizeof context))
        return 0;
    const u32 needed=MNM_TA_PLACEMENT_BYTES+(start?MNM_TA_CONTEXT_BYTES:0);
    if (stopped || !raster_world_open || !batch_guard_open || thread!=batch_owner ||
        continuous_load(continuous_slot(),0)!=MNM_CONT_WRITING || bytes!=continuous_written ||
        sequence>=producer_record_budget() || bytes>producer_byte_budget()-needed ||
        bytes>MNM_CONT_SOURCE_BYTES-needed) return 0;
    if (shipping) {
        copy(shipping+2,context,sizeof context);
        shipping[17]=handle;
        shipping[18]=cell[1];
        shipping[19]=r[16];
        return 1;
    }
    if (start) {
        if (!continuous_write(context,sizeof context)) return 0;
        copy(terrain_cell_context,context,sizeof context);
    }
    const u32 kind=direct?MNM_TA_BYPASSED_PLACEMENT:MNM_TA_PLACEMENT;
    const u32 placement[]={MNM_TA_PLACEMENT_BYTES,sequence+1,kind,handle,cell[1]};
    if (!continuous_write(placement,sizeof placement)) {fail(42,16);ExitProcess(95);}
    r[1]=++sequence;
    r[18]=r[19]+r[20];
    r[0]=96+r[18];
    bytes+=needed;
    return 1;
}

static int terrain_reference_emit(struct TerrainStyle* style,const struct Frame* f,
                                  u32* regs,u8* fx,u32 thread,int direct,u32* shipping,
                                  MnmWorldGenericState* shipping_state) {
    u32 handle=0;
    const int black=terrain_black_call(f),clipped=terrain_clipped_call(f);
    const u32 style_key=black?MNM_TD_BLACK_STYLE:(f->args[4]<<16)|(f->args[3]&0xffff);
    u32 placement[4]={0};
    const u8* entry=0;
    if (terrain_native_source_v2)
        entry=terrain_native_source_v2(thread,terrain_queue,regs[1],f->args[0],
            continuous_nonce_low,continuous_nonce_high,style_key,&handle,placement);
    else if (terrain_native_source)
        entry=terrain_native_source(thread,terrain_queue,regs[1],f->args[0],
            continuous_nonce_low,continuous_nonce_high,style_key,&handle);
    /* Plan-backed sessions keep the existing plan-splice admission. The
     * shipping catalog supplies a cell and projection instead of a rank. */
    if (direct && (!entry || !get(entry+MNM_TS_PREPARED_ROWS) ||
        (terrain_native_rank?!placement[0]:placement[0] || !placement[2]))) return 0;
    const u8 *canonical=0,*prepared_runs=0;
    u32 size=0,crc=0;
    if (entry) {
        size=get(entry);
        crc=get(entry+4);
        canonical=entry+MNM_TS_ENTRY;
        if (!terrain_source_matches(f,canonical,size)) {
            canonical=0;
            handle=0;
        }else if (get(entry+MNM_TS_PREPARED_ROWS)) {
            prepared_runs=canonical+size+MNM_TS_PALETTE;
        }
    }
    if (direct && !canonical) return 0;
    int refreshed=0;
    if (!canonical && !black && !clipped && f->args[4]==3 && terrain_native_source_v2) {
        u32 candidate_handle=0, candidate_placement[4]={0};
        const u8* candidate=terrain_native_source_v2(thread,terrain_queue,regs[1],f->args[0],
            continuous_nonce_low,continuous_nonce_high,style_key|MNM_TS_BLUE_STYLE,
            &candidate_handle,candidate_placement);
        if (candidate && terrain_source_matches(f,candidate+MNM_TS_ENTRY,get(candidate))) {
            size=get(candidate);
            crc=get(candidate+4);
            canonical=candidate+MNM_TS_ENTRY;
            handle=candidate_handle;
            copy(placement,candidate_placement,sizeof placement);
            if (get(candidate+MNM_TS_PREPARED_ROWS))
                prepared_runs=canonical+size+MNM_TS_PALETTE;
            refreshed=1;
        }
    }
    const struct SourcePacket* source=style?style->source:0;
    if (!canonical) {
        if (black || clipped || !source || style->frame!=f->args[0] || style->shade!=f->args[3] ||
            style->palette!=f->args[4] || source->size<552) return 0;
        size=source->size-MNM_TS_PALETTE;
        crc=source->hash;
        canonical=source->data;
        if (!terrain_source_matches(f,canonical,size)) return 0;
    }
    struct Surface* s=direct && get((void*)0x658174)==batch_pixel_base?batch_surface:bound();
    if (!batch_identity(s) || batch_count>=MNM_WORLD_BATCH_MAX) return 0;

    u32 r[24]={0};
    r[2]=MNM_PRODUCER_RASTER;
    extent(r,s);
    clip(r);
    r[8]=f->args[1]; r[9]=f->args[2]; r[15]=black?0:clipped?3:2; r[16]=black?0:f->args[3];
    r[17]=1; r[19]=size; r[20]=MNM_TS_PALETTE; r[22]=f->caller;
    MnmWorldGenericState state;
    const MnmWorldGenericInput in={canonical,size,f->args[0],s->pixels,r[12],r[13],
        s->stride,black?4:3,1,(i32)r[10],(i32)r[11],(i32)r[8],(i32)r[9]};
    const int fused=!black && !clipped && __atomic_load_n(&continuous_terrain_fused,__ATOMIC_ACQUIRE);
    const u32 address=in.frame_address;
    const u32 slot=((address>>4)^(address>>12))&(TERRAIN_VALIDATION_SLOTS-1);
    MnmWorldTerrainValidation* validation=0;
    if (fused && !prepared_runs && __atomic_load_n(&continuous_terrain_validation_reuse,__ATOMIC_ACQUIRE))
        validation=mnm_world_terrain_validation_entry(terrain_validations+slot,address);
    const MnmWorldTerrainReuse reuse={validation,continuous_equal,copy};
    if (!clipped && mnm_world_generic_prepare_with_runs(&in,(const u32*)0x5f1e50,fx,&state,fused,0,
                                            validation?&reuse:0,prepared_runs))
        return 0;
    r[21]=clipped?0:state.eax;
    if (direct && r[21]) return 0;
    if (shipping) {
        if (!handle || !prepared_runs || placement[0] || !placement[2]) return 0;
        while (__sync_lock_test_and_set(&continuous_emit_lock,1)) {}
        const int ready=terrain_cell_placement_emit(r,placement,handle,thread,0,shipping);
        __sync_lock_release(&continuous_emit_lock);
        if (ready) {
            shipping[20]=crc;
            *shipping_state=state;
        }
        return ready;
    }
    u32* witness=0;
    if (direct && !placement[0] && terrain_splice_witness_file && !continuous_generation_high &&
        continuous_generation_low<=MNM_TSW_MAX_WORLDS && terrain_splice_witness_count<MNM_TD_MAX_ROWS) {
        witness=terrain_splice_witness[terrain_splice_witness_count];
        zero(witness,MNM_TSW_WORDS*4);
        /* Run the shipping admission and preparation before the splice commits
         * any writes. The live raster still emits and commits only once. */
        struct TerrainStyle* shipping_style=terrain_reference_style(f,regs,thread);
        MnmWorldGenericState expected;
        if (shipping_style && terrain_reference_emit(shipping_style,f,regs,fx,thread,0,witness,&expected) &&
            !continuous_equal((const u8*)&expected,(const u8*)&state,sizeof state))
            witness[4]=1;
    }
    while (__sync_lock_test_and_set(&continuous_emit_lock,1)) {}
    int emitted=handle && prepared_runs &&
        (placement[0]?terrain_placement_emit(r,placement,thread,refreshed,direct):
         placement[2]?terrain_cell_placement_emit(r,placement,handle,thread,direct,0):0);
    if (!emitted && !direct) {
        const u32 definition=handle?terrain_definition(style,handle,crc,size):source->sequence;
        emitted=definition && continuous_append_raster_reference(r,definition,size+MNM_TS_PALETTE,thread);
    }
    __sync_lock_release(&continuous_emit_lock);
    if (!emitted) return 0;
    if (witness) {
        witness[0]=continuous_generation_low;
        witness[1]=r[1];
        ++terrain_splice_witness_count;
    }
    if (!batch_accept_digest(r,s,hooks[f->tag].address,crc)) {fail(42,16);ExitProcess(95);}
    ++s->dirty;
    if (clipped) regs[7]=0;
    else mnm_world_generic_commit(&state,(u32*)0x5f1e50,regs,fx);
    terrain_native_row(thread,terrain_queue,regs[1],f->args[0],
                       fused&&prepared_runs?MNM_TS_ACCEPT_PREPARED:1);
    return 1;
}


/* The splice replaces only the checked indirect CALL. On refusal the thunk
 * restores its original return PC and enters the selected general raster. */
extern void terrain_draw_bypass_entry(void);

static int terrain_draw_bypass_install(void) {
    char mode[2];
    if (GetEnvironmentVariableA("MNM_NATIVE_TERRAIN_DRAW_BYPASS",mode,sizeof mode)!=1 || mode[0]!='1')
        return 1;
    if (!continuous_map || !continuous_resident || !continuous_public_bind || !batch_enabled)
        return 1;
    const u32 site=0x5003c3;
    const u8 original[]={0xff,0x15,0x7c,0x9b,0x68,0,0x83,0xc4,0x14,0x66,0x3d,1,0,0x0f,0x85,0x72};
    if (!readable(site,sizeof original) || !continuous_equal((const u8*)site,original,sizeof original))
        return 1;
    u32 protect,unused;
    if (!VirtualProtect((void*)site,6,0x40,&protect)) return 1;
    u8 jump[]={0xe9,0,0,0,0,0x90};
    put(jump+1,(u32)terrain_draw_bypass_entry-site-5);
    copy((void*)site,jump,sizeof jump);
    FlushInstructionCache(GetCurrentProcess(),(void*)site,sizeof jump);
    return VirtualProtect((void*)site,6,protect,&unused)!=0;
}

int terrain_draw_bypass_observe(u32* registers,u8* fx) {
    if (!enabled || stopped || !raster_world_open || !batch_guard_open ||
        bypass_completed>=MNM_WORLD_RASTER_MAX || !terrain_native_source_v2 ||
        !terrain_native_row || producer_trace_mode || caller_state_file || queue_probe_mode ||
        pal_file || get((void*)0x689b7c)!=hooks[16].address)
        return 0;
    const u32 error=GetLastError();
    const u32 thread=GetCurrentThreadId();
    if (thread!=batch_owner || __sync_lock_test_and_set(&continuous_raster_lock,1)) {
        SetLastError(error);
        return 0;
    }
    const u32* args=registers+9;
    const struct Frame frame={.tag=16,.caller=args[0],.args={args[1],args[2],args[3],args[4],args[5]}};
    const int handled=terrain_reference_emit(0,&frame,registers,fx,thread,1,0,0);
    __sync_lock_release(&continuous_raster_lock);
    SetLastError(error);
    return handled;
}
