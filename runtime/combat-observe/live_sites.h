typedef struct {unsigned address,length,target;unsigned char bytes[12];} MnmLiveSite;
extern void combat_live_birth(void);
unsigned combat_live_birth_continue=0x5063a7;
extern void combat_live_target(void);
unsigned combat_live_target_continue=0x50aa30;
extern void combat_live_duplicate(void);
unsigned combat_live_duplicate_continue=0x50adad;
extern void combat_live_move_active(void);
unsigned combat_live_move_active_continue=0x50fc71;
extern void combat_live_move_still(void);
unsigned combat_live_move_still_continue=0x50fc9f;
extern void combat_live_coordinate(void);
unsigned combat_live_coordinate_continue=0x50cb8c;
extern void combat_live_submit(void);
unsigned combat_live_submit_continue=0x537bd5;
extern void combat_live_death(void);
unsigned combat_live_death_continue=0x50cdc6;
static const MnmLiveSite combat_live_sites[]={
 {0x5063a1,6, (unsigned)&combat_live_birth,{0x8b,0xd,0x80,0xf1,0x6d,0x0}},
 {0x50aef2,5, (unsigned)&combat_live_target,{0xe8,0x39,0xfb,0xff,0xff}},
 {0x50ada6,7, (unsigned)&combat_live_duplicate,{0x5f,0x5e,0xb8,0x1,0x0,0x0,0x0}},
 {0x50fc67,10, (unsigned)&combat_live_move_active,{0xc7,0x86,0x6f,0xb,0x0,0x0,0x1,0x0,0x0,0x0}},
 {0x50fc99,6, (unsigned)&combat_live_move_still,{0x89,0xae,0x6f,0x9,0x0,0x0}},
 {0x50cb85,7, (unsigned)&combat_live_coordinate,{0x8b,0x4,0x95,0x42,0xb9,0x6c,0x0}},
 {0x537bd0,5, (unsigned)&combat_live_submit,{0x8b,0x41,0x34,0x85,0xc0}},
 {0x50cdc0,6, (unsigned)&combat_live_death,{0x53,0x56,0x8b,0xf1,0x33,0xdb}},
};
