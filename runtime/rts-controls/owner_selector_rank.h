#pragma once

/* Only the World thread may advance the strategic RNG. A failure after
 * NEED_DRAW falls back with that same word, including when it was zero. */
static MnmSelectorResult task_rank_step(MnmSelectorInput input, float* score, float bias,
                                         int* weighted_result) {
    int native = 0, drawn = 0;
    u32 word = 0;
#ifdef MNM_SELECTOR_NATIVE_TRANSITIONS
    native = selector_wire && selector_mode == SELECTOR_RANKING;
    if (native) {
        SelectorRankContext rank = {task_draw, 0, 0, 0};
        MnmSelectorResult result;
        if (selector_step(&input, &result, &rank)) {
            *weighted_result = rank.weighted;
            return result;
        }
        drawn = rank.drawn;
        word = rank.word;
    }
#endif
    MnmSelectorResult out = {SELECTOR_RANK, input.slot, 0, 0, input.score,
                             input.best, input.ties, input.weight, 0, 0};
    /* FCOM's equality bit is also set for unordered operands. */
    const int rejected = input.reject_one && (replacement_compare(score, (void*)0x5c5390) & REPLACEMENT_X87_EQUAL);
    int weighted = 0;
    if (!rejected) {
        const float original_best = task_read_score(&input.best);
        const double value = (double)*score + bias;
        task_write_score(&out.score, (float)value);
        weighted = input.weighted && value == value && original_best == original_best &&
                   value != 1.0 && original_best != 1.0f;
        if (weighted) {
            const float weight = value > -1.0 ? 1.0f : 0.0f;
            const double total = (double)task_read_score(&input.weight) + weight;
            task_write_score(&out.weight, (float)total);
            if (total != 0.0) {
                out.consume = 1;
                input.draw = drawn ? word : task_draw();
            }
            if (input.save && (!out.consume ||
                (double)input.draw * 0x1p-31 < (double)weight / task_read_score(&out.weight))) {
                out.save = 1;
                if (task_read_score(&out.score) > original_best)
                    out.best = out.score;
            }
        } else if (value >= original_best) {
            out.ties = value > original_best ? 1 : input.ties + 1;
            out.consume = 1;
            input.draw = drawn ? word : task_draw();
            if (!((int)input.draw % (int)out.ties)) {
                out.best = out.score;
                out.save = input.save;
            }
        }
    }
    if (!native)
        task_checked_step(&input, &out);
    *weighted_result = weighted;
    return out;
}
