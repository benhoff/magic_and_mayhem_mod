/* Pure native UI policy; callers provide the pinned image and real uptime. */
static int campaign_ui_bytes(const u8* a,const u8* b,u32 n){
    while(n--)if(*a++!=*b++)return 0;return 1;
}
static int campaign_ui_entry_matches(u32 base,const u8* period,const u8* draw,const u8* call,const u8* epilogue){
    const u8 p[]={0x8b,0x3d,0x95,0xbe,0x6d,0};
    const u8 d[]={0x8b,0x96,0xa1,0x08,0,0};
    const u8 c[]={0xe8,0x42,0xf5,0xff,0xff};
    const u8 e[]={0x5f,0x5e,0x5d,0x5b,0xc2,4,0};
    return base==0x400000&&campaign_ui_bytes(period,p,6)&&campaign_ui_bytes(draw,d,6)&&
        campaign_ui_bytes(call,c,5)&&campaign_ui_bytes(epilogue,e,7);
}
static u32 campaign_ui_next_logic(u32 now,u32 due,int active){
    return !active||(i32)(now-due)>50?now+50:due+50;
}
static u32 campaign_ui_interpolate(u32 old,u32 current,int same_route,u32 elapsed){
    if(!same_route||old<=4||!current||old-current!=4)return current;
    if(elapsed>50)elapsed=50;
    return old-4*elapsed/50;
}
