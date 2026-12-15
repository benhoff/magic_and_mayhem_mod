/* No-CD evaluator after model lookup. Guest addresses are only private slot
 * hints. Every reuse verifies the training epoch, session, and layer headers
 * before reusing uploaded numeric weights, or re-uploads on any change. */
typedef struct {u32 begin,end;} NavEnergyWindow;
typedef struct {
    u32 descriptor,session,train_epoch,dimension,layers,begin,end;
    u32 observations[MNM_AI_EVAL_LAYERS];
    u32 outside[MNM_AI_EVAL_LAYERS];
    u32 nodes[MNM_AI_EVAL_LAYERS];
    u32 rows[MNM_AI_EVAL_LAYERS];
    u32 first_weight[MNM_AI_EVAL_LAYERS];
} NavEvalSlotCache;
static NavEvalSlotCache nav_eval_cache[MNM_AI_EVAL_SLOTS];
static u32 nav_eval_next;
static u32 nav_eval_train_epoch __asm__("mnm_energy_eval_train_epoch") __attribute__((used));
static u32 nav_eval_pending_output,nav_eval_pending_layers,nav_eval_expected_flags;
static u32 nav_eval_normalized,nav_eval_energy[MNM_AI_EVAL_LAYERS],nav_eval_prob[MNM_AI_EVAL_LAYERS];
static u32 nav_eval_minimum;
static u32 nav_eval_raw_pending __asm__("mnm_energy_eval_raw_pending") __attribute__((used));
static u32 nav_eval_output_pending __asm__("mnm_energy_eval_output_pending") __attribute__((used));

/* A result may skip x87 normalization only after the guest has witnessed
 * these exact raw energies, final words and incoming sticky flags. */
#define MNM_NORMALIZATION_WITNESSES 32u
typedef struct {
    u32 layers, before, after;
    u32 energy[MNM_AI_EVAL_LAYERS], probability[MNM_AI_EVAL_LAYERS];
} NavNormalizationWitness;
static NavNormalizationWitness nav_eval_witnesses[MNM_NORMALIZATION_WITNESSES];
static u32 nav_eval_witness_next,nav_eval_normalization_seen,nav_eval_normalization_before;

static int normalization_bits_match(const NavNormalizationWitness* witness,u32 before,u32 layers){
    if(witness->layers!=layers||witness->before!=before)return 0;
    for(u32 i=0;i<layers;++i)
        if(witness->energy[i]!=nav_eval_energy[i]||witness->probability[i]!=nav_eval_prob[i])return 0;
    return 1;
}

static void remember_normalization(u32 after){
    const u32 before=nav_eval_normalization_before,layers=nav_eval_pending_layers;
    if((after&before)!=before||((before^after)&~0x20u))return;
    for(u32 i=0;i<MNM_NORMALIZATION_WITNESSES;++i)
        if(normalization_bits_match(nav_eval_witnesses+i,before,layers))return;
    NavNormalizationWitness* witness=nav_eval_witnesses+nav_eval_witness_next;
    *witness=(NavNormalizationWitness){.layers=layers,.before=before,.after=after};
    for(u32 i=0;i<layers;++i){
        witness->energy[i]=nav_eval_energy[i];
        witness->probability[i]=nav_eval_prob[i];
    }
    nav_eval_witness_next=(nav_eval_witness_next+1)%MNM_NORMALIZATION_WITNESSES;
}

static int proven_normalization(u32* final_flags){
    if(!nav_eval_normalized)return 0;
    for(u32 i=0;i<MNM_NORMALIZATION_WITNESSES;++i){
        const NavNormalizationWitness* witness=nav_eval_witnesses+i;
        if(!normalization_bits_match(witness,nav_eval_expected_flags,nav_eval_pending_layers))continue;
        if((witness->after^nav_eval_expected_flags)&&!nav_energy_host_precision_flag)return 0;
        *final_flags=witness->after;
        return 1;
    }
    return 0;
}

/* Readability proofs last only for this synchronous copy. A writable result
 * is checked separately so a cached read-only model region cannot admit it. */
static int nav_eval_span(NavEnergyWindow* window,u32 address,u32 bytes,int writable){
    if(!address||!bytes||bytes>0xffffffffu-address)return 0;
    const u32 end=address+bytes;
    if(window&&address>=window->begin&&end<=window->end)return 1;
    while(address<end){
        u32 memory[7];
        if(VirtualQuery((const void*)address,memory,sizeof(memory))!=sizeof(memory)||
           memory[4]!=0x1000||(memory[5]&0x100)||memory[0]>address||
           memory[3]>0xffffffffu-memory[0])return 0;
        const u32 protection=memory[5]&0xff;
        if(protection!=4&&protection!=8&&protection!=0x40&&protection!=0x80&&
           (writable||(protection!=2&&protection!=0x20)))return 0;
        const u32 next=memory[0]+memory[3];
        if(next<=address)return 0;
        if(window)*window=(NavEnergyWindow){memory[0],next};
        address=next;
    }
    return 1;
}

static void nav_eval_copy_words(u32* dest,u32 source,u32 words,u32* changed){
    const u32* src=(const u32*)source;
    for(u32 i=0;i<words;++i){
        const u32 value=src[i];
        if(dest[i]!=value){dest[i]=value;*changed=1;}
    }
}

static int nav_eval_prepare(MnmAiEvaluatorV1* eval,u32 frame,u32 layers){
    const u32 descriptor=get((const void*)(frame+0x14));
    const u32 input=get((const void*)(frame+0xe4)),output=get((const void*)(frame+0xec));
    NavEnergyWindow window={0,0};
    if(!nav_eval_span(&window,descriptor,20,0)||!nav_eval_span(&window,input,12,0)||
       !nav_eval_span(0,output,layers*4,1))return 0;
    const u32 dimension=get((const void*)descriptor),begin=get((const void*)(descriptor+12));
    const u32 end=get((const void*)(descriptor+16)),features=get((const void*)(input+4));
    if(!dimension||dimension>MNM_AI_EVAL_DIMENSION||end-begin!=layers*40||
       get((const void*)(input+8))-features!=dimension*4||
       !nav_eval_span(&window,begin,layers*40,0)||!nav_eval_span(&window,features,dimension*4,0))return 0;
    u32 slot=0;
    while(slot<MNM_AI_EVAL_SLOTS&&nav_eval_cache[slot].descriptor!=descriptor)++slot;
    const int new_slot=slot==MNM_AI_EVAL_SLOTS;
    if(new_slot)slot=nav_eval_next;
    NavEvalSlotCache* cache=nav_eval_cache+slot;
    MnmAiEvalModelV1* model=eval->models+slot;
    if(!new_slot&&cache->session==session&&cache->train_epoch==nav_eval_train_epoch&&
       cache->dimension==dimension&&cache->layers==layers&&
       cache->begin==begin&&cache->end==end&&
       model->dimension==dimension&&model->layers==layers){
        int fast_hit=1;
        for(u32 i=0;i<layers;++i){
            const u32 entry=begin+40*i;
            const u32 observations=get((const void*)entry);
            if(observations<0x00800000u||observations>=0x7f800000u){return 0;}
            const u32 nodes=get((const void*)(entry+8)),rows=get((const void*)(entry+28));
            const u32 outside=get((const void*)(entry+20));
            if(observations!=cache->observations[i]||outside!=cache->outside[i]||
               nodes!=cache->nodes[i]||rows!=cache->rows[i]){
                fast_hit=0;
                break;
            }
            const u32 first_weight=nav_eval_span(&window,rows,8,0)?get((const void*)(rows+4)):0u;
            if(!first_weight||first_weight!=cache->first_weight[i]){
                fast_hit=0;
                break;
            }
        }
        if(fast_hit){
            const u32* fsrc=(const u32*)features;
            for(u32 i=0;i<dimension;++i)eval->features[i]=fsrc[i];
            eval->slot=slot;
            ++eval->reused;
            return 1;
        }
    }
    u32 changed=new_slot||model->dimension!=dimension||model->layers!=layers;
    NavEvalSlotCache next_cache;
    next_cache.descriptor=descriptor;
    next_cache.session=session;
    next_cache.train_epoch=nav_eval_train_epoch;
    next_cache.dimension=dimension;
    next_cache.layers=layers;
    next_cache.begin=begin;
    next_cache.end=end;
    for(u32 i=0;i<layers;++i){
        const u32 entry=begin+40*i;
        const u32 observations=get((const void*)entry);
        if(observations<0x00800000u||observations>=0x7f800000u)return 0;
        MnmAiEvalLayerV1* layer=model->layer+i;
        const u32 nodes=get((const void*)(entry+8)),rows=get((const void*)(entry+28));
        const u32 node_bytes=dimension*MNM_AI_EVAL_NODE_WORDS*4;
        if(get((const void*)(entry+12))-nodes!=node_bytes||
           get((const void*)(entry+32))-rows!=dimension*16||
           !nav_eval_span(&window,nodes,node_bytes,0)||!nav_eval_span(&window,rows,dimension*16,0))return 0;
        nav_eval_copy_words(&layer->outside,entry+20,1,&changed);
        nav_eval_copy_words(layer->nodes,nodes,dimension*MNM_AI_EVAL_NODE_WORDS,&changed);
        next_cache.observations[i]=observations;
        next_cache.outside[i]=layer->outside;
        next_cache.nodes[i]=nodes;
        next_cache.rows[i]=rows;
        next_cache.first_weight[i]=get((const void*)(rows+4));
        for(u32 row=0;row<dimension;++row){
            const u32 weight=get((const void*)(rows+row*16+4));
            if(get((const void*)(rows+row*16+8))-weight!=dimension*4||
               !nav_eval_span(&window,weight,dimension*4,0))return 0;
            nav_eval_copy_words(layer->weights+row*dimension,weight,dimension,&changed);
        }
    }
    const u32* fsrc=(const u32*)features;
    for(u32 i=0;i<dimension;++i)eval->features[i]=fsrc[i];
    model->dimension=dimension;
    model->layers=layers;
    *cache=next_cache;
    eval->slot=slot;
    if(new_slot)nav_eval_next=(slot+1)%MNM_AI_EVAL_SLOTS;
    if(changed)++eval->uploaded;
    else ++eval->reused;
    return 1;
}

static int nav_eval_scores(u32* saved){
    MnmAiEvaluatorV1* eval=nav_energy_host_evaluator;
    if(!eval||eval->disagreed||nav_eval_output_pending||!nav_energy_host_ready())return 0;
    const u32 frame=saved[3]+4,layers=saved[1];
    u16 cw,sw;
    __asm__ volatile("fnstcw %0; fnstsw %1":"=m"(cw),"=m"(sw));
    if(layers<2||layers>MNM_AI_EVAL_LAYERS||layers!=get((const void*)(frame+0xe8))||
       get((const void*)(frame+0x24))||(cw&0xf3f)!=0x23f||
       !nav_eval_prepare(eval,frame,layers)){
        ++eval->refused;
        return 0;
    }
    nav_energy_host->dimension=0;
    if(!nav_energy_host_exchange(nav_energy_host,0,0,0))return 0;
    if(eval->accepted!=1||eval->inexact>1||eval->normalized>1||!mnm_energy_operand(eval->minimum)){
        ++eval->refused;
        return 0;
    }
    for(u32 i=0;i<layers;++i)
        if(!mnm_energy_operand(eval->energy[i])){++eval->refused;return 0;}
    if(eval->inexact&&!nav_energy_host_precision_known){
        nav_energy_host_precision_flag=nav_energy_host_precision();
        nav_energy_host_precision_known=1;
    }
    const u16 precision=eval->inexact?nav_energy_host_precision_flag:0;
    nav_eval_expected_flags=(sw&0x3f)|precision;
    nav_eval_pending_output=get((const void*)(frame+0xec));
    nav_eval_pending_layers=layers;
    nav_eval_minimum=eval->minimum;
    nav_eval_normalized=eval->normalized;
    for(u32 i=0;i<layers;++i){
        nav_eval_energy[i]=eval->energy[i];
        nav_eval_prob[i]=eval->probability[i];
    }
    nav_eval_normalization_seen=0;
    nav_eval_output_pending=1;
    if(eval->mode==MNM_AI_EVAL_SHADOW||eval->matched<MNM_AI_EVAL_MATCHES){
        nav_eval_raw_pending=1;
        return 0;
    }
    u32 final_flags=nav_eval_expected_flags;
    const int full=proven_normalization(&final_flags);
    if((final_flags&0x20)&&!(sw&0x20)){
        const u32 three=0x40400000u;
        __asm__ volatile("fld1; fdivs %0; fstp %%st(0)"::"m"(three):"st");
    }
    ++eval->applied;
    if(full){
        for(u32 i=0;i<layers;++i)put((void*)(nav_eval_pending_output+i*4),nav_eval_prob[i]);
        ++eval->normalized_applied;
        nav_eval_output_pending=0;
        return 2;
    }
    for(u32 i=0;i<layers;++i)put((void*)(nav_eval_pending_output+i*4),nav_eval_energy[i]);
    put((void*)(frame+0x1c),nav_eval_minimum);
    return 1;
}

static int nav_eval_attempt(u32* saved) __asm__("mnm_energy_eval_attempt") __attribute__((used));
static int nav_eval_attempt(u32* saved){
    const u32 error=GetLastError();
    const int apply=nav_eval_scores(saved);
    SetLastError(error);
    return apply;
}
static void nav_eval_compare_energy(u32 frame) __asm__("mnm_energy_eval_energy") __attribute__((used));
static void nav_eval_compare_energy(u32 frame){
    if(get((const void*)(frame+0xec))!=nav_eval_pending_output)return;
    u16 status;
    __asm__ volatile("fnstsw %0":"=m"(status));
    nav_eval_normalization_seen=1;
    nav_eval_normalization_before=status&0x3f;
    if(!nav_eval_raw_pending)return;
    int exact=(status&0x3f)==nav_eval_expected_flags&&get((const void*)(frame+0x1c))==nav_eval_minimum;
    for(u32 i=0;i<nav_eval_pending_layers;++i)
        exact&=get((const void*)(nav_eval_pending_output+i*4))==nav_eval_energy[i];
    if(exact)++nav_energy_host_evaluator->matched;
    else ++nav_energy_host_evaluator->disagreed;
    nav_eval_raw_pending=0;
}
static void nav_eval_compare_output(u32 frame) __asm__("mnm_energy_eval_output") __attribute__((used));
static void nav_eval_compare_output(u32 frame){
    const u32 output=get((const void*)(frame+0xf0));
    if(output!=nav_eval_pending_output)return;
    if(nav_eval_raw_pending)++nav_energy_host_evaluator->disagreed;
    int exact=nav_eval_normalized;
    for(u32 i=0;i<nav_eval_pending_layers;++i)
        exact&=get((const void*)(output+i*4))==nav_eval_prob[i];
    if(exact){
        ++nav_energy_host_evaluator->normalized_matched;
        if(nav_eval_normalization_seen&&!nav_energy_host_evaluator->disagreed){
            u16 status;
            __asm__ volatile("fnstsw %0":"=m"(status));
            remember_normalization(status&0x3f);
        }
    }
    else ++nav_energy_host_evaluator->normalized_disagreed;
    nav_eval_raw_pending=nav_eval_output_pending=0;
}

static const u32 nav_eval_body __asm__("mnm_energy_eval_body") __attribute__((used))=0x4768fd;
static const u32 nav_eval_normalize __asm__("mnm_energy_eval_normalize") __attribute__((used))=0x476a99;
static const u32 nav_eval_cleanup __asm__("mnm_energy_eval_cleanup") __attribute__((used))=0x476a92;
static const u32 nav_eval_normalize_resume __asm__("mnm_energy_eval_normalize_resume") __attribute__((used))=0x476a9f;
static const u32 nav_eval_return_resume __asm__("mnm_energy_eval_return_resume") __attribute__((used))=0x476b1c;
static const u32 nav_eval_train_resume __asm__("mnm_energy_eval_train_resume") __attribute__((used))=0x477067;

static void __attribute__((naked)) nav_entry_energy_eval_train(void){
    __asm__ volatile(
        "pushfl\n incl mnm_energy_eval_train_epoch\n popfl\n"
        "pushl $-1\n pushl $0x5bf8a8\n jmp *mnm_energy_eval_train_resume\n");
}

static void __attribute__((naked)) nav_entry_energy_eval(void){
    __asm__ volatile(
        "pushfl\n pushal\n movl %esp,%ebx\n subl $143,%esp\n andl $-16,%esp\n"
        "movups %xmm0,0(%esp)\n movups %xmm1,16(%esp)\n movups %xmm2,32(%esp)\n movups %xmm3,48(%esp)\n"
        "movups %xmm4,64(%esp)\n movups %xmm5,80(%esp)\n movups %xmm6,96(%esp)\n movups %xmm7,112(%esp)\n"
        "subl $12,%esp\n pushl %ebx\n call mnm_energy_eval_attempt\n addl $16,%esp\n"
        "movups 0(%esp),%xmm0\n movups 16(%esp),%xmm1\n movups 32(%esp),%xmm2\n movups 48(%esp),%xmm3\n"
        "movups 64(%esp),%xmm4\n movups 80(%esp),%xmm5\n movups 96(%esp),%xmm6\n movups 112(%esp),%xmm7\n"
        "testl %eax,%eax\n movl %ebx,%esp\n jz 1f\n"
        "cmpl $2,%eax\n je 2f\n popal\n popfl\n jmp *mnm_energy_eval_normalize\n"
        "2: popal\n popfl\n jmp *mnm_energy_eval_cleanup\n"
        "1: popal\n popfl\n xorl %ebx,%ebx\n xorl %edi,%edi\n cmpl %ebx,%esi\n jmp *mnm_energy_eval_body\n");
}

/* The two comparison handlers are integer-only aside from FNSTSW. */
#define MNM_EVAL_COMPARE_HOOK(name,pending,handler,replay,destination) \
static void __attribute__((naked)) name(void){ \
    __asm__ volatile("pushfl\n cmpl $0," pending "\n je 1f\n" \
                     "pushal\n leal 36(%esp),%eax\n pushl %eax\n call " handler "\n" \
                     "addl $4,%esp\n popal\n 1: popfl\n" replay "jmp *" destination "\n"); \
}
MNM_EVAL_COMPARE_HOOK(nav_entry_energy_eval_normalize,"mnm_energy_eval_output_pending","mnm_energy_eval_energy",
                      "flds 0x5c5bb0\n","mnm_energy_eval_normalize_resume")
MNM_EVAL_COMPARE_HOOK(nav_entry_energy_eval_return,"mnm_energy_eval_output_pending","mnm_energy_eval_output",
                      "movl 0xd4(%esp),%ecx\n","mnm_energy_eval_return_resume")
#undef MNM_EVAL_COMPARE_HOOK
