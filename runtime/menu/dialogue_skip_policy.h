/* Native convenience policy, not a recovered engine rule. No seen-history. */
typedef struct {
    u32 active, started, pages, last_event, have_event;
} DialogueSkip;
static void dialogue_skip_cancel(DialogueSkip* s){s->active=0;}
static void dialogue_skip_request(DialogueSkip* s,u32 now,int available){
    /* Repeated keydown cannot restart or extend an existing request. */
    if(s->active||!available)return;
    s->active=1;s->started=now;s->pages=0;s->have_event=0;
}
static int dialogue_skip_step(DialogueSkip* s,u32 now,int owner,int open,int closing,int ready,u32 event){
    if(!s->active)return 0;
    if(!owner||!open||closing||now-s->started>=30000u||s->pages>=128u){
        dialogue_skip_cancel(s);return 0;
    }
    if(!ready||(s->have_event&&s->last_event==event))return 0;
    s->last_event=event;s->have_event=1;++s->pages;return 1;
}
