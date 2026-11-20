/* Explicit diagnostic only: bounded first-chance failure context, no recovery. */
#include "../drawing-api-census/exception_i386.h"
static HANDLE campaign_restart_fault_file;
static volatile u32 campaign_restart_fault_written;
static i32 WIN campaign_restart_fault(struct ApiExceptionPointers* pointers){
    if(!campaign_restart_fault_file||!pointers||!pointers->record||!pointers->context||
       pointers->record->code!=0xc0000005u||pointers->context->eip!=0x5075f7||
       !__sync_bool_compare_and_swap(&campaign_restart_fault_written,0,1))return 0;
    u32 error=GetLastError(),row[96],done;volatile u32* clear=row;
    for(u32 i=0;i<96;++i)clear[i]=0;
    struct ApiContextI386* c=pointers->context;
    copy(row,"MNMRFLT1",8);row[2]=1;row[3]=sizeof(row);row[4]=GetCurrentThreadId();
    row[5]=c->eip;row[6]=c->ecx;row[7]=c->eax;row[8]=c->ebx;row[9]=c->edx;
    row[10]=c->esi;row[11]=c->edi;row[12]=c->ebp;row[13]=c->esp;
    row[14]=get((void*)0x6def58);row[15]=get((void*)0x6df180);
    if(readable((void*)c->esp,256))copy(row+16,(void*)c->esp,256);
    if(readable((void*)c->ecx,0xb0)){
        row[80]=get((void*)c->ecx);row[81]=get((void*)(c->ecx+4));
        row[82]=get((void*)(c->ecx+0xa8));row[83]=get((void*)(c->ecx+0xac));
    }
    row[84]=get((void*)0x6c4830);row[85]=get((void*)0x6f34e0);
    WriteFile(campaign_restart_fault_file,row,sizeof(row),&done,0);
    CloseHandle(campaign_restart_fault_file);campaign_restart_fault_file=0;
    SetLastError(error);return 0;
}
static int campaign_restart_fault_open(void){
    char path[2048];u32 n=GetEnvironmentVariableA("MNM_MENU_RESTART_FAULT_TRACE",path,sizeof(path));
    if(!n)return 1;
    if(n>=sizeof(path))return 0;
    typedef void* (WIN *InstallFn)(u32,void*);
    InstallFn install=(InstallFn)GetProcAddress(GetModuleHandleA("kernel32.dll"),"AddVectoredExceptionHandler");
    if(!install)return 0;
    campaign_restart_fault_file=CreateFileA(path,0x40000000,1,0,1,0x80,0);
    if(campaign_restart_fault_file==(HANDLE)-1){campaign_restart_fault_file=0;return 0;}
    return install(1,(void*)&campaign_restart_fault)!=0;
}
