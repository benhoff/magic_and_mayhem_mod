#pragma once
#include "../../protocols/include/mnm/owner_kind6_v1.h"

static int kind6_reply_valid(const MnmKind6Reply* reply, u32 ordinal, u32 budget) {
    return reply->ordinal == ordinal && reply->accepted == MNM_KIND6_CANDIDATE &&
        reply->budget > 0 && reply->budget <= budget && reply->remaining == 20 &&
        reply->lifetime <= 0x7fffffffu && reply->risk <= 0x7fffffffu &&
        (reply->score & 0x7fffffffu) <= 0x3f800000u &&
        reply->random.left < MNM_KIND6_RANDOM && reply->random.right < MNM_KIND6_RANDOM &&
        !reply->features[71];
}
