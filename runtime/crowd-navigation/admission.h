/* Input-only admission diagnostics. No tick IO or permissive guard fallback. */
static HANDLE crowd_admission_file;
static u32 crowd_admission_started,crowd_admission_count,crowd_admission_rows[64][16];
static void crowd_admission(u32 stage,const CrowdFrame* f,u32 mask,u32 slot){
    if(crowd_admission_count==64)return;
    if(!crowd_admission_started){
        crowd_admission_started=1;char path[2048];u32 n=GetEnvironmentVariableA("MNM_CROWD_ADMISSION_TRACE",path,sizeof(path));
        if(!n||n>=sizeof(path))return;
        crowd_admission_file=CreateFileA(path,0x40000000,1,0,1,0x80,0);
        if(crowd_admission_file==(HANDLE)-1){crowd_admission_file=0;return;}
        const u32 h[]={0x434d4e4d,0x314d4441,1,64};u32 wrote=0; /* MNMCADM1 */
        if(!WriteFile(crowd_admission_file,h,16,&wrote,0)||wrote!=16){CloseHandle(crowd_admission_file);crowd_admission_file=0;return;}
    }
    if(!crowd_admission_file)return;
    u32* r=crowd_admission_rows[crowd_admission_count];for(u32 i=0;i<16;++i)r[i]=0;
    r[0]=++crowd_admission_count;r[1]=stage;r[2]=get((void*)0x6c4830);r[3]=mask;
    r[4]=get((void*)0x6c5494);r[5]=get((void*)0x6c5498);r[6]=get((void*)0x6c549c);
    r[7]=get((void*)0x5e1780);r[8]=get((void*)0x6c54a0);r[9]=get((void*)0x6a5134);r[10]=get((void*)0x6903e8);
    r[11]=f->request.count;r[12]=slot;
    if(stage==8&&slot<snapshot.count){u8* p=(void*)(f->pool+slot*0xe4b);u8* t=(void*)get(p+0xac);
        if(readable(t,0x48)){r[13]=get(t+0x3c);r[14]=get(t+0x44);r[15]=get(t+12);}}
    u32 wrote=0;if(!WriteFile(crowd_admission_file,r,64,&wrote,0)||wrote!=64){CloseHandle(crowd_admission_file);crowd_admission_file=0;}
}
static void crowd_admission_close(void){
    if(!crowd_admission_file)return;u32 wrote=0;
    const u32 end[]={0x454d4e4d,0x3130444e,crowd_admission_count,0};WriteFile(crowd_admission_file,end,16,&wrote,0);
    CloseHandle(crowd_admission_file);crowd_admission_file=0;
}
