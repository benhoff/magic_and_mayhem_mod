/* View-zero terrain sub-block. The original prologue has already read light.
 * Continue through the original water and actor/effect work on this frame. */
#define WORLD_VISIT_TERRAIN 0x4f89c9u

static u32 world_visit_count(void) {return word(world_plan+MNM_WPV_OFFSET+MNM_WPV_SIZE);}
static u32 world_visit_rows(void) {return word(world_plan+MNM_WPV_OFFSET+MNM_WPV_ROW_COUNT);}

static int world_visit_committed(const WorldSnapshot* frame) {
    return frame->early_mode>=MNM_WAE_VISIT;
}

static int world_visit_current(const WorldSnapshot* frame) {
    return queue_read(MNM_WQ_READY) && (plan_read(MNM_WP_READY)&MNM_WP_READY_BIT) &&
        frame->visit_revision==mnm_thr_committed(ring) &&
        word(world_plan+MNM_WPR_TICK)==word((const void*)TICK) &&
        frame->light_serial==__atomic_load_n(published_light+MNM_PL_SERIAL,__ATOMIC_ACQUIRE);
}

static void world_visit_admit(WorldSnapshot* frame,u32 cell) {
    const int continuous=world_early_mode==MNM_WAE_CONTINUOUS;
    if (frame->early_mode) return;
    if (continuous) {
        if (!frame->visit_revision || frame->visit_attempted) return;
        frame->visit_attempted=1;
        if (!frame->pending_plan.turn) return;
        if (!world_visit_current(frame)) {
            frame->visit_status=MNM_WQA_VISIT_STALE;
            return;
        }
    } else if (world_early_done || world_early_mode!=MNM_WAE_VISIT ||
               !world_early_qualified(frame)) return;
    if (frame->pending_plan.turn) world_receive_plan(frame);
    if (!frame->plan_count) return;
    const u32 first=word(world_plan+MNM_WPV_VISITS);
    if (word(world_plan+MNM_WPV_OFFSET)!=world_plan_turn ||
        !world_visit_count() || world_visit_count()>MNM_WL_MAX_VISITS ||
        world_visit_rows()>MNM_WT_MAX_QUEUE || first>=frame->grid.bytes/MNM_TH_CELL ||
        cell!=frame->grid.cells+first*MNM_TH_CELL) {
        frame->visit_status=MNM_WQA_VISIT_BAD_REPLY;
        return;
    }
    if (continuous && !world_visit_current(frame)) {
        frame->visit_status=MNM_WQA_VISIT_STALE;
        return;
    }
    frame->early_mode=world_early_mode;
}

static void world_visit_finish(WorldSnapshot* frame,u32 queue) {
    if (frame->early_mode!=MNM_WAE_CONTINUOUS || frame->visit_finished ||
        queue!=frame->receiver+WORLD_QUEUE || GetCurrentThreadId()!=owner) return;
    u32 base,count;
    if (frame->traversing || !world_visit_current(frame) ||
        plan_read(MNM_WP_STATE)!=MNM_WP_REPLY || word(world_plan+MNM_WP_COMMIT)!=world_plan_turn ||
        !world_queue(queue,&base,&count) || count<frame->early_count)
        world_early_fail();
    frame->visit_status=MNM_WQA_VISIT_COMPLETE;
    frame->visit_finished=1;
}

/* A rejected first visit has yet to write the queue or game state. */
static int world_visit_invalid(WorldSnapshot* frame,u32 last_error) {
    if (frame->early_mode!=MNM_WAE_CONTINUOUS || frame->visit_index) world_early_fail();
    frame->early_mode=0;
    frame->visit_status=MNM_WQA_VISIT_BAD_REPLY;
    SetLastError(last_error);
    return 0;
}

/* The mask routine takes the sprite and x anchor in ECX and EDX. */
static u32 __attribute__((fastcall)) (*const world_visit_hit)(void*,u32,u32,void*)=(void*)0x57dcf0;

static int __attribute__((used,noinline)) world_append_visit(EarlyAppendRegisters* saved) {
    WorldSnapshot* frame=&world_snapshot;
    const u32 receiver=saved->esi;
    if (!world_visit_committed(frame) || !frame->traversing ||
        frame->receiver!=receiver || GetCurrentThreadId()!=owner) return 0;
    const u32 error=GetLastError();
    const u32 index=frame->visit_index;
    if (index>=world_visit_count()) return world_visit_invalid(frame,error);
    const u8* visit=world_plan+MNM_WPV_VISITS+index*MNM_WPV_VISIT_BYTES;
    const u32 cell=word((const void*)(receiver+0x79));
    const u32 delta=cell-frame->grid.cells;
    const u32 begin=frame->visit_rows,end=word(visit+4);
    const u32 admission=word(visit+16);
    if (delta>=frame->grid.bytes || delta%MNM_TH_CELL || word(visit)!=delta/MNM_TH_CELL ||
        word(visit+8)!=word((const void*)(cell+8)) || end<begin ||
        end-begin>3 || end>world_visit_rows() ||
        ((admission&MNM_WPV_CONCEALED) && end!=begin))
        return world_visit_invalid(frame,error);

    const u32 sx=word((const void*)(receiver+0x89)),sy=word((const void*)(receiver+0x8d));
    u32 sprites[3]={0},pickFrames[3]={0};
    u32 nextBody=frame->native_count;
    for (u32 k=begin;k<end;++k) {
        const u8* row=world_plan+MNM_WPV_ROWS+k*MNM_WPV_ROW_BYTES;
        const u32 art=word(row),kind=word(row+20),body=word(row+24);
        if (art>=frame->frame_count || word(row+8)!=sx || word(row+12)!=sy ||
            (kind!=31 && kind!=33) ||
            (body && (k!=begin || kind!=33 || body!=++nextBody || body>frame->plan_count)))
            return world_visit_invalid(frame,error);
        sprites[k-begin]=frame->sprite_base+word((const void*)(frame->sprite_table+art*4));
    }
    for (u32 i=0;i<3;++i) {
        const u32 art=word(visit+20+i*4);
        if (art==MNM_WPV_NO_PICK_FRAME) continue;
        if (art>=frame->frame_count || begin==end) return world_visit_invalid(frame,error);
        pickFrames[i]=frame->sprite_base+word((const void*)(frame->sprite_table+art*4));
    }
    void* queue=(void*)(receiver+WORLD_QUEUE);
    const u32 slot=word((u8*)queue+8),target=word((u8*)queue+4);
    if (word((u8*)queue+20)!=0 || slot>MNM_WT_MAX_QUEUE || end-begin>MNM_WT_MAX_QUEUE-slot ||
        slot>word((u8*)queue+12) || end-begin>word((u8*)queue+12)-slot ||
        target!=word(queue)+slot*MNM_WT_QUEUE_ROW)
        return world_visit_invalid(frame,error);

    u8* locals=saved->locals;
    if (!(admission&MNM_WPV_CONCEALED)) {
        const u32 x=word((const void*)(receiver+0x7d)),y=word((const void*)(receiver+0x81));
        const u32 level=word((const void*)(receiver+0x85));
        /* Water and later original producers can read the ordinary local values. */
        put(locals+0x14,y*32+16);
        put(locals+0x18,x*32+16);
        put(locals+0x20,level*16);
        put(locals+0x50,sx);
        put(locals+0x54,sy);
        const int blocked=admission&MNM_WPV_LIVE_LINK_GATE?
            half((const u8*)(cell+4))!=0xffff || half((const u8*)(cell+6))!=0xffff:
            (admission&MNM_WPV_PLAYER_BLOCKED)!=0;
        if (blocked) put(locals+0x24,0);
        saved->ebx=sy;
        if (end!=begin) {
            put(locals+0x6c,(u32)(i32)(short)half(locals+0x5c));
            put(locals+0x38,word(visit+32));
            int picked=0;
            for (u32 i=0;i<3 && !picked;++i)
                if (pickFrames[i])
                    picked=world_visit_hit((void*)pickFrames[i],sx,sy,(void*)(receiver+0x91))!=0;
            if (picked) {
                put((void*)0x6c5488,x);
                put((void*)0x6c5484,y);
                put((void*)0x6cbb64,level);
                ++frame->early_picks;
            }
            for (u32 k=begin;k<end;++k) {
                const u8* row=world_plan+MNM_WPV_ROWS+k*MNM_WPV_ROW_BYTES;
                const u32 n=k-begin,body=word(row+24);
                const u32 fields[]={word(row+4),sprites[n],sx,sy,word(row+16),cell,word(row+20)};
                world_write_terrain_row(queue,target+n*MNM_WT_QUEUE_ROW,slot+n,fields,0x8ad08ad0u);
                if (!n && picked && (i32)fields[0]>(i32)word((const void*)(receiver+0x1ed))) {
                    put((void*)0x6c3750,slot);
                    put((void*)(receiver+0x1ed),fields[0]);
                }
                if (body) {
                    copy((u8*)native_signatures[body-1],(const u8*)fields,sizeof fields);
                    native_sources[body-1]=word(world_draws+MNM_TD_ROWS+(body-1)*MNM_TD_PLAN_ROW_BYTES);
                }
            }
            const u32 after=word(visit+12);
            if (after!=half((const u8*)(cell+8))) {
                *(u8*)(cell+8)=(u8)after;
                *(u8*)(cell+9)=(u8)(after>>8);
            }
        }
        saved->continuation=0x4f8e94;
    } else saved->continuation=0x4f8f8d;
    if (!frame->native_count && nextBody)
        MnmPublishedLightUsedV1(MNM_PL_WORLD,frame->light_serial,frame->light_bytes-MNM_WPR_LIGHT_REFERENCE_BYTES);
    frame->native_count=nextBody;
    frame->early_count+=end-begin;
    frame->visit_rows=end;
    ++frame->visit_index;
    SetLastError(error);
    return 1;
}

static void __attribute__((naked)) world_visit_entry(void) {
    __asm__ volatile(
        "pushfl\n\t"
        "pushal\n\t"
        "pushl %esp\n\t"
        "calll _world_append_visit\n\t"
        "addl $4, %esp\n\t"
        "testl %eax, %eax\n\t"
        "jz 1f\n\t"
        "popal\n\t"
        "popfl\n\t"
        "retl\n"
        "1:\n\t"
        "popal\n\t"
        "popfl\n\t"
        "movl 0x31(%esi), %ecx\n\t"
        "shll %cl, %ebx\n\t"
        "retl");
}
