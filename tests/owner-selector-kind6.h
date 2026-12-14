/* Compare the combined V8 transaction (fresh proposals, previous-task filter,
 * and search continuations) against the standalone V2 worker and guest ranking. */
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

static void reference_exchange(MnmKind6ChannelV2* reference, int other, u32 ordinal) {
    const int saved_fd = wake_fd;
    wake_fd = other;
    u32 now[2];
    assert(QueryPerformanceCounter(now));
    assert(summon_worker_exchange(selector_wake, selector_deadline, &reference->request,
        &reference->reply, ordinal, now[0]) == SUMMON_WORKER_REPLIED);
    wake_fd = saved_fd;
}

static void combined_test(const char* path, const char* wake) {
    MnmOwnerSelectorV8* channel = (MnmOwnerSelectorV8*)selector_wire;
    const int fd = open(path, O_RDWR), other = open(wake, O_WRONLY);
    assert(fd >= 0 && other >= 0);
    MnmKind6ChannelV2* reference = mmap(0, sizeof *reference, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    assert(reference != MAP_FAILED);
    kind6_fixture(&reference->input);
    reference->operation = MNM_KIND6_PROPOSE;
    u32 ref_ordinal = 1;
    reference_exchange(reference, other, ref_ordinal);
    assert(kind6_reply_valid(&reference->output, 1, 100));
    const float ref_score = task_read_score(&reference->output.score);
    assert(ref_score > 0.0f && ref_score < 1.0f);

    /* 1. Original 4 fresh proposals + 3 refusals + fallback offer + retry. */
    channel->v7.snapshot = reference->input;
    memset(&channel->previous, 0, sizeof channel->previous);
    for (u32 i = 0; i < 4; ++i) {
        MnmSelectorInput begin = {.event = SELECTOR_BEGIN, .count = 1, .reset = 1, .budget = 100};
        selector_mirror = (MnmSweepState){4, i == 0 ? 0x40000000u : 0xc0000000u, 0, 0, 256, 0};
        assert(task_transition_step(&begin).prepare);
        MnmSelectorInput offer = {.event = SELECTOR_OFFER, .count = 1, .budget = 100,
            .best = selector_mirror.best, .weighted = i == 2, .save = i != 3};
        MnmSelectorResult actual;
        SelectorRankContext rank = {0};
        if (i == 0) {
            channel->v7.snapshot.owner = 3;
            assert(!selector_dispatch(&offer, &actual, &rank, channel));
            channel->v7.snapshot.owner = 4;
            channel->v7.snapshot.budget = offer.budget = 1;
            assert(!selector_dispatch(&offer, &actual, &rank, channel));
            channel->v7.snapshot.budget = offer.budget = 100;
            offer.bias = 0x7fc00000;
            assert(!selector_dispatch(&offer, &actual, &rank, channel));
            offer.bias = 0;
            assert(!selector_stopped && channel->v7.declined == 3);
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
        assert(!memcmp(&channel->v7.candidate, &expected, offsetof(MnmKind6Reply, decode_ns)));
        selector_mirror = selector_wire->checkpoint;
        begin.event = SELECTOR_EXHAUSTED;
        begin.reset = 0;
        assert(task_transition_step(&begin).action == SELECTOR_FINISH && !selector_stopped);
    }

    /* 2. Conditional previous-task replacement filter inside the combined worker. */
    u32 imp_bits, low_prev, high_prev;
    task_write_score(&imp_bits, 0.25f);
    task_write_score(&low_prev, -0.5f);
    task_write_score(&high_prev, 0.95f);
    const MnmPreviousFilter filters[] = {
        {1, 1, low_prev, imp_bits, 0, 0},  /* weighted previous -> filtered (score != 1) */
        {1, 0, low_prev, imp_bits, 0, 0},  /* improvement passes -> ranked + draw */
        {1, 0, high_prev, imp_bits, 1, 0}, /* no improvement, progress false -> filtered */
        {1, 0, high_prev, imp_bits, 1, 1}, /* no improvement, progress true, score > 0 -> ranked + draw */
        {1, 0, high_prev, imp_bits, 0, 0}, /* no improvement, progress unknown -> declined */
    };
    const u32 expected_actions[] = {SELECTOR_FILTERED, SELECTOR_RANK, SELECTOR_FILTERED, SELECTOR_RANK, 0};
    for (u32 i = 0; i < 5; ++i) {
        MnmSelectorInput begin = {.event = SELECTOR_BEGIN, .count = 1, .reset = 1, .budget = 100};
        selector_mirror = (MnmSweepState){4, 0xc0000000u, 0, 0, 256, 0};
        assert(task_transition_step(&begin).prepare);
        MnmSelectorInput offer = {.event = SELECTOR_OFFER, .count = 1, .budget = 100,
            .best = selector_mirror.best, .save = 1};
        channel->previous = filters[i];
        MnmSelectorResult actual = {0};
        SelectorRankContext rank = {0};
        const int ok = selector_dispatch(&offer, &actual, &rank, channel);
        if (expected_actions[i] == 0) {
            assert(!ok && !selector_stopped);
            assert(!memcmp(&selector_mirror, &selector_wire->checkpoint, sizeof selector_mirror));
        } else {
            assert(ok && !selector_stopped && actual.action == expected_actions[i]);
            if (expected_actions[i] == SELECTOR_FILTERED) {
                assert(!actual.consume && !actual.save);
                assert(!memcmp(&selector_mirror, &selector_wire->checkpoint, sizeof selector_mirror));
                MnmKind6Reply expected = reference->output;
                expected.ordinal = selector_sequence;
                assert(!memcmp(&channel->v7.candidate, &expected, offsetof(MnmKind6Reply, decode_ns)));
            } else {
                assert(actual.save && actual.consume == 1 && actual.score == reference->output.score);
                selector_mirror = selector_wire->checkpoint;
            }
        }
        begin.event = SELECTOR_EXHAUSTED;
        begin.reset = 0;
        assert(task_transition_step(&begin).action == SELECTOR_FINISH && !selector_stopped);
    }
    memset(&channel->previous, 0, sizeof channel->previous);

    /* 3. Combined V8 search continuation vs standalone V2 worker (successive slices,
     * initial yield-only acceptance/refusal, and invalid checkpoint refusal). */
    MnmSelectorInput begin = {.event = SELECTOR_BEGIN, .count = 1, .reset = 1, .budget = 100};
    selector_mirror = (MnmSweepState){4, 0xc0000000u, 0, 0, 256, 0};
    assert(task_transition_step(&begin).prepare);
    MnmKind6SearchState initial_state = {0};
    initial_state.record_count = 1;
    initial_state.open_count = 1;
    initial_state.records[0] = (MnmKind6SearchRecord){0, 0, MNM_KIND6_NO_REGION, 0, 0};
    initial_state.open[0] = (MnmKind6SearchNode){0, 0};

    /* 3a. Initial short grant (1 expansion) yields -> accepted as initial_applied. */
    reference->operation = MNM_KIND6_RESUME_SEARCH;
    reference->expansions = 1;
    reference->danger_penalty = 0;
    reference->search = initial_state;
    reference_exchange(reference, other, ++ref_ordinal);
    assert(reference->resumed.accepted == 1 && reference->resumed.expansions == 0 && !reference->resumed.state.reset);
    channel->search = initial_state;
    assert(selector_dispatch_search(channel, 1, 0, 1, 0, 1, NULL, NULL));
    assert(channel->resumed.accepted == 1 && channel->resumed.expansions == reference->resumed.expansions);
    assert(!memcmp(&channel->resumed.state, &reference->resumed.state, sizeof channel->resumed.state));
    assert(!memcmp(&selector_mirror, &selector_wire->checkpoint, sizeof selector_mirror));

    /* 3b. Resumed slice 1 (2 expansions, still pending) -> accepted as resumed_applied. */
    MnmKind6SearchState next_state = channel->resumed.state;
    reference->expansions = 2;
    reference->search = next_state;
    reference_exchange(reference, other, ++ref_ordinal);
    assert(reference->resumed.accepted == 1 && reference->resumed.expansions == 0);
    channel->search = next_state;
    assert(selector_dispatch_search(channel, 1, 0, 2, 0, 0, NULL, NULL));
    assert(channel->resumed.expansions == reference->resumed.expansions);
    assert(!memcmp(&channel->resumed.state, &reference->resumed.state, sizeof channel->resumed.state));

    /* 3c. Resumed slice 2 (20 expansions, reaches target region 6) -> accepted as resumed_applied. */
    next_state = channel->resumed.state;
    reference->expansions = 20;
    reference->search = next_state;
    reference_exchange(reference, other, ++ref_ordinal);
    assert(reference->resumed.accepted == 1 && reference->resumed.state.reset == 1 && reference->resumed.expansions > 0);
    channel->search = next_state;
    assert(selector_dispatch_search(channel, 1, 0, 20, 0, 0, NULL, NULL));
    assert(channel->resumed.expansions == reference->resumed.expansions);
    assert(!memcmp(&channel->resumed.state, &reference->resumed.state, sizeof channel->resumed.state));

    /* 3d. Initial large grant (20 expansions, completes instead of yielding) -> declined cleanly. */
    channel->search = initial_state;
    assert(!selector_dispatch_search(channel, 1, 0, 20, 0, 1, NULL, NULL) && !selector_stopped);
    assert(!memcmp(&selector_mirror, &selector_wire->checkpoint, sizeof selector_mirror));

    /* 3e. Invalid checkpoint -> declined cleanly without stopping the channel. */
    channel->search = initial_state;
    channel->search.open[0].region = MNM_KIND6_NO_REGION;
    assert(!selector_dispatch_search(channel, 1, 0, 4, 0, 0, NULL, NULL) && !selector_stopped);

    begin.event = SELECTOR_EXHAUSTED;
    begin.reset = 0;
    assert(task_transition_step(&begin).action == SELECTOR_FINISH && !selector_stopped);

    assert(channel->v7.completed == 6 && channel->filtered == 2 && channel->v7.declined == 4 &&
           channel->v7.draws == 5 && channel->initial_applied == 1 && channel->resumed_applied == 2 &&
           channel->search_declined == 2 && !selector_wire->draw_requests);
}
