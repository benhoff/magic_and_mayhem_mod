/* Input-path open, bounded tick memory, normal-detach flush. Independent of
 * navigation diagnostics so missing files cannot change gameplay policy. */
static HANDLE yield_file;
static u32 yield_trace_started,yield_records,yield_rows[64][32];
static void yield_open(void){
    if(!yield_enabled||yield_trace_started)return;
    yield_trace_started=1;char path[2048];u32 n=GetEnvironmentVariableA("MNM_CROWD_YIELD_TRACE",path,sizeof(path));
    if(!n||n>=sizeof(path))return;
    yield_file=CreateFileA(path,0x40000000,1,0,1,0x80,0);
    if(yield_file==(HANDLE)-1){yield_file=0;return;}
    const u32 header[]={0x594d4e4d,0x31444c45,2,128};u32 wrote=0; /* MNMYELD1 */
    if(!WriteFile(yield_file,header,16,&wrote,0)||wrote!=16){CloseHandle(yield_file);yield_file=0;}
}
static void yield_close(void){
    if(!yield_file)return;u32 wrote=0;
    if(WriteFile(yield_file,yield_rows,yield_records*128,&wrote,0)&&wrote==yield_records*128){
        const u32 end[]={0x454d4e4d,0x3130444e,yield_records,0}; /* MNMEND01 */
        WriteFile(yield_file,end,16,&wrote,0);
    }CloseHandle(yield_file);yield_file=0;
}
static void yield_log(u32 kind,const MnmIdleYieldRequest* r,const MnmIdleYieldPlan* p,u32 attempts){
    if(!yield_file||yield_records==64)return;
    u32* row=yield_rows[yield_records];for(u32 i=0;i<32;++i)row[i]=0;
    row[0]=++yield_records;row[1]=kind;row[2]=r->tick;row[3]=r->session;row[4]=r->order;
    row[5]=r->mover.slot;row[6]=r->blocker.slot;row[7]=r->blocker.generation;row[8]=r->intent;row[9]=attempts;
    copy(row+10,&r->blocker.position,12);copy(row+13,&p->goal,12);row[16]=p->probes;
    row[17]=snapshot.owner;row[18]=r->blocker.width;row[19]=r->blocker.height;copy(row+20,&r->blocker_fine,12);
    row[23]=GetTickCount(); /* Same process clock as passive GP pose samples. */
}
