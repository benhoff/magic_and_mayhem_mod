#pragma once

/* No-CD 0x4eadf0 snaps the incoming depth anchor to cells. The target
 * contributes its layer. Facing selects the candidate adjacent cell. */
static int redcap_nearest_cell(int origin,int candidate,int extent) {
    const int delta=candidate-origin;
    if (delta>extent/2) return candidate-extent;
    if (delta< -extent/2) return candidate+extent;
    return candidate;
}

static int redcap_adjacent_cell(int cell,int step,int extent) {
    const int next=cell+step;
    if (next<0) return next+extent;
    if (next>=extent) return next-extent;
    return next;
}

static void redcap_combat_anchor(u32 view,u32 facing,int actor_x,int actor_y,
                                 int map_x,int map_y,u32 target_layer,
                                 int* depth_x,int* depth_y,u32* depth_z) {
    static const int facing_x[]={0,1,1,1,0,-1,-1,-1};
    static const int facing_y[]={-1,-1,0,1,1,1,0,-1};
    u32 layer=*depth_z;
    int stepped=0;
    if (target_layer==0xffffffffu || target_layer>=layer) {
        stepped=target_layer!=0xffffffffu && target_layer>layer;
        if (stepped) ++layer;
        const int next_x=redcap_nearest_cell(actor_x,
            redcap_adjacent_cell(*depth_x,facing_x[facing],map_x),map_x);
        const int next_y=redcap_nearest_cell(actor_y,
            redcap_adjacent_cell(*depth_y,facing_y[facing],map_y),map_y);
        if (view==0 || view==3 ? next_x>actor_x : next_x<actor_x) {
            *depth_x=next_x;
            stepped=1;
        }
        if (view<2 ? next_y>actor_y : next_y<actor_y) {
            *depth_y=next_y;
            stepped=1;
        }
    }
    *depth_z=layer*16-2*stepped;
}

