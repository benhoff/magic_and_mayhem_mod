#include "mnm/light_publication_shadow_v1.h"

#include <array>
#include <cassert>
#include <cstdio>

int main() {
    static_assert(MNM_LPS_OFFSET + MNM_LPS_JOURNAL + MNM_LPS_RECORDS * MNM_LPS_WORDS * 4
                  <= MNM_LIGHT_SESSION_BYTES);
    static_assert(MNM_LPS_ACCEPTED == 8 && MNM_LPS_COUNT == 9 && MNM_LPS_DROPPED == 10);
    std::array<unsigned int, 32> session{};
    constexpr unsigned int extent = 15;
    std::array<unsigned int, (MNM_LPS_HEADER + extent + 3) / 4> shadow{};
    std::array<unsigned char, extent> original{};
    shadow[MNM_LPS_WIDTH] = 3;
    shadow[MNM_LPS_HEIGHT] = 5;
    shadow[MNM_LPS_LAYERS] = 2;
    shadow[MNM_LPS_EXTENT] = extent;
    shadow[MNM_LPS_TICK] = 7;
    shadow[MNM_LPS_SEQUENCE] = 19;
    shadow[MNM_LPS_GENERATION] = 2;
    shadow[MNM_LPS_ACCEPTED] = 19;
    session[MNM_LS_SEQUENCE] = 19;
    auto check = [&](unsigned int tick = 7, unsigned int width = 3,
                     unsigned int size = extent) {
        return mnm_lps_check(session.data(), shadow.data(), tick, width, 5, 2,
                             original.data(), size);
    };
    assert(check() == MNM_LPS_MATCH);
    original.back() = 255;
    assert(check() == MNM_LPS_DIFFERENT);
    assert(check(8) == MNM_LPS_OTHER_TICK);
    assert(check(7, 4) == MNM_LPS_OTHER_GEOMETRY);
    assert(check(7, 3, 0) == MNM_LPS_OTHER_GEOMETRY);
    shadow[MNM_LPS_ACCEPTED] = 18;
    assert(check() == MNM_LPS_UNAVAILABLE);
    shadow[MNM_LPS_ACCEPTED] = 19;
    session[MNM_LS_SEQUENCE] = 20;
    assert(check() == MNM_LPS_UNAVAILABLE);
    session[MNM_LS_SEQUENCE] = 19;
    session[MNM_LS_PHASE] = MNM_LS_CLOSED;
    assert(check() == MNM_LPS_UNAVAILABLE);
    session[MNM_LS_PHASE] = MNM_LS_IDLE;
    session[MNM_LS_DISABLED] = 1;
    assert(check() == MNM_LPS_UNAVAILABLE);
    std::puts("9 publication identity and byte checks passed");
}
