/* Source spell knowledge and wait reduction in the pinned No-CD World. */
#define WIZARD_AVAILABILITY_SITE 0x40a950
static const u8 wizard_availability_bytes[] = {0x83, 0xec, 0x08, 0x53, 0x8b, 0x5c, 0x24, 0x14};
static const u32 wizard_availability_resume __asm__("mnm_wizard_availability_resume")
    __attribute__((used)) = WIZARD_AVAILABILITY_SITE + sizeof(wizard_availability_bytes);

enum { WIZARD_OBSERVED_SPELL = 0x6b13ed, WIZARD_OBSERVED_ROW = 8 };
enum { WIZARD_AVAILABILITY_CALLS, WIZARD_AVAILABILITY_FORWARDED, WIZARD_AVAILABILITY_KNOWN,
       WIZARD_AVAILABILITY_WAITS, WIZARD_AVAILABILITY_COUNTS };

typedef int (THIS *WizardObservedWait)(const u8*, u32, u32);

static int wizard_availability_enabled;
static u32 wizard_availability_counts[WIZARD_AVAILABILITY_COUNTS];
static char wizard_availability_result[2048];

static u8 wizard_availability(u8* peers, u8* leaf, u32 spell, int* wait) {
    put(wait, READINESS_NEVER);
    if (!get(leaf + TASK_SOURCE_ACTOR))
        return 0;

    const TaskSourceBegin begin = (TaskSourceBegin)0x407920;
    const TaskSourceRead next = (TaskSourceRead)0x4079f0;
    const u32 leaf_cursor = begin(leaf);
    const u8* caster = next(leaf, leaf_cursor);
    if (!caster)
        return 0;
    /* The second read closes the caster cursor before inspecting its definition. */
    next(leaf, leaf_cursor);
    if (!((SourceWizard)0x411e50)((const void*)get(caster + READINESS_DEFINITION)))
        return 0;

    u8 known = 0;
    const u32 peer_cursor = begin(peers);
    for (const u8* peer = next(peers, peer_cursor); peer; peer = next(peers, peer_cursor)) {
        const u32 owner = get(peer + READINESS_OWNER);
        const u32 observed = WIZARD_OBSERVED_SPELL + spell * READINESS_SPELL_BYTES +
                             4 * (WIZARD_OBSERVED_ROW * owner + get(caster + READINESS_OWNER));
        if (!get((const void*)observed))
            continue;
        const int remaining = ((WizardObservedWait)0x51e6c0)(caster, owner, spell);
        const int previous = (int)get(wait);
        put(wait, (u32)(remaining < previous ? remaining : previous));
        known = 1;
        ++wizard_availability_counts[WIZARD_AVAILABILITY_WAITS];
    }
    wizard_availability_counts[WIZARD_AVAILABILITY_KNOWN] += known;
    return known;
}

static u8 __attribute__((fastcall, naked))
wizard_availability_original(u8* peers, u8* leaf, u32 spell, int* wait) {
    __asm__ volatile("subl $8, %esp\n pushl %ebx\n movl 0x14(%esp), %ebx\n jmp *mnm_wizard_availability_resume");
}

static u8 __attribute__((fastcall))
wizard_availability_entry(u8* peers, u8* leaf, u32 spell, int* wait) {
    const u32 error = GetLastError();
    const int admitted = world();
    SetLastError(error);
    if (!admitted) {
        ++wizard_availability_counts[WIZARD_AVAILABILITY_FORWARDED];
        return wizard_availability_original(peers, leaf, spell, wait);
    }
    ++wizard_availability_counts[WIZARD_AVAILABILITY_CALLS];
    return wizard_availability(peers, leaf, spell, wait);
}

static void wizard_availability_configure(void) {
    wizard_availability_enabled = source_queue_configure_site(
        "MNM_WIZARD_SPELL_AVAILABILITY_ACTIVE", "MNM_WIZARD_SPELL_AVAILABILITY_RESULT",
        wizard_availability_result, sizeof(wizard_availability_result),
        WIZARD_AVAILABILITY_SITE, wizard_availability_bytes, sizeof(wizard_availability_bytes));
}

static void wizard_availability_close(void) {
    if (wizard_availability_enabled)
        source_queue_write(wizard_availability_result, "MNMWAV01", wizard_availability_counts,
                           WIZARD_AVAILABILITY_COUNTS);
}
