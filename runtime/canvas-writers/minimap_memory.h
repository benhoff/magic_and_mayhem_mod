/* Minimap memory checks. The fog region is local to a single terrain source
 * copy, which runs on the original draw thread without intervening callbacks. */
struct MinimapRegion {
    u32 begin, end;
};

static int minimap_query_region(u32 at, int write, struct MinimapRegion* region){
    u32 memory[7];
    if(VirtualQuery((const void*)(uintptr_t)at,memory,sizeof(memory))!=sizeof(memory) ||
       memory[4]!=0x1000 || (memory[5]&0x101) || !(memory[5]&0xee) ||
       (write && !(memory[5]&0xcc)) || memory[0]>at ||
       !memory[3] || memory[0]>0xffffffffu-memory[3] || memory[0]+memory[3]<=at)
        return 0;
    *region=(struct MinimapRegion){memory[0],memory[0]+memory[3]};
    return 1;
}

static int minimap_fog_readable(u32 at, struct MinimapRegion* region){
    if(!at || at==0xffffffffu)return 0;
    if(at>=region->begin && at<region->end)return 1;
    /* A guarded owned span is an exact-address exception. Only VirtualQuery
     * can establish the fully readable region used by subsequent cells. */
    if(cpu_history_guard_span((const void*)(uintptr_t)at,1))return 1;
    return minimap_query_region(at,0,region);
}
