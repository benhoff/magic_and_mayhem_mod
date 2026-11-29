#ifndef MNM_ROUTE_WORLD_WINDOW_H
#define MNM_ROUTE_WORLD_WINDOW_H
/* MNMWLD02 uses the MNMWLD01 directory and the same original cell records.
 * The cells block contains a square centered on the request actor, over every
 * vertical layer. X and Y wrap. Storage is in z/y/x order. Other blocks keep
 * their original layouts. An absent cell is a refusal, never a terrain value.
 * MNMWLD03 replaces the original terrain rows with two little-endian words
 * holding the acknowledged terrain ring sequence and required catalog count.
 * The referenced revision must resolve before the request can be replayed. */
enum { MNM_ROUTE_WINDOW_RADIUS=20, MNM_ROUTE_WINDOW_SIDE=2*MNM_ROUTE_WINDOW_RADIUS+1,
       MNM_ROUTE_WINDOW_MIN_LAYERS=24, MNM_ROUTE_WINDOW_MAX_LAYERS=25,
       MNM_ROUTE_TERRAIN_REFERENCE_BYTES=8, MNM_ROUTE_TERRAIN_REFERENCE_TAG=0x3330444c };

static inline int mnm_route_window_supported_depth(unsigned layers){
    return layers>=MNM_ROUTE_WINDOW_MIN_LAYERS&&layers<=MNM_ROUTE_WINDOW_MAX_LAYERS;
}
#endif
