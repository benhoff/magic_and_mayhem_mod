/* Compare the combined transaction with a separate V2 proposal followed
 * by the retained guest ranking calculation on identical synthetic inputs. */
#include "../protocols/include/mnm/owner_kind6_v2.h"
#include <stddef.h>

static void kind6_fixture(MnmKind6Request* in) {
    in->owner = in->actors[0].owner = 4;
    in->budget = in->tick = in->deadline = 100;
    in->dimensions[0] = in->dimensions[1] = 32;
    in->dimensions[2] = 8;
    in->region_count = 8;
    in->target_region = 6;
    in->actor_count = 3;
    in->movement[0] = in->movement[1] = 1;
    in->movement[3] = 3;
    in->movement[5] = 17;
    in->score_percent = 100;
    task_write_score(&in->score_weights[2], 1);
    in->resources.period = 25;
    in->resources.rate = 7;
    in->random.right = 103;
    for (u32 i = 0; i < MNM_KIND6_RANDOM; ++i)
        in->random.words[i] = (i + 1) * 2654435761u;
    for (u32 i = 0; i < 8; ++i) {
        MnmKind6Region* r = &in->regions[i];
        r->xyz[0] = 2*i;
        r->xyz[1] = r->xyz[2] = 2;
        r->parameter = 1;
        if (i < 7) {
            r->edges[0].cost = 8;
            r->edges[0].destination = i + 1;
            memset(r->edges[0].clearance, 8, sizeof r->edges[0].clearance);
        }
    }
    for (u32 i = 0; i < 3; ++i) {
        MnmKind6Actor* actor = &in->actors[i];
        actor->kind = 4;
        actor->speed = 24;
        actor->grounded = 1;
        actor->health = actor->max_health = 100;
        if (i)
            actor->owner = 1;
        memcpy(actor->xyz, in->regions[i ? 5+i : 0].xyz, sizeof actor->xyz);
    }
    for (u32 k = 0; k < MNM_KIND6_LAYERS; ++k) {
        MnmKind6Layer* layer = &in->layers[k];
        task_write_score(&layer->observations, 1);
        task_write_score(&layer->outside, k+1);
        for (u32 i = 0; i < MNM_KIND6_FEATURES; ++i) {
            task_write_score(&layer->nodes[i][1], 100);
            for (u32 j = 2; j < MNM_KIND6_BINS; ++j)
                task_write_score(&layer->nodes[i][j], (k+1)*j/8.0f);
        }
        task_write_score(&layer->matrix[68][68], (k+1)/16.0f);
    }
}

static void combined_test(const char* path, const char* wake) {
    MnmOwnerSelectorV7* channel = (MnmOwnerSelectorV7*)selector_wire;
    const int fd = open(path, O_RDWR), other = open(wake, O_WRONLY);
    assert(fd >= 0 && other >= 0);
    MnmKind6ChannelV2* reference = mmap(0, sizeof *reference, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    assert(reference != MAP_FAILED);
    kind6_fixture(&reference->input);
    reference->operation = MNM_KIND6_PROPOSE;
    const int saved_fd = wake_fd;
    wake_fd = other;
    u32 now[2];
    assert(QueryPerformanceCounter(now));
    assert(summon_worker_exchange(selector_wake, selector_deadline, &reference->request,
        &reference->reply, 1, now[0]) == SUMMON_WORKER_REPLIED);
    wake_fd = saved_fd;
    assert(kind6_reply_valid(&reference->output, 1, 100));
    channel->snapshot = reference->input;
    for (u32 i = 0; i < 4; ++i) {
        MnmSelectorInput begin = {.event = SELECTOR_BEGIN, .count = 1, .reset = 1, .budget = 100};
        selector_mirror = (MnmSweepState){4, i == 0 ? 0x40000000u : 0xc0000000u, 0, 0, 256, 0};
        assert(task_transition_step(&begin).prepare);
        MnmSelectorInput offer = {.event = SELECTOR_OFFER, .count = 1, .budget = 100,
            .best = selector_mirror.best, .weighted = i == 2, .save = i != 3};
        MnmSelectorResult actual;
        SelectorRankContext rank = {0};
        if (i == 0) {
            channel->snapshot.owner = 3;
            assert(!selector_dispatch(&offer, &actual, &rank, channel));
            channel->snapshot.owner = 4;
            channel->snapshot.budget = offer.budget = 1;
            assert(!selector_dispatch(&offer, &actual, &rank, channel));
            channel->snapshot.budget = offer.budget = 100;
            offer.bias = 0x7fc00000;
            assert(!selector_dispatch(&offer, &actual, &rank, channel));
            offer.bias = 0;
            assert(!selector_stopped && channel->declined == 3);
            /* Simulate stock Next returning a losing candidate. The normal
             * rank must still work before another attempt at this slot. */
            MnmSelectorInput fallback = offer;
            fallback.score = 0x3f000000;
            float lower = 0.5f;
            int ignored;
            assert(!task_rank_step(fallback, &lower, 0, &ignored).save);
            assert(!selector_stopped && !selector_wire->draw_requests);
            assert(!memcmp(&selector_mirror, &selector_wire->checkpoint, sizeof selector_mirror));
        }
        const u32 before = selector_sequence;
        const u32 old_draws = draws;
        assert(selector_dispatch(&offer, &actual, &rank, channel));
        assert(selector_sequence == before+1 && !selector_stopped && draws == old_draws);
        MnmKind6Reply expected = reference->output;
        expected.ordinal = selector_sequence;
        MnmKind6Random* rng = &expected.random;
        draw_word = (rng->words[rng->left] ^ rng->words[rng->right]) & 0x7fffffffu;
        offer.score = expected.score;
        float score = task_read_score(&offer.score);
        int weighted;
        MnmOwnerSelectorV6* saved_wire = selector_wire;
        selector_wire = NULL;
        MnmSelectorResult local = task_rank_step(offer, &score, 0, &weighted);
        selector_wire = saved_wire;
        assert(!memcmp(&actual, &local, sizeof local) && weighted == rank.weighted);
        assert(draws == old_draws + actual.consume && actual.consume == (i != 0));
        if (local.consume) {
            rng->words[rng->left] ^= rng->words[rng->right];
            rng->left = (rng->left + 1) % MNM_KIND6_RANDOM;
            rng->right = (rng->right + 1) % MNM_KIND6_RANDOM;
        }
        assert(!memcmp(&channel->candidate, &expected, offsetof(MnmKind6Reply, decode_ns)));
        selector_mirror = selector_wire->checkpoint;
        begin.event = SELECTOR_EXHAUSTED;
        begin.reset = 0;
        assert(task_transition_step(&begin).action == SELECTOR_FINISH && !selector_stopped);
    }
    assert(channel->completed == 4 && channel->draws == 3 && !selector_wire->draw_requests);
}
