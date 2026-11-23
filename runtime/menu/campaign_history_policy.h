/* Intentional campaign policy. These are values, not original engine layouts. */
#ifndef MNM_CAMPAIGN_HISTORY_POLICY_H
#define MNM_CAMPAIGN_HISTORY_POLICY_H
enum { HISTORY_REALMS=3,HISTORY_REGIONS=19,HISTORY_ITEMS=21,HISTORY_LIMIT=1000000000u };
typedef struct {
    u32 known,best,difficulty,ingredients,cache_kind,cache_size;
    u8 cache_hash[32];
    u32 available,catalog_known;
} HistoryResult;
static int history_result_valid(const HistoryResult* r){
    u32 hash=0;for(u32 i=0;i<32;++i)hash|=r->cache_hash[i];
    return r->known<=1&&r->best<=HISTORY_LIMIT&&r->difficulty<4&&
        !(r->ingredients&~0x1fffffu)&&r->cache_kind<=2&&r->cache_size<=256u*1024u*1024u&&
        (r->known||(!r->best&&!r->difficulty&&!r->ingredients))&&
        (r->cache_kind?(r->cache_size>12&&hash):(!r->cache_size&&!hash))&&
        !(r->available&~0x1fffffu)&&r->catalog_known<=1&&(!r->available||r->catalog_known);
}
static u32 history_improvement(HistoryResult* r,u32 score,u32 difficulty,u32 ingredients){
    if(score>HISTORY_LIMIT||difficulty>3||(ingredients&~0x1fffffu))return 0;
    u32 reward=score>r->best?score-r->best:0;
    if(!r->known||score>r->best||(score==r->best&&difficulty>r->difficulty))r->difficulty=difficulty;
    if(score>r->best)r->best=score;
    r->known=1;r->ingredients|=ingredients;return reward;
}
#endif
