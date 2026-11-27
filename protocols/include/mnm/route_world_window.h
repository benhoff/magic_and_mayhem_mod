#ifndef MNM_ROUTE_WORLD_WINDOW_H
#define MNM_ROUTE_WORLD_WINDOW_H
/* MNMWLD02 uses the MNMWLD01 directory and the same original cell records.
 * The cells block contains a square centered on the request actor, over every
 * vertical layer. X and Y wrap. Storage is in z/y/x order. Other blocks keep
 * their original layouts. An absent cell is a refusal, never a terrain value. */
enum { MNM_ROUTE_WINDOW_RADIUS=20, MNM_ROUTE_WINDOW_SIDE=2*MNM_ROUTE_WINDOW_RADIUS+1 };
#endif
