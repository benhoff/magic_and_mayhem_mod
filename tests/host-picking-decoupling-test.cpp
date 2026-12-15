#include "box_select_overlay.hpp"
#include "gl_viewport.hpp"
#include "host_pick_channel.hpp"
#include "host_pick_coordinator.hpp"
#include "hud_actions_channel.hpp"
#include "input_forwarder.hpp"
#include "live_gameplay_hud.hpp"
#include "live_hud_assets.hpp"
#include "live_minimap_reader.hpp"
#include "native_confirm_modal.hpp"
#include "native_dialogue_card.hpp"
#include "creature_title_preference.hpp"
#include "native_viewport_projection.hpp"
#include "../apps/scene-session/live_world_player.hpp"
#include "../reconstruction/rendering/rim_maintenance_window.h"
#include "../reconstruction/rendering/terrain_camera.hpp"
#include "../reconstruction/rendering/terrain_traversal.hpp"
#include "../protocols/include/mnm/input_v1.h"
#include <set>
#include <QApplication>
#include <QFile>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QTemporaryDir>
#include <QWheelEvent>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {

void require(bool ok, const char* msg) {
    if (!ok) throw std::runtime_error(msg);
}

// Build a synthetic opaque MaskFrame matching ScenePickSnapshot's exact layout.
mnm::scene::ScenePickSnapshot::MaskFrame makeSolidMask(int w, int h, int ox = 0, int oy = 0) {
    mnm::scene::ScenePickSnapshot::MaskFrame f;
    f.width = w;
    f.height = h;
    f.originX = ox;
    f.originY = oy;
    f.opaque.assign(std::size_t(w) * std::size_t(h), 1u);
    return f;
}

std::shared_ptr<mnm::scene::ScenePickSnapshot> makeWidescreenSnapshot() {
    auto snap = std::make_shared<mnm::scene::ScenePickSnapshot>();
    snap->viewport = {0, 0, 1280, 720};
    snap->surface = {1280, 720};
    snap->mapGeneration = 7u;
    snap->worldGeneration = 42u;
    snap->nonWaterCount = 37u;
    snap->depthFloor = -10000;

    auto bank = std::make_shared<mnm::scene::ScenePickSnapshot::MaskBank>();
    bank->frames.push_back(makeSolidMask(64, 32, 32, 16)); // frame 0: ground tile
    bank->frames.push_back(makeSolidMask(24, 24, 12, 12)); // frame 1: artifact
    bank->frames.push_back(makeSolidMask(32, 40, 16, 36)); // frame 2: creature
    snap->maskBanks.push_back(bank);

    using Entry = mnm::scene::ScenePickSnapshot::Entry;
    using Kind = mnm::scene::ScenePickSnapshot::EntryKind;

    // Terrain tile centered around widescreen (1100, 640) -> depth 500
    {
        Entry e;
        e.kind = Kind::terrain;
        e.bankIndex = 0;
        e.frame0 = 0;
        e.x = 1100;
        e.y = 640;
        e.depth = 500;
        e.a = 18;
        e.b = 22;
        e.c = 1;
        snap->entries.push_back(e);
    }
    // Artifact at (1060, 620) -> depth 520 (above ground 500)
    {
        Entry e;
        e.kind = Kind::artifact;
        e.flag = true;
        e.bankIndex = 0;
        e.frame0 = 1;
        e.frame1 = ~0u;
        e.frame2 = ~0u;
        e.x = 1060;
        e.y = 620;
        e.depth = 520;
        e.a = 3u;
        snap->entries.push_back(e);
    }
    // Living creature slot 5 at widescreen (1100, 640) -> depth 550
    {
        Entry e;
        e.kind = Kind::creature;
        e.flag = true; // eligible
        e.bankIndex = 0;
        e.frame0 = 2;
        e.x = 1100;
        e.y = 640;
        e.depth = 550;
        e.a = 5u;
        e.b = 1u;
        e.c = 0u;
        snap->entries.push_back(e);
    }
    // Dead creature slot 9 (ineligible when flag == false)
    {
        Entry e;
        e.kind = Kind::creature;
        e.flag = false;
        e.bankIndex = 0;
        e.frame0 = 2;
        e.x = 1100;
        e.y = 640;
        e.depth = 600;
        e.a = 9u;
        e.b = 1u;
        e.c = 0u;
        snap->entries.push_back(e);
    }
    // Second living creature slot 12 at (250, 200) for box-select multi-hit
    {
        Entry e;
        e.kind = Kind::creature;
        e.flag = true;
        e.bankIndex = 0;
        e.frame0 = 2;
        e.x = 250;
        e.y = 200;
        e.depth = 300;
        e.a = 12u;
        e.b = 1u;
        e.c = 0u;
        snap->entries.push_back(e);
    }
    // Tie-breaking test: artifact slot 7 and creature slot 14 at exact same depth 400 at (500, 300)
    {
        Entry ground;
        ground.kind = Kind::terrain;
        ground.bankIndex = 0;
        ground.frame0 = 0;
        ground.x = 500;
        ground.y = 300;
        ground.depth = 350;
        ground.a = 5;
        ground.b = 6;
        ground.c = 0;
        snap->entries.push_back(ground);

        Entry art;
        art.kind = Kind::artifact;
        art.flag = true;
        art.bankIndex = 0;
        art.frame0 = 1;
        art.frame1 = ~0u;
        art.frame2 = ~0u;
        art.x = 500;
        art.y = 300;
        art.depth = 400;
        art.a = 7u;
        snap->entries.push_back(art);

        Entry actor;
        actor.kind = Kind::creature;
        actor.flag = true;
        actor.bankIndex = 0;
        actor.frame0 = 2;
        actor.x = 500;
        actor.y = 300;
        actor.depth = 400;
        actor.a = 14u;
        actor.b = 1u;
        actor.c = 0u;
        snap->entries.push_back(actor);
    }
    return snap;
}

void writeEnginePickFeedback(const QString& path, std::uint32_t seq, std::uint32_t applied,
                             std::uint32_t syncClicks, std::uint32_t boxAck,
                             std::uint32_t boxSel, std::uint32_t hoverKind,
                             std::uint32_t inputMode, std::array<std::int32_t, 4> vp) {
    QFile f(path);
    require(f.open(QIODevice::ReadWrite), "open pick channel for engine feedback");
    auto* words = reinterpret_cast<std::uint32_t*>(f.map(0, MNM_HOST_PICK_BYTES));
    require(words != nullptr, "map pick channel");
    words[MNM_HPK_ENGINE_SEQ] = seq - 1u;
    words[MNM_HPK_APPLIED_WORLDS] = applied;
    words[MNM_HPK_SYNC_CLICKS] = syncClicks;
    words[MNM_HPK_BOX_COMMIT_ACK] = boxAck;
    words[MNM_HPK_BOX_COMMIT_SEL] = boxSel;
    words[MNM_HPK_RESOLVED_HOVER] = hoverKind;
    words[MNM_HPK_INPUT_MODE] = inputMode;
    words[MNM_HPK_PE32_VP_LEFT] = std::uint32_t(vp[0]);
    words[MNM_HPK_PE32_VP_TOP] = std::uint32_t(vp[1]);
    words[MNM_HPK_PE32_VP_RIGHT] = std::uint32_t(vp[2]);
    words[MNM_HPK_PE32_VP_BOTTOM] = std::uint32_t(vp[3]);
    for (unsigned i = MNM_HPK_ENGINE_RES_FIRST; i < MNM_HOST_PICK_WORDS; ++i) words[i] = 0u;
    words[MNM_HPK_ENGINE_SEQ] = seq;
    f.unmap(reinterpret_cast<uchar*>(words));
}

void readHostPickWords(const QString& path, std::array<std::uint32_t, MNM_HOST_PICK_WORDS>& out) {
    QFile f(path);
    require(f.open(QIODevice::ReadOnly), "open pick channel for read");
    const auto bytes = f.read(MNM_HOST_PICK_BYTES);
    require(bytes.size() == qint64(MNM_HOST_PICK_BYTES), "pick channel byte size");
    std::memcpy(out.data(), bytes.constData(), MNM_HOST_PICK_BYTES);
}

void writeEngineHudState(const QString& path, std::uint32_t seq, std::uint32_t epoch,
                         std::uint32_t owner, std::uint32_t ack, std::uint32_t outcome,
                         std::uint32_t activeSpellSlot, bool paused) {
    QFile f(path);
    require(f.open(QIODevice::ReadWrite), "open hud channel for engine state");
    auto* words = reinterpret_cast<std::uint32_t*>(f.map(0, MNM_HUD_ACTIONS_BYTES));
    require(words != nullptr, "map hud channel");
    words[MNM_HACT_ENGINE_SEQ] = seq - 1u;
    words[MNM_HACT_READY] = 1u;
    words[MNM_HACT_EPOCH] = epoch;
    words[MNM_HACT_OWNER] = owner;
    words[MNM_HACT_ACK_ID] = ack;
    words[MNM_HACT_OUTCOME] = outcome;
    words[MNM_HACT_INPUT_MODE] = activeSpellSlot != MNM_HUD_SLOT_NONE ? 2u : 1u;
    words[MNM_HACT_PAUSED] = paused ? 1u : 0u;
    words[MNM_HACT_HOVER_KIND] = 2u;
    words[MNM_HACT_ACTIVE_SPELL_SLOT] = activeSpellSlot;
    words[MNM_HACT_SPELL_SLOT_COUNT] = 4u;
    words[MNM_HACT_SELECTED_COUNT] = 2u;
    words[MNM_HACT_WIZARD_SLOT] = 0u;
    words[MNM_HACT_WIZARD_HEALTH] = 420u;
    words[MNM_HACT_WIZARD_MAX_HEALTH] = 500u;
    words[MNM_HACT_WIZARD_MANA] = 35u;
    words[MNM_HACT_WIZARD_MAX_MANA] = 60u;
    words[MNM_HACT_CONTROL_USED] = 3u;
    words[MNM_HACT_CONTROL_LIMIT] = 8u;
    words[MNM_HACT_MANA_RATE] = 5u;
    words[MNM_HACT_MANA_PERIOD] = 20u;
    words[MNM_HACT_MANA_PRODUCERS] = 1u;
    words[MNM_HACT_ENEMY_WIZARD_HEALTH] = 210u;
    words[MNM_HACT_ENEMY_WIZARD_MAX_HEALTH] = 300u;
    words[MNM_HACT_CAMERA_VIEW] = 1u;
    words[MNM_HACT_MAP_WIDTH] = 48u;
    words[MNM_HACT_MAP_HEIGHT] = 48u;
    words[MNM_HACT_MAP_LAYERS] = 4u;
    words[MNM_HACT_WORLD_LEFT] = 0u;
    words[MNM_HACT_WORLD_TOP] = 0u;
    words[MNM_HACT_WORLD_RIGHT] = 800u;
    words[MNM_HACT_WORLD_BOTTOM] = 480u;
    words[MNM_HACT_UNIT_COUNT] = 3u;
    words[MNM_HACT_STATE_FLAGS] = MNM_HUD_STATE_FLAG_DIALOGUE_ACTIVE;
    auto writeSlot = [&](unsigned s, std::uint32_t kind, std::uint32_t id, std::uint32_t flags,
                         std::uint32_t cost, std::uint32_t count, std::uint32_t frame, std::uint32_t tip) {
        const unsigned base = MNM_HACT_SLOTS_FIRST + s * MNM_HUD_SLOT_WORDS;
        words[base + 0] = kind;
        words[base + 1] = id;
        words[base + 2] = flags;
        words[base + 3] = cost;
        words[base + 4] = count;
        words[base + 5] = (frame & 0xffffu) | ((tip & 0xffffu) << 16);
    };
    // Slot 0: spell 17 (Crocodile, cost 20, affordable)
    writeSlot(0, MNM_HUD_SLOT_KIND_SPELL, 17u,
              MNM_HUD_SLOT_FLAG_AFFORDABLE | (activeSpellSlot == 0u ? std::uint32_t(MNM_HUD_SLOT_FLAG_SELECTED) : 0u),
              20u, 1u, 19u, 22u);
    // Slot 1: item 0 (Meat, count 2)
    writeSlot(1, MNM_HUD_SLOT_KIND_ITEM, 0u, MNM_HUD_SLOT_FLAG_AFFORDABLE, 0u, 2u, 0x86u, 0x62u);
    // Slot 2: spell 73 (Magic Sphere, cost 25, affordable)
    writeSlot(2, MNM_HUD_SLOT_KIND_SPELL, 73u,
              MNM_HUD_SLOT_FLAG_AFFORDABLE | (activeSpellSlot == 2u ? std::uint32_t(MNM_HUD_SLOT_FLAG_SELECTED) : 0u),
              25u, 1u, 75u, 78u);
    // Slot 3: spell 71 (Fireball, cost 50, NOT affordable at mana 35)
    writeSlot(3, MNM_HUD_SLOT_KIND_SPELL, 71u, 0u, 50u, 1u, 73u, 76u);

    auto writeUnit = [&](unsigned u, std::uint32_t slot, std::uint32_t type, std::uint32_t faction,
                         std::uint32_t uflags, std::uint32_t hp, std::uint32_t maxHp,
                         std::uint32_t cx, std::uint32_t cy, std::uint32_t cz, std::uint32_t uOwner) {
        const unsigned base = MNM_HACT_UNITS_FIRST + u * MNM_HUD_UNIT_WORDS;
        words[base + 0] = (slot & 0xffu) | ((type & 0xffu) << 8) | ((faction & 0x3u) << 16) | (uflags << 18);
        words[base + 1] = (hp & 0xffffu) | ((maxHp & 0xffffu) << 16);
        words[base + 2] = (cx & 0x3ffu) | ((cy & 0x3ffu) << 10) | ((cz & 0x3ffu) << 20);
        words[base + 3] = (uOwner & 0xffu);
    };
    writeUnit(0, 0u, 0u, MNM_HUD_FACTION_FRIENDLY,
              MNM_HUD_UNIT_FLAG_WIZARD | MNM_HUD_UNIT_FLAG_PRODUCING,
              420u, 500u, 12u, 14u, 0u, owner);
    writeUnit(1, 5u, 17u, MNM_HUD_FACTION_FRIENDLY,
              MNM_HUD_UNIT_FLAG_SELECTED | MNM_HUD_UNIT_FLAG_HASTE | MNM_HUD_UNIT_FLAG_SHIELD,
              110u, 150u, 18u, 20u, 0u, owner);
    writeUnit(2, 8u, 10u, MNM_HUD_FACTION_FRIENDLY,
              MNM_HUD_UNIT_FLAG_SELECTED,
              64u, 80u, 19u, 21u, 0u, owner);
    words[MNM_HACT_CAMERA_CELL_X] = 11u;
    words[MNM_HACT_CAMERA_CELL_Y] = 13u;
    words[MNM_HACT_BYPASS_HUD_GROUP1] = 42u;
    words[MNM_HACT_BYPASS_MINIMAP] = 41u;
    words[MNM_HACT_BYPASS_POST_QUEUE] = 40u;
    words[MNM_HACT_BYPASS_CURSOR_OVERLAY] = 39u;
    for (unsigned g = 0u; g < MNM_HUD_MAX_GROUPS; ++g) words[MNM_HACT_GROUP_COUNTS_FIRST + g] = 0u;
    words[MNM_HACT_GROUP_COUNTS_FIRST + 1u] = 2u;
    words[MNM_HACT_GROUP_COUNTS_FIRST + 3u] = 1u;
    words[MNM_HACT_IDLE_COUNT] = 2u;
    words[MNM_HACT_RIVAL_COUNT] = 2u;
    words[MNM_HACT_RIVALS_FIRST + 0u] = (12u & 0xffu) | (1u << 8) | (MNM_HUD_FACTION_ENEMY << 16) | (1u << 18);
    words[MNM_HACT_RIVALS_FIRST + 1u] = (210u & 0xffffu) | (300u << 16);
    words[MNM_HACT_RIVALS_FIRST + 2u] = (13u & 0xffu) | (2u << 8) | (MNM_HUD_FACTION_ENEMY << 16);
    words[MNM_HACT_RIVALS_FIRST + 3u] = (0u & 0xffffu) | (300u << 16);
    words[MNM_HACT_HOVER_VALID] = MNM_HUD_HOVER_TARGET_UNIT;
    words[MNM_HACT_HOVER_ID] = (5u & 0xffu) | (17u << 8) | (MNM_HUD_FACTION_FRIENDLY << 16) | (MNM_HUD_UNIT_FLAG_HASTE << 18);
    words[MNM_HACT_HOVER_VITALS] = (110u & 0xffffu) | (150u << 16);
    words[MNM_HACT_HOVER_META] = owner & 0xffu;
    words[MNM_HACT_HOVER_EXTRA] = 2u; // group 1 (plus 1)
    words[MNM_HACT_WORLD_TICK] = 1234u;
    for (unsigned s = 0u; s < MNM_HUD_MAX_SPELL_SLOTS; ++s) words[MNM_HACT_SLOT_COOLDOWNS_FIRST + s] = 0u;
    words[MNM_HACT_SLOT_COOLDOWNS_FIRST + 0u] = 40u;
    words[MNM_HACT_ALERT_SEQ] = 5u;
    words[MNM_HACT_ALERT_COUNT] = 1u;
    words[MNM_HACT_ALERTS_FIRST + 0u] = (5u & 0xffffu) | (60u << 16);
    std::memset(&words[MNM_HACT_ALERTS_FIRST + 1u], 0, MNM_HUD_ALERT_TEXT_BYTES);
    std::memcpy(&words[MNM_HACT_ALERTS_FIRST + 1u], "Not enough mana", 15);
    for (unsigned i = MNM_HACT_ENGINE_RES_FIRST; i < MNM_HUD_ACTIONS_WORDS; ++i) words[i] = 0u;
    words[MNM_HACT_ENGINE_SEQ] = seq;
    f.unmap(reinterpret_cast<uchar*>(words));
}

void readHostHudRequest(const QString& path, std::uint32_t& reqId, std::uint32_t& action,
                        std::uint32_t& arg0, std::uint32_t& arg1, std::uint32_t& arg2) {
    QFile f(path);
    require(f.open(QIODevice::ReadOnly), "open hud channel for read");
    const auto bytes = f.read(MNM_HUD_ACTIONS_BYTES);
    require(bytes.size() == qint64(MNM_HUD_ACTIONS_BYTES), "hud channel size");
    std::array<std::uint32_t, MNM_HUD_ACTIONS_WORDS> w{};
    std::memcpy(w.data(), bytes.constData(), MNM_HUD_ACTIONS_BYTES);
    reqId = w[MNM_HACT_REQUEST_ID];
    action = w[MNM_HACT_ACTION];
    arg0 = w[MNM_HACT_ARG0];
    arg1 = w[MNM_HACT_ARG1];
    arg2 = w[MNM_HACT_ARG2];
}

void testScenePickSnapshot() {
    const auto snap = makeWidescreenSnapshot();

    // 1. Widescreen creature pick at (1100, 625) — completely outside 800x600!
    // Dead slot 9 has higher depth 600, but must be skipped -> slot 5 wins.
    const auto r1 = snap->pick(1100, 625);
    require(r1.ground.has_value() && r1.ground->column == 18 && r1.ground->row == 22 && r1.ground->layer == 1,
            "Widescreen ground pick failed");
    require(r1.actor.has_value() && r1.actor->slot == 5u && r1.actorDepth == 550,
            "Widescreen creature pick must select living slot 5 and skip dead slot 9");
    require(r1.hoverKind == mnm::reconstruction::WorldHitClass::actor,
            "Hover class must be actor when creature depth > ground depth");

    // 2. Artifact proximity pick at (1075, 620) (15px away from artifact at 1060,620, >15px from creature)
    const auto r2 = snap->pick(1045, 620);
    require(r2.artifactSlot.has_value() && *r2.artifactSlot == 3u && r2.artifactDepth == 520,
            "Artifact proximity pick at widescreen coordinates failed");
    require(r2.hoverKind == mnm::reconstruction::WorldHitClass::artifact,
            "Hover class must be artifact when artifactDepth > groundDepth and no actor hit");

    // 3. Tie-breaking: actorDepth == artifactDepth (400 == 400) -> falls back to ground!
    const auto r3 = snap->pick(500, 300);
    require(r3.actor.has_value() && r3.artifactSlot.has_value() && r3.actorDepth == r3.artifactDepth,
            "Tie test setup must hit both actor and artifact at equal depth");
    require(r3.hoverKind == mnm::reconstruction::WorldHitClass::ground,
            "Equal actorDepth and artifactDepth must resolve to ground per 0x4fd160");

    // 4. Native widescreen box-select spanning (200, 150) .. (1150, 660):
    // Must capture living slots 5, 12, 14 and exclude dead slot 9.
    const auto r4 = snap->pick(1100, 640, mnm::reconstruction::TerrainViewport{200, 150, 1150, 660});
    require(r4.boxSelectedActorSlots.size() == 3u, "Box-select must capture 3 living actors");
    bool has5 = false, has12 = false, has14 = false, has9 = false;
    for (auto s : r4.boxSelectedActorSlots) {
        if (s == 5u) has5 = true;
        if (s == 12u) has12 = true;
        if (s == 14u) has14 = true;
        if (s == 9u) has9 = true;
    }
    require(has5 && has12 && has14 && !has9, "Box-select slot membership mismatch");
}

void testHostPickCoordinatorAndWire(const QTemporaryDir& dir) {
    const QString pickPath = dir.filePath("world-continuous.bin.pick");
    HostPickCoordinator coord;
    require(coord.open(pickPath), "open HostPickCoordinator");
    require(!coord.active(), "inactive before first snapshot");

    const auto snap = makeWidescreenSnapshot();
    coord.updateSnapshot(snap);
    require(coord.active(), "active after first snapshot");

    // Simulate PE32 reporting its 800x480 World viewport and inputMode=1.
    writeEnginePickFeedback(pickPath, 2u, 11u, 3u, 0u, 0u, 2u, 1u, {0, 0, 800, 480});

    // Pointer at widescreen (1100, 625) -> decoupled safe point inside PE32's 800x480 viewport!
    const auto disp = coord.updatePointer(QPoint(1100, 625), QSize(1280, 720), false);
    require(disp.decoupled && disp.insideWorld && disp.allowBoxSelect,
            "Widescreen pointer must be decoupled inside World");
    require(disp.pe32SafePoint == QPoint(399, 239) || disp.pe32SafePoint == QPoint(400, 240),
            "Safe PE32 point must be centered inside PE32 World viewport");
    require(disp.hoverKind == 2u && disp.actorSlot == 5u, "Coordinator resolved wrong actor");

    // Verify wire contents written by coordinator.
    std::array<std::uint32_t, MNM_HOST_PICK_WORDS> w{};
    readHostPickWords(pickPath, w);
    require(mnm_host_pick_header(w.data()), "Invalid host_pick_v1 header");
    require(w[MNM_HPK_ACTIVE] == 1u && (w[MNM_HPK_FLAGS] & MNM_HOST_PICK_FLAG_VALID) != 0u,
            "Host pick wire active/valid flags missing");
    require((w[MNM_HPK_FLAGS] & MNM_HOST_PICK_FLAG_WATER_COUNT) != 0u &&
            w[MNM_HPK_NON_WATER_COUNT] == 37u,
            "Host pick wire must carry SceneSession nonWaterCount");
    require(w[MNM_HPK_ACTOR_SLOT] == 5u && int(w[MNM_HPK_ACTOR_DEPTH]) == 550,
            "Wire actor slot/depth mismatch");
    require(int(w[MNM_HPK_GROUND_X]) == 18 && int(w[MNM_HPK_GROUND_Y]) == 22 && int(w[MNM_HPK_GROUND_Z]) == 1,
            "Wire ground cell mismatch");
    require(w[MNM_HPK_MAP_GENERATION] == 7u && w[MNM_HPK_WORLD_LO] == 42u,
            "Wire generation mismatch");

    // Current override for SceneSession immediate hover highlight:
    const auto ov = coord.currentOverride();
    require(ov.active && ov.hoverActorSlot && *ov.hoverActorSlot == 5u && !ov.boxSelectRect,
            "HostPickOverride must reflect hovered actor slot 5");

    // Box-select commit with additive flag:
    coord.updateBoxSelect(QRect(200, 150, 950, 510), /*commit=*/true, /*additive=*/true);
    readHostPickWords(pickPath, w);
    require((w[MNM_HPK_FLAGS] & MNM_HOST_PICK_FLAG_BOX_SELECT) != 0u &&
            (w[MNM_HPK_FLAGS] & MNM_HOST_PICK_FLAG_BOX_COMMIT) != 0u &&
            (w[MNM_HPK_FLAGS] & MNM_HOST_PICK_FLAG_BOX_ADDITIVE) != 0u,
            "Box commit flags missing on wire");
    require(w[MNM_HPK_BOX_COMMIT_SEQ] == 1u, "Box commit sequence must increment");
    const auto mask0 = w[MNM_HPK_BOX_MASK_FIRST];
    require((mask0 & (1u << 5)) && (mask0 & (1u << 12)) && (mask0 & (1u << 14)) && !(mask0 & (1u << 9)),
            "Box actor bitmask must contain slots 5, 12, 14 and exclude dead slot 9");

    // Spell-aiming mode (inputMode=2) must disable box-select drag.
    writeEnginePickFeedback(pickPath, 4u, 12u, 4u, 1u, 3u, 2u, 2u, {0, 0, 800, 480});
    const auto aimDisp = coord.updatePointer(QPoint(1100, 625), QSize(1280, 720), false);
    require(aimDisp.decoupled && aimDisp.insideWorld && !aimDisp.allowBoxSelect,
            "Spell-aiming mode must disable box-select");

    const auto rep = coord.report();
    require(rep["applied_worlds"].toString() == "12" && rep["sync_clicks"].toString() == "4" &&
            rep["box_commit_ack"].toString() == "1" && rep["box_commit_selected"].toString() == "3",
            "Coordinator report must surface engine feedback");
}

void testHudActionsAndLiveHudWidget(const QTemporaryDir& dir) {
    const QString hudPath = dir.filePath("menu.bin.hud-actions");
    HudActionsChannel channel;
    require(channel.create(hudPath), "create HudActionsChannel");
    channel.heartbeat(true);
    channel.setNativeHudActive(true, true);
    {
        QFile hf(hudPath);
        require(hf.open(QIODevice::ReadOnly), "open hud channel for host flags check");
        const auto raw = hf.read(MNM_HUD_ACTIONS_BYTES);
        std::array<std::uint32_t, MNM_HUD_ACTIONS_WORDS> hw{};
        std::memcpy(hw.data(), raw.constData(), MNM_HUD_ACTIONS_BYTES);
        require((hw[MNM_HACT_HOST_FLAGS] & MNM_HUD_HOST_FLAG_NATIVE_HUD_ACTIVE) != 0u &&
                (hw[MNM_HACT_HOST_FLAGS] & MNM_HUD_HOST_FLAG_NATIVE_CURSOR_ACTIVE) != 0u,
                "setNativeHudActive(true, true) must set HUD and native cursor host flags");
    }
    writeEngineHudState(hudPath, 2u, 9u, 0u, 0u, MNM_HUD_OUTCOME_NONE, 0u, false);

    const auto st = channel.read();
    require(st && st->ready && st->epoch == 9u && st->owner == 0u &&
            st->wizardHealth == 420u && st->wizardMaxHealth == 500u &&
            st->wizardMana == 35u && st->wizardMaxMana == 60u &&
            st->controlUsed == 3u && st->controlLimit == 8u &&
            st->enemyWizardHealth == 210u && st->enemyWizardMaxHealth == 300u &&
            st->cameraCellX == 11 && st->cameraCellY == 13 &&
            st->bypassHudGroup1 == 42u && st->bypassMinimap == 41u &&
            st->bypassPostQueue == 40u && st->bypassCursorOverlay == 39u &&
            st->dialogueActive() && st->worldTick == 1234u &&
            st->groupCounts[1] == 2u && st->groupCounts[3] == 1u && st->idleCount == 2u &&
            st->rivals.size() == 2u && st->rivals[0].alive && !st->rivals[1].alive &&
            st->hoverTarget.isUnit() && st->hoverTarget.slot == 5u && st->hoverTarget.health == 110u &&
            st->alerts.size() == 1u && st->alerts[0].text == QStringLiteral("Not enough mana") &&
            st->barSlots.size() == 4u && st->barSlots[0].cooldownTicks == 40u &&
            st->units.size() == 3u &&
            st->activeSpellSlot == 0u && st->worldRect == QRect(0, 0, 800, 480),
            "HudActionsChannel V4 read state mismatch");
    channel.setNativeHudActive(false, false);
    {
        QFile hf(hudPath);
        require(hf.open(QIODevice::ReadOnly), "open hud channel for host flags clear check");
        const auto raw = hf.read(MNM_HUD_ACTIONS_BYTES);
        std::array<std::uint32_t, MNM_HUD_ACTIONS_WORDS> hw{};
        std::memcpy(hw.data(), raw.constData(), MNM_HUD_ACTIONS_BYTES);
        require((hw[MNM_HACT_HOST_FLAGS] & (MNM_HUD_HOST_FLAG_NATIVE_HUD_ACTIVE |
                                            MNM_HUD_HOST_FLAG_NATIVE_CURSOR_ACTIVE)) == 0u,
                "setNativeHudActive(false, false) must clear HUD and cursor host flags");
    }
    channel.setNativeHudActive(true, true);

    // Synthetic MNMMAP04 minimap terrain + fog channel verification via LiveMinimapReader.
    const QString mmDirPath = dir.filePath("mm-evidence");
    require(QDir().mkpath(mmDirPath), "mkdir minimap evidence dir");
    {
        QFile mmFile(QDir(mmDirPath).filePath("minimap-terrain.bin"));
        require(mmFile.open(QIODevice::ReadWrite | QIODevice::Truncate), "create minimap-terrain.bin");
        require(mmFile.resize(qint64(MNM_MAP_VISIBILITY_BYTES)), "resize minimap-terrain.bin");
        auto* raw = mmFile.map(0, qint64(MNM_MAP_VISIBILITY_BYTES));
        require(raw != nullptr, "map minimap-terrain.bin");
        std::memset(raw, 0, MNM_MAP_VISIBILITY_BYTES);
        std::memcpy(raw, MNM_MAP_VISIBILITY_MAGIC, 8);
        auto* hw = reinterpret_cast<std::uint32_t*>(raw);
        hw[MNM_MAP_VERSION] = MNM_MAP_VISIBILITY_VERSION;
        hw[MNM_MAP_SIZE] = MNM_MAP_VISIBILITY_BYTES;
        hw[MNM_MAP_READY] = 1u;
        hw[MNM_MAP_REQUEST] = 1u;
        hw[MNM_MAP_RESPONSE] = 1u;
        hw[MNM_MAP_RESULT] = MNM_MAP_REPLY_OK;
        hw[MNM_MAP_GRID_WIDTH] = 16u;
        hw[MNM_MAP_GRID_HEIGHT] = 16u;
        hw[MNM_MAP_CENTER_X] = 8u;
        hw[MNM_MAP_CENTER_Y] = 8u;
        hw[MNM_MAP_ORIENTATION] = 1u;
        hw[MNM_MAP_FOG_ENABLED] = 1u;
        hw[MNM_MAP_CONCEALED_SAMPLE] = std::uint32_t(-128);
        auto* comp = hw + MNM_MAP_COMPOSITION_OFFSET / 4u;
        comp[MNM_MAP_VIEWPORT_WIDTH] = 800u;
        comp[MNM_MAP_VIEWPORT_HEIGHT] = 480u;
        auto* cells = raw + MNM_MAP_CELLS;
        for (unsigned i = 0; i < 16u * 16u; ++i) {
            const std::uint16_t color = (i & 1u) ? 0x07e0u : 0x03e0u;
            cells[i * 3u + 0u] = std::uint8_t(color & 0xffu);
            cells[i * 3u + 1u] = std::uint8_t(color >> 8);
            cells[i * 3u + 2u] = (i < 16u) ? std::uint8_t(0x80u) : std::uint8_t(0x10u); // row 0 concealed (-128)
        }
        mmFile.unmap(raw);
    }
    LiveMinimapReader minimapReader;
    require(minimapReader.open(mmDirPath), "LiveMinimapReader open MNMMAP04");
    const auto mmSnap = minimapReader.read();
    require(mmSnap && mmSnap->mapWidth == 16 && mmSnap->mapHeight == 16 &&
            mmSnap->terrainRgb565.size() == 256u && mmSnap->visibility.size() == 256u &&
            mmSnap->terrainRgb565[0] == 0x03e0u && mmSnap->terrainRgb565[1] == 0x07e0u &&
            mmSnap->visibility[0] == 0u && mmSnap->visibility[16] == 2u,
            "LiveMinimapReader must decode exact RGB565 terrain and fog visibility");

    // Synthetic MNMMAP05 + published-light.bin live fog refresh while MNM_MAP_RESPONSE stays stationary (0x555990 bypassed).
    const QString mmV5Dir = dir.filePath("mm-v5-evidence");
    require(QDir().mkpath(mmV5Dir), "mkdir minimap v5 dir");
    {
        QFile plFile(QDir(mmV5Dir).filePath("published-light.bin"));
        require(plFile.open(QIODevice::ReadWrite | QIODevice::Truncate), "create published-light.bin");
        require(plFile.resize(qint64(MNM_PL_BYTES)), "resize published-light.bin");
        auto* plRaw = plFile.map(0, qint64(MNM_PL_BYTES));
        require(plRaw != nullptr, "map published-light.bin");
        std::memset(plRaw, 0, MNM_PL_BYTES);
        std::memcpy(plRaw, MNM_PL_MAGIC, 8);
        auto* pw = reinterpret_cast<std::uint32_t*>(plRaw);
        pw[MNM_PL_SIZE] = MNM_PL_BYTES;
        pw[MNM_PL_GENERATION] = 7u;
        pw[MNM_PL_TICK] = 10u;
        pw[MNM_PL_WIDTH] = 16u;
        pw[MNM_PL_HEIGHT] = 16u;
        pw[MNM_PL_LAYERS] = 2u;
        auto* samples = plRaw + MNM_PL_HEADER;
        std::memset(samples, 0x10, 256u);
        samples[0] = 0x80u; // concealed (-128) on tick 10
        pw[MNM_PL_SERIAL] = 2u;
        plFile.unmap(plRaw);

        QFile mmFile(QDir(mmV5Dir).filePath("minimap-terrain.bin"));
        require(mmFile.open(QIODevice::ReadWrite | QIODevice::Truncate), "create v5 minimap-terrain.bin");
        require(mmFile.resize(qint64(MNM_MAP_LIGHT_BYTES)), "resize v5 minimap-terrain.bin");
        auto* raw = mmFile.map(0, qint64(MNM_MAP_LIGHT_BYTES));
        require(raw != nullptr, "map v5 minimap-terrain.bin");
        std::memset(raw, 0, MNM_MAP_LIGHT_BYTES);
        std::memcpy(raw, MNM_MAP_LIGHT_MAGIC, 8);
        auto* hw = reinterpret_cast<std::uint32_t*>(raw);
        hw[MNM_MAP_VERSION] = MNM_MAP_LIGHT_VERSION;
        hw[MNM_MAP_SIZE] = MNM_MAP_LIGHT_BYTES;
        hw[MNM_MAP_READY] = 1u;
        hw[MNM_MAP_REQUEST] = 1u;
        hw[MNM_MAP_RESPONSE] = 1u;
        hw[MNM_MAP_RESULT] = MNM_MAP_REPLY_OK;
        hw[MNM_MAP_GRID_WIDTH] = 16u;
        hw[MNM_MAP_GRID_HEIGHT] = 16u;
        hw[MNM_MAP_CENTER_X] = 8u;
        hw[MNM_MAP_CENTER_Y] = 8u;
        hw[MNM_MAP_ORIENTATION] = 0u;
        hw[MNM_MAP_FOG_ENABLED] = 1u;
        hw[MNM_MAP_CONCEALED_SAMPLE] = std::uint32_t(-128);
        hw[MNM_MAP_LIGHT_SERIAL] = 2u;
        hw[MNM_MAP_LIGHT_GENERATION] = 7u;
        hw[MNM_MAP_LIGHT_TICK] = 10u;
        hw[MNM_MAP_LIGHT_LAYERS] = 2u;
        auto* cells = raw + MNM_MAP_CELLS;
        for (unsigned i = 0; i < 256u; ++i) {
            cells[i * 2u + 0u] = 0xe0u;
            cells[i * 2u + 1u] = 0x07u;
        }
        // Packed 4-bit plane indices all 0.
        std::memset(cells + 512u, 0, 128u);
        mmFile.unmap(raw);
    }
    LiveMinimapReader v5Reader;
    require(v5Reader.open(mmV5Dir), "LiveMinimapReader open MNMMAP05");
    const auto v5Initial = v5Reader.read();
    require(v5Initial && v5Initial->visibility.size() == 256u &&
            v5Initial->visibility[0] == 0u && v5Initial->visibility[1] == 2u,
            "MNMMAP05 initial fog decode mismatch");
    // Advance published-light.bin WITHOUT changing minimap-terrain.bin MNM_MAP_RESPONSE!
    {
        QFile plFile(QDir(mmV5Dir).filePath("published-light.bin"));
        require(plFile.open(QIODevice::ReadWrite), "reopen published-light.bin");
        auto* plRaw = plFile.map(0, qint64(MNM_PL_BYTES));
        require(plRaw != nullptr, "remap published-light.bin");
        auto* pw = reinterpret_cast<std::uint32_t*>(plRaw);
        pw[MNM_PL_SERIAL] = 3u;
        pw[MNM_PL_TICK] = 11u;
        plRaw[MNM_PL_HEADER + 0] = 0x10u; // cell 0 revealed
        plRaw[MNM_PL_HEADER + 1] = 0x80u; // cell 1 concealed
        pw[MNM_PL_SERIAL] = 4u;
        plFile.unmap(plRaw);
    }
    const auto v5Updated = v5Reader.read();
    require(v5Updated && v5Updated->visibility.size() == 256u &&
            v5Updated->visibility[0] == 2u && v5Updated->visibility[1] == 0u,
            "LiveMinimapReader must refresh fog from published-light.bin while 0x555990 is bypassed");

    LiveGameplayHud hud;
    QObject::connect(&hud, &LiveGameplayHud::spellSlotRequested, [&](std::uint32_t slot) {
        require(channel.selectSpellSlot(slot), "selectSpellSlot failed");
    });
    QObject::connect(&hud, &LiveGameplayHud::cancelSpellRequested, [&] {
        require(channel.cancelSpell(), "cancelSpell failed");
    });
    QObject::connect(&hud, &LiveGameplayHud::focusWizardRequested, [&] {
        require(channel.selectWizard(true), "selectWizard failed");
    });
    QObject::connect(&hud, &LiveGameplayHud::cameraRotateRequested, [&](bool cw) {
        require(channel.rotateCamera(cw), "rotateCamera failed");
    });
    QObject::connect(&hud, &LiveGameplayHud::stopSelectionRequested, [&] {
        require(channel.stopSelection(), "stopSelection failed");
    });
    QObject::connect(&hud, &LiveGameplayHud::selectAllRequested, [&] {
        require(channel.selectAll(), "selectAll failed");
    });
    QObject::connect(&hud, &LiveGameplayHud::selectGroupRequested, [&](std::uint32_t grp, bool focus) {
        require(channel.selectGroup(grp, focus), "selectGroup failed");
    });
    QObject::connect(&hud, &LiveGameplayHud::selectIdleRequested, [&] {
        require(channel.selectIdle(), "selectIdle failed");
    });
    bool skipDialogueEmitted = false;
    QObject::connect(&hud, &LiveGameplayHud::skipDialogueRequested, [&] {
        skipDialogueEmitted = true;
    });
    QObject::connect(&hud, &LiveGameplayHud::rosterUnitClicked, [&](std::uint32_t slot, bool toggle) {
        require(channel.selectActor(slot, toggle), "selectActor failed");
    });
    QObject::connect(&hud, &LiveGameplayHud::minimapOrderRequested, [&](mnm::hud::CellCoord cell) {
        require(channel.orderMoveCell(std::uint32_t(cell.x), std::uint32_t(cell.y), std::uint32_t(cell.z)),
                "orderMoveCell failed");
    });
    QObject::connect(&hud, &LiveGameplayHud::togglePauseRequested, [&] {
        require(channel.togglePause(), "togglePause failed");
    });
    QObject::connect(&hud, &LiveGameplayHud::openMenuRequested, [&] {
        require(channel.openMenu(), "openMenu failed");
    });

    hud.applyState(st, std::nullopt, std::nullopt, mmSnap);

    // Verify real wizard HP, Mana, Control Limit, and Enemy Wizard HP readouts.
    auto* hpLbl = hud.findChild<QLabel*>(QStringLiteral("hudWizardHp"));
    auto* manaLbl = hud.findChild<QLabel*>(QStringLiteral("hudWizardMana"));
    auto* ctrlLbl = hud.findChild<QLabel*>(QStringLiteral("hudControlLimit"));
    auto* enemyLbl = hud.findChild<QLabel*>(QStringLiteral("hudEnemyWizardHp"));
    require(hpLbl && hpLbl->text() == QStringLiteral("420 / 500 HP"), "Real wizard HP readout mismatch");
    require(manaLbl && manaLbl->text().startsWith(QStringLiteral("35 / 60 Mana")), "Real wizard Mana readout mismatch");
    require(ctrlLbl && ctrlLbl->text() == QStringLiteral("Units 3 / 8"), "Real control limit readout mismatch");
    require(enemyLbl && enemyLbl->text().contains(QStringLiteral("Rival 1: 210/300")) &&
            enemyLbl->text().contains(QStringLiteral("Rival 2: Fallen")),
            "Multi-wizard rival readout mismatch");

    // Verify alert ticker, dialogue skip button, control group strip, and rich hover unit conversion.
    auto* alertLbl = hud.findChild<QLabel*>(QStringLiteral("liveHudAlert"));
    require(alertLbl && alertLbl->text() == QStringLiteral("Not enough mana"),
            "Live alert label mismatch");
    auto* skipDlgBtn = hud.findChild<QPushButton*>(QStringLiteral("liveHudSkipDialogue"));
    require(skipDlgBtn && !skipDlgBtn->isHidden(), "Dialogue skip button must show when dialogueActive");
    skipDlgBtn->click();
    require(skipDialogueEmitted, "Clicking Skip Dialogue must emit skipDialogueRequested");
    const auto hoveredSnap = hud.buildHoveredUnit(*st);
    require(hoveredSnap && hoveredSnap->id.slot == 5u && hoveredSnap->health == 110u &&
            hoveredSnap->maxHealth == 150u && hoveredSnap->title.contains(QStringLiteral("[G1]")) &&
            !hoveredSnap->statuses.empty(),
            "buildHoveredUnit must populate rich hover tooltip snapshot");

    // Verify unaffordable spell slot 3 ("Spell #71", cost 50 > mana 35) is disabled!
    auto* expensiveBtn = hud.findChild<QPushButton*>(QStringLiteral("Spell #71"));
    require(expensiveBtn != nullptr && !expensiveBtn->isEnabled(),
            "Unaffordable spell must be disabled on native WizardSpellBar");

    // Click spell slot 2 ("Spell #73") inside WizardSpellBar -> semantic SELECT_SPELL_SLOT(2)
    auto* spellBtn = hud.findChild<QPushButton*>(QStringLiteral("Spell #73"));
    require(spellBtn != nullptr && spellBtn->isEnabled(),
            "LiveGameplayHud must expose enabled native spell button for slot 2");
    spellBtn->click();
    std::uint32_t req = 0, act = 0, a0 = 0, a1 = 0, a2 = 0;
    readHostHudRequest(hudPath, req, act, a0, a1, a2);
    require(req == 1u && act == MNM_HUD_ACTION_SELECT_SPELL_SLOT && a0 == 2u && a1 == 0u,
            "Clicking native spell button must emit SELECT_SPELL_SLOT(2)");

    // Click item slot 1 ("Item #0", count 2) -> emits SELECT_SPELL_SLOT(1) and shows ×2 without mana cost!
    auto* itemBtn = hud.findChild<QPushButton*>(QStringLiteral("Item #0"));
    require(itemBtn != nullptr && itemBtn->isEnabled() &&
            itemBtn->text().contains(QStringLiteral("×2")) &&
            !itemBtn->text().contains(QStringLiteral("·")),
            "Native item slot must display charge count without mana cost");
    itemBtn->click();
    readHostHudRequest(hudPath, req, act, a0, a1, a2);
    require(req == 2u && act == MNM_HUD_ACTION_SELECT_SPELL_SLOT && a0 == 1u && a1 == 0u,
            "Clicking native item slot must emit SELECT_SPELL_SLOT(1)");

    // Click roster chip for unit slot 5 inside mounted SelectionPanel -> SELECT_ACTOR(5, false)
    auto* rosterBtn = hud.findChild<QPushButton*>(QStringLiteral("rosterUnit_5"));
    require(rosterBtn != nullptr, "LiveGameplayHud must mount SelectionPanel with live multi-unit roster");
    rosterBtn->click();
    readHostHudRequest(hudPath, req, act, a0, a1, a2);
    require(req == 3u && act == MNM_HUD_ACTION_SELECT_ACTOR && a0 == 5u && a1 == 0u,
            "Clicking roster unit chip must emit SELECT_ACTOR(5)");

    // Click Pause -> TOGGLE_PAUSE
    auto* pauseBtn = hud.findChild<QPushButton*>(QStringLiteral("liveHudPause"));
    require(pauseBtn != nullptr, "Pause button missing");
    pauseBtn->click();
    readHostHudRequest(hudPath, req, act, a0, a1, a2);
    require(req == 4u && act == MNM_HUD_ACTION_TOGGLE_PAUSE,
            "Clicking native Pause button must emit TOGGLE_PAUSE");

    // Click Stop -> STOP_SELECTION
    auto* stopBtn = hud.findChild<QPushButton*>(QStringLiteral("liveHudStop"));
    require(stopBtn != nullptr && stopBtn->isEnabled(), "Stop button missing/disabled");
    stopBtn->click();
    readHostHudRequest(hudPath, req, act, a0, a1, a2);
    require(req == 5u && act == MNM_HUD_ACTION_STOP_SELECTION,
            "Clicking native Stop button must emit STOP_SELECTION");

    // Click Focus Wizard -> SELECT_WIZARD(focus=1)
    auto* wizBtn = hud.findChild<QPushButton*>(QStringLiteral("hudFocusWizard"));
    require(wizBtn != nullptr, "Focus wizard button missing");
    wizBtn->click();
    readHostHudRequest(hudPath, req, act, a0, a1, a2);
    require(req == 6u && act == MNM_HUD_ACTION_SELECT_WIZARD && a0 == 1u,
            "Clicking native Focus Wizard button must emit SELECT_WIZARD(1)");

    // Click Rotate CW -> ROTATE_CAMERA(1)
    auto* rotCwBtn = hud.findChild<QPushButton*>(QStringLiteral("liveHudRotCw"));
    require(rotCwBtn != nullptr, "Rotate CW button missing");
    rotCwBtn->click();
    readHostHudRequest(hudPath, req, act, a0, a1, a2);
    require(req == 7u && act == MNM_HUD_ACTION_ROTATE_CAMERA && a0 == 1u,
            "Clicking native Rotate CW button must emit ROTATE_CAMERA(1)");

    // Right-click MinimapWidget -> ORDER_MOVE_CELL
    auto* mmWidget = hud.findChild<mnm::hud::MinimapWidget*>(QStringLiteral("hudMinimap"));
    require(mmWidget != nullptr, "MinimapWidget missing");
    const QPoint mmCenter = mmWidget->rect().center();
    QMouseEvent mmRight(QEvent::MouseButtonPress, QPointF(mmCenter), QPointF(mmCenter),
                        Qt::RightButton, Qt::RightButton, Qt::NoModifier);
    QApplication::sendEvent(mmWidget, &mmRight);
    readHostHudRequest(hudPath, req, act, a0, a1, a2);
    require(req == 8u && act == MNM_HUD_ACTION_ORDER_MOVE_CELL && a0 < 16u && a1 < 16u,
            "Right-clicking MinimapWidget must emit ORDER_MOVE_CELL within map bounds");

    // Click Control Group 1 -> SELECT_GROUP(1, 0)
    auto* grp1Btn = hud.findChild<QPushButton*>(QStringLiteral("liveHudGroup1"));
    require(grp1Btn != nullptr && grp1Btn->isEnabled() && grp1Btn->text() == QStringLiteral("1:2"),
            "Control group 1 button must show unit count badge");
    grp1Btn->click();
    readHostHudRequest(hudPath, req, act, a0, a1, a2);
    require(req == 9u && act == MNM_HUD_ACTION_SELECT_GROUP && a0 == 1u && a1 == 0u,
            "Clicking control group 1 must emit SELECT_GROUP(1, 0)");

    // Click Idle -> SELECT_IDLE
    auto* idleBtn = hud.findChild<QPushButton*>(QStringLiteral("liveHudIdle"));
    require(idleBtn != nullptr && idleBtn->isEnabled() && idleBtn->text() == QStringLiteral("Idle (2)"),
            "Idle button must show live idle count");
    idleBtn->click();
    readHostHudRequest(hudPath, req, act, a0, a1, a2);
    require(req == 10u && act == MNM_HUD_ACTION_SELECT_IDLE,
            "Clicking Idle button must emit SELECT_IDLE");

    // Verify LiveHudAssets loads real installed names, summaries, and RGB565 icons when available.
    const QString installedRoot = QString::fromUtf8(qgetenv("MNM_INSTALLED_GAME_ROOT"));
    if (!installedRoot.isEmpty()) {
        LiveHudAssets assets;
        QString err;
        require(assets.load(installedRoot, &err), "LiveHudAssets failed to load installed root");
        require(assets.tooltipName(46u) == QStringLiteral("Cure") &&
                assets.tooltipName(76u) == QStringLiteral("Fireball") &&
                assets.tooltipName(98u) == QStringLiteral("Meat"),
                "Installed battletooltip.cfg STR_46/76/98 mismatch");
        require(!assets.spellSummary(17u).isEmpty(), "Installed Spell Summaries.cfg missing Crocodile");
        require(!assets.icon(19u).isNull() && !assets.icon(0x86u).isNull(),
                "Installed SplIcons.spr missing spell/item icon frames");
        hud.setAssets(&assets);
        hud.applyState(st, std::nullopt, std::nullopt, mmSnap);
        auto* namedBtn = hud.findChild<QPushButton*>(QStringLiteral("Magic Sphere"));
        require(namedBtn != nullptr && !namedBtn->icon().isNull(),
                "With installed LiveHudAssets, spell button must show real name and RGB565 icon");
        auto* meatBtn = hud.findChild<QPushButton*>(QStringLiteral("Meat"));
        require(meatBtn != nullptr && !meatBtn->icon().isNull(),
                "With installed LiveHudAssets, item button must show real name and RGB565 icon");
        require(assets.portraitCount() >= 24 && !assets.wizardPortrait(0u).isNull() &&
                !assets.creaturePortrait(17u).isNull(),
                "Installed LiveHudAssets must load real wizard and creature portraits");
        auto* wizIconBtn = hud.findChild<QPushButton*>(QStringLiteral("hudFocusWizard"));
        require(wizIconBtn != nullptr && !wizIconBtn->icon().isNull(),
                "With installed LiveHudAssets, Wizard button must display real portrait icon");
    }
}

void testInputForwarderDecoupling(const QTemporaryDir& dir) {
    int screen = 0;
    auto* connection = xcb_connect(nullptr, &screen);
    require(connection && !xcb_connection_has_error(connection), "XCB connection failed");
    auto screens = xcb_setup_roots_iterator(xcb_get_setup(connection));
    while (screen-- && screens.rem) xcb_screen_next(&screens);
    const auto root = screens.data->root;
    const auto target = xcb_generate_id(connection);
    const uint32_t mask = XCB_EVENT_MASK_KEY_PRESS | XCB_EVENT_MASK_KEY_RELEASE |
                          XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE |
                          XCB_EVENT_MASK_POINTER_MOTION;
    xcb_create_window(connection, XCB_COPY_FROM_PARENT, target, root, 0, 0, 800, 600, 0,
                      XCB_WINDOW_CLASS_INPUT_OUTPUT, XCB_COPY_FROM_PARENT, XCB_CW_EVENT_MASK, &mask);
    xcb_map_window(connection, target);
    xcb_flush(connection);

    auto sync = [&] {
        auto* reply = xcb_get_input_focus_reply(connection, xcb_get_input_focus(connection), nullptr);
        std::free(reply);
    };
    sync();
    auto drainEvents = [&] {
        sync();
        std::vector<xcb_key_press_event_t> result;
        while (auto* ev = xcb_poll_for_event(connection)) {
            const auto type = ev->response_type & 0x7f;
            if (type >= XCB_KEY_PRESS && type <= XCB_MOTION_NOTIFY) {
                result.push_back(*reinterpret_cast<xcb_key_press_event_t*>(ev));
            }
            std::free(ev);
        }
        return result;
    };

    WindowHost host;
    require(host.available(), "WindowHost unavailable");

    GlViewport viewport;
    viewport.resize(1280, 720);
    QImage wideFrame(1280, 720, QImage::Format_RGBA8888);
    wideFrame.fill(Qt::black);
    viewport.setFrame(wideFrame);
    BoxSelectOverlay boxOverlay(viewport);

    HostPickCoordinator coord;
    const QString pickPath = dir.filePath("fwd-world.bin.pick");
    require(coord.open(pickPath), "open forwarder pick channel");
    coord.updateSnapshot(makeWidescreenSnapshot());
    writeEnginePickFeedback(pickPath, 2u, 1u, 0u, 0u, 0u, 0u, 1u, {0, 0, 800, 480});

    InputForwarder input(viewport, host);
    input.setTarget(target);

    // Native HUD region occupying top-left 200x80 overlay
    input.setHudHitTest([](QPointF pos) { return pos.x() < 200.0 && pos.y() < 80.0; });

    InputForwarder::HostPickAdapter adapter;
    adapter.active = [&] { return coord.active(); };
    adapter.updatePointer = [&](QPoint pos, QSize sz, bool hud) {
        const auto d = coord.updatePointer(pos, sz, hud);
        return InputForwarder::HostPickResult{d.decoupled, d.insideWorld, d.allowBoxSelect, d.pe32SafePoint};
    };
    adapter.updateBoxSelect = [&](std::optional<QRect> box, bool commit, bool additive) {
        coord.updateBoxSelect(box, commit, additive);
    };
    adapter.boxOverlayChanged = [&](std::optional<QRectF> rect) {
        boxOverlay.setSelectionRect(rect);
    };
    input.setHostPickAdapter(std::move(adapter));

    auto sendMouse = [&](QEvent::Type type, QPointF pt, Qt::MouseButton btn,
                         Qt::MouseButtons btns, Qt::KeyboardModifiers mods = Qt::NoModifier) {
        QMouseEvent ev(type, pt, pt, btn, btns, mods);
        QApplication::sendEvent(&viewport, &ev);
    };
    drainEvents();

    // 1. Click inside native HUD region -> ZERO X11 events forwarded!
    sendMouse(QEvent::MouseButtonPress, {50, 30}, Qt::LeftButton, Qt::LeftButton);
    sendMouse(QEvent::MouseButtonRelease, {50, 30}, Qt::LeftButton, {});
    require(drainEvents().empty(), "Native HUD click must not forward X11 events to PE32");

    // 2. Widescreen World click at (1100, 625) -> host pick resolves creature slot 5 AND
    // forwards canonical X11 press+release at PE32's safe World center (~399, 239)!
    sendMouse(QEvent::MouseButtonPress, {1100, 625}, Qt::LeftButton, Qt::LeftButton);
    require(drainEvents().empty(), "Pending left click waits for release or drag threshold");
    sendMouse(QEvent::MouseButtonRelease, {1100, 625}, Qt::LeftButton, {});
    auto evs = drainEvents();
    require(evs.size() == 3u &&
            (evs[0].response_type & 0x7f) == XCB_MOTION_NOTIFY &&
            (evs[1].response_type & 0x7f) == XCB_BUTTON_PRESS && evs[1].detail == 1 &&
            (evs[2].response_type & 0x7f) == XCB_BUTTON_RELEASE && evs[2].detail == 1,
            "Widescreen single left click must dispatch motion+press+release");
    require(evs[1].event_x >= 398 && evs[1].event_x <= 401 &&
            evs[1].event_y >= 238 && evs[1].event_y <= 241,
            "Forwarded click must land at safe canonical PE32 World point, not clipped 1100,625");
    std::array<std::uint32_t, MNM_HOST_PICK_WORDS> w{};
    readHostPickWords(pickPath, w);
    require(w[MNM_HPK_ACTOR_SLOT] == 5u && w[MNM_HPK_HOVER_KIND] == 2u,
            "Host pick channel must hold creature slot 5 at click time");

    // 3. Native viewport box-select drag (200, 150) -> (1120, 650) with Shift:
    // Must show BoxSelectOverlay during drag, commit mask on release, and send ZERO X11 events!
    sendMouse(QEvent::MouseButtonPress, {200, 150}, Qt::LeftButton, Qt::LeftButton, Qt::ShiftModifier);
    sendMouse(QEvent::MouseMove, {1120, 650}, Qt::NoButton, Qt::LeftButton, Qt::ShiftModifier);
    require(boxOverlay.active(), "Native box-select overlay must activate during drag");
    require(drainEvents().empty(), "Native box-select drag must not forward X11 drag events");
    sendMouse(QEvent::MouseButtonRelease, {1120, 650}, Qt::LeftButton, {}, Qt::ShiftModifier);
    require(!boxOverlay.active(), "Native box-select overlay must hide after release");
    require(drainEvents().empty(), "Native box-select release must not forward X11 events");
    readHostPickWords(pickPath, w);
    require(w[MNM_HPK_BOX_COMMIT_SEQ] == 1u &&
            (w[MNM_HPK_FLAGS] & MNM_HOST_PICK_FLAG_BOX_COMMIT) != 0u &&
            (w[MNM_HPK_FLAGS] & MNM_HOST_PICK_FLAG_BOX_ADDITIVE) != 0u,
            "Native box-select release must commit additive box selection to host_pick_v1");

    // 4. Right-click attack/move at widescreen (1100, 625) -> immediate X11 right-click at safe point!
    sendMouse(QEvent::MouseButtonPress, {1100, 625}, Qt::RightButton, Qt::RightButton);
    sendMouse(QEvent::MouseButtonRelease, {1100, 625}, Qt::RightButton, {});
    evs = drainEvents();
    require(evs.size() == 3u &&
            (evs[1].response_type & 0x7f) == XCB_BUTTON_PRESS && evs[1].detail == 3 &&
            (evs[2].response_type & 0x7f) == XCB_BUTTON_RELEASE && evs[2].detail == 3 &&
            evs[1].event_x >= 398 && evs[1].event_x <= 401,
            "Right-click at widescreen coordinates must forward immediately at safe PE32 point");

    xcb_destroy_window(connection, target);
    xcb_disconnect(connection);
}

void testRimMaintenanceWindowAllViews() {
    // Inactive when native viewport is not larger than PE32 viewport.
    {
        MnmRimCamera cam{};
        cam.width = 64; cam.height = 64; cam.layers = 6;
        cam.view = 0; cam.cutLevel = 6; cam.mode = 1;
        cam.column = 32; cam.row = 32;
        cam.nativeWidth = 800; cam.nativeHeight = 600;
        cam.pe32Width = 800; cam.pe32Height = 600;
        MnmRimWindow w{}, wd{};
        require(!mnm_rim_window_init(&cam, &w) && !w.active,
                "Rim maintenance window must stay inactive when native <= PE32 viewport");
        require(mnm_rim_window_init_direct(&cam, &wd) && wd.active,
                "Direct state-only window must activate even when native <= PE32 viewport");
    }

    // Active at 1920x1080 across all 4 camera orientations: must cover every cell
    // visited by traverseTerrainInto on the expanded native viewport while skipping
    // far offscreen cells on a large 128x128 map.
    for (unsigned view = 0; view < 4; ++view) {
        const unsigned mapW = 128, mapH = 128, mapL = 4;
        mnm::reconstruction::TerrainCamera tc{};
        tc.view = view;
        tc.column = 60;
        tc.row = 64;
        tc.f41 = 2;
        tc.f45 = 11;
        tc.f49 = 19;
        tc.f4d = 5;
        tc.cutLevel = 4;
        tc.mode = 1;
        tc.span = 20;
        tc.diagonal = 10;
        const mnm::reconstruction::TerrainViewport nativeVp{0, 0, 1920, 1080};
        mnm::reconstruction::setTerrainCameraViewport(tc, nativeVp);
        mnm::reconstruction::expandTerrainCameraWindow(tc, mapW, mapH, mapL, nativeVp);

        std::vector<mnm::reconstruction::TerrainVisit> visits;
        mnm::reconstruction::traverseTerrainInto(
            mapW, mapH, mapL, tc,
            mnm::reconstruction::terrainTraversalViewport(nativeVp),
            [](unsigned, unsigned, unsigned) { return std::array<std::uint16_t, 2>{0u, 0u}; },
            visits);
        require(!visits.empty(), "Expanded 1080p traversal must visit cells");

        MnmRimCamera rc{};
        rc.width = mapW; rc.height = mapH; rc.layers = mapL;
        rc.view = view; rc.cutLevel = 4; rc.mode = 1;
        rc.column = tc.column; rc.row = tc.row;
        rc.f41 = tc.f41; rc.f45 = tc.f45; rc.f49 = tc.f49; rc.f4d = tc.f4d;
        rc.nativeWidth = 1920; rc.nativeHeight = 1080;
        rc.pe32Width = 800; rc.pe32Height = 448;
        MnmRimWindow w{};
        require(mnm_rim_window_init(&rc, &w) && w.active,
                "Rim maintenance window must activate at 1920x1080");

        std::set<std::uint32_t> rimCells;
        for (unsigned z = 0; z < w.maxLayers; ++z) {
            for (unsigned r = 0; r < w.span; ++r) {
                MnmRimRowRange range{};
                if (!mnm_rim_row_range(&w, z, r, &range)) continue;
                for (unsigned col = range.colBegin; col < range.colEnd; ++col) {
                    unsigned cx = 0, cy = 0;
                    mnm_rim_map_cell(&w, r, col, &cx, &cy);
                    rimCells.insert((z * mapH + cy) * mapW + cx);
                }
            }
        }
        require(rimCells.size() < mapW * mapH * mapL / 2u,
                "1080p rim window on 128x128 map must clip far offscreen cells");
        for (const auto& v : visits) {
            if (v.anchorX < -32 || v.anchorX >= 1920 + 32 ||
                v.anchorY < -32 || v.anchorY >= 1080 + 80)
                continue;
            const std::uint32_t idx = (v.layer * mapH + v.row) * mapW + v.column;
            require(rimCells.count(idx) != 0u,
                    "Rim maintenance window must cover every visible native 1080p cell");
        }
    }

    // Small 32x32 map at 1920x1080 must clamp cleanly without overflow.
    {
        MnmRimCamera rc{};
        rc.width = 32; rc.height = 32; rc.layers = 6;
        rc.view = 2; rc.cutLevel = 6; rc.mode = 1;
        rc.column = 5; rc.row = 7;
        rc.nativeWidth = 1920; rc.nativeHeight = 1080;
        rc.pe32Width = 800; rc.pe32Height = 448;
        MnmRimWindow w{};
        require(mnm_rim_window_init(&rc, &w) && w.active && w.span == 32u && w.diagonal <= 16u,
                "Rim window must clamp cleanly to small 32x32 map extent");
    }
}

void testNativeViewportProjections(const QTemporaryDir& dir) {
    // 1. Order-line projection parity with TerrainViewProjection across all 4 views!
    const QSize pe32Canvas(800, 600);
    const QRect pe32Vp(0, 0, 800, 448);
    const QSize nativeFrame(1920, 1080);
    for (unsigned view = 0; view < 4; ++view) {
        mnm::reconstruction::TerrainCamera cPe32{};
        cPe32.view = view; cPe32.column = 40; cPe32.row = 40;
        cPe32.span = 20; cPe32.diagonal = 10; cPe32.cutLevel = 4; cPe32.mode = 1;
        cPe32.f41 = 1; cPe32.f45 = 7; cPe32.f49 = 13; cPe32.f4d = 3;
        mnm::reconstruction::setTerrainCameraViewport(
            cPe32, {pe32Vp.left(), pe32Vp.top(), pe32Vp.right() + 1, pe32Vp.bottom() + 1});

        mnm::reconstruction::TerrainCamera cNative = cPe32;
        const mnm::reconstruction::TerrainViewport natVp{0, 0, nativeFrame.width(), nativeFrame.height()};
        mnm::reconstruction::setTerrainCameraViewport(cNative, natVp);
        mnm::reconstruction::expandTerrainCameraWindow(cNative, 96, 96, 4, natVp);

        const mnm::reconstruction::TerrainViewProjection pPe32(96, 96, cPe32);
        const mnm::reconstruction::TerrainViewProjection pNative(96, 96, cNative);

        const auto ptPe32 = pPe32.project(42 * 32 + 16, 39 * 32 + 16, 16);
        const auto ptNative = pNative.project(42 * 32 + 16, 39 * 32 + 16, 16);
        const QPointF projected = projectOrderPointToNativeViewport(
            QPointF(ptPe32[0], ptPe32[1]), pe32Vp, pe32Canvas, nativeFrame);
        require(std::abs(projected.x() - double(ptNative[0])) <= 1.0 &&
                std::abs(projected.y() - double(ptNative[1])) <= 1.0,
                "Order-line projection must match expanded TerrainViewProjection");
    }

    // Identity at 800x600.
    require(projectOrderPointToNativeViewport(QPointF(123, 234), pe32Vp, pe32Canvas, pe32Canvas) ==
                QPointF(123, 234),
            "Order-line projection at native==PE32 canvas must be identity");
    require(nativeOrderClipRect(pe32Vp, pe32Canvas, nativeFrame) == QRect(0, 0, 1920, 1080),
            "Native order clip rect must span full native viewport");

    // 2. Dialogue panel projection: identity at 800x600, centered 1:1 at 1920x1080, scaled when tiny.
    const QRect panel(150, 120, 500, 260);
    require(projectDialoguePanelRect(panel, pe32Canvas, pe32Canvas) == QRectF(panel),
            "Dialogue panel at 800x600 must be unchanged");
    const QRectF natPanel = projectDialoguePanelRect(panel, pe32Canvas, nativeFrame);
    require(natPanel.width() == 500.0 && natPanel.height() == 260.0 &&
            natPanel.x() == 150.0 + 560.0 && natPanel.y() == 120.0 + 240.0,
            "Dialogue panel at 1920x1080 must stay crisp 1:1 centered relative to viewport center");
    const QRectF tinyPanel = projectDialoguePanelRect(panel, pe32Canvas, QSize(400, 300));
    require(tinyPanel.width() <= 400.0 && tinyPanel.height() <= 300.0 && !tinyPanel.isEmpty(),
            "Dialogue panel must scale down cleanly if native viewport is smaller");

    // 3. computeNativeWorldViewportSize + zoom + defaultNativeHudEnabled + QSettings persistence.
    require(!computeNativeWorldViewportSize(QSize(1920, 1080), "0").has_value(),
            "MNM_NATIVE_VIEWPORT=0 must opt out cleanly");
    require(computeNativeWorldViewportSize(QSize(800, 600), "1920x1080", 200) == QSize(1920, 1080),
            "Explicit MNM_NATIVE_VIEWPORT=1920x1080 must override widget size and zoom");
    require(computeNativeWorldViewportSize(QSize(1441, 901), "") == QSize(1440, 900),
            "Auto native viewport must round down to even pixels");
    require(computeNativeWorldViewportSize(QSize(2560, 1440), "", 150) == QSize(1706, 960),
            "1.5x zoom on 2560x1440 must produce 1706x960");
    require(computeNativeWorldViewportSize(QSize(3840, 2160), "", 200) == QSize(1920, 1080),
            "2x zoom on 4K must produce 1920x1080");
    {
        QSettings s(dir.filePath("zoom-prefs.ini"), QSettings::IniFormat);
        require(mnm::host::nativeZoomPercent(s) == 100, "Default zoom must be 100%");
        require(mnm::host::saveNativeZoomPercent(s, 150) && mnm::host::nativeZoomPercent(s) == 150,
                "150% zoom must persist cleanly");
        require(mnm::host::saveNativeZoomPercent(s, 200) && mnm::host::nativeZoomPercent(s) == 200,
                "200% zoom must persist cleanly");
    }
    require(defaultNativeHudEnabled("", "1", "", "", "", ""),
            "Native HUD must default ON under full-bypass without compare/capture flags");
    require(!defaultNativeHudEnabled("0", "1", "", "", "", ""),
            "Explicit MNM_NATIVE_HUD=0 must opt out cleanly");
    require(defaultNativeHudEnabled("1", "0", "8", "1", "1", "1"),
            "Explicit MNM_NATIVE_HUD=1 must opt in cleanly");
    require(!defaultNativeHudEnabled("", "1", "8", "", "", ""),
            "Diagnostic compare frames must keep native HUD off by default");
    require(!defaultNativeHudEnabled("", "1", "", "1", "", ""),
            "Acceptance image capture must keep native HUD off by default");
    require(!defaultNativeHudEnabled("", "0", "", "", "", ""),
            "Non-full-bypass must keep native HUD off by default");

    // 3b. Dynamic minimap viewport quad exact parity with terrainViewportFootprint across all 4 views.
    for (unsigned view = 0; view < 4; ++view) {
        mnm::reconstruction::TerrainCamera cam{};
        cam.view = view;
        cam.column = 40;
        cam.row = 36;
        cam.f45 = 16;
        cam.f49 = 16;
        const auto ref = mnm::reconstruction::terrainViewportFootprint(
            80, 80, cam, {0, 0, 1920, 1080});
        const auto got = computeMinimapViewportFootprint(
            80, 80, view, 40.5, 36.5, QSize(1920, 1080));
        require(got.valid, "Dynamic minimap viewport footprint must be valid");
        for (std::size_t i = 0; i < 4; ++i) {
            require(std::abs(got.quad[i].x() - ref.corners[i][0]) < 1e-6 &&
                    std::abs(got.quad[i].y() - ref.corners[i][1]) < 1e-6,
                    "Minimap viewport quad must match terrainViewportFootprint across all 4 views");
        }
        const auto small = computeMinimapViewportFootprint(
            80, 80, view, 40.5, 36.5, QSize(800, 448));
        require(got.bounds.width() > small.bounds.width() &&
                got.bounds.height() > small.bounds.height(),
                "1920x1080 minimap viewport box must be strictly larger than 800x448");
    }

    // 4. HostPickChannel rim maintenance feedback telemetry (words 59..60).
    const QString pickPath = dir.filePath("rim-telemetry.pick");
    HostPickChannel ch;
    require(ch.create(pickPath), "HostPickChannel create failed");
    {
        QFile f(pickPath);
        require(f.open(QIODevice::ReadWrite), "Cannot open pick file");
        auto* words = reinterpret_cast<std::uint32_t*>(f.map(0, MNM_HOST_PICK_BYTES));
        require(words != nullptr, "Cannot map pick file");
        words[MNM_HPK_APPLIED_WORLDS] = 10u;
        words[MNM_HPK_RIM_MAINT_WORLDS] = 7u;
        words[MNM_HPK_RIM_MAINT_CELLS] = 42u;
        words[MNM_HPK_DIRECT_MAINT_WORLDS] = 19u;
        words[MNM_HPK_PE32_VP_LEFT] = 0u;
        words[MNM_HPK_PE32_VP_TOP] = 0u;
        words[MNM_HPK_PE32_VP_RIGHT] = 800u;
        words[MNM_HPK_PE32_VP_BOTTOM] = 448u;
        words[MNM_HPK_ENGINE_SEQ] = 2u;
        f.unmap(reinterpret_cast<uchar*>(words));
    }
    const auto fb = ch.readFeedback();
    require(fb.has_value() && fb->rimMaintWorlds == 7u && fb->rimMaintCells == 42u &&
            fb->directMaintWorlds == 19u,
            "HostPickChannel must round-trip rim & direct maintenance telemetry words 59..61");

    // 5. Widescreen 1920x1080 Raise-Dead corpse + box-select outside 800x600.
    mnm::scene::ScenePickSnapshot snap;
    snap.viewport = {0, 0, 1920, 1080};
    snap.depthFloor = -4096;
    auto bank = std::make_shared<mnm::scene::ScenePickSnapshot::MaskBank>();
    bank->frames.push_back(makeSolidMask(40, 60, 20, 50));
    snap.maskBanks.push_back(bank);
    // Corpse at (1650, 920): Raise-Dead eligible (flag=true) vs non-eligible (flag=false).
    snap.entries.push_back({mnm::scene::ScenePickSnapshot::EntryKind::creature, false,
                            0u, 0u, 0u, ~0u, ~0u, 1500, 920, 500, 11u, 1u, 1u});
    snap.entries.push_back({mnm::scene::ScenePickSnapshot::EntryKind::creature, true,
                            0u, 1u, 0u, ~0u, ~0u, 1650, 920, 510, 12u, 2u, 1u});
    const auto missCorpse = snap.pick(1500, 900);
    require(!missCorpse.actor.has_value(), "Ineligible corpse must not be picked");
    const auto hitRaiseDead = snap.pick(1650, 900);
    require(hitRaiseDead.actor.has_value() && hitRaiseDead.actor->slot == 12u &&
            hitRaiseDead.hoverKind == mnm::reconstruction::WorldHitClass::actor,
            "Raise-Dead eligible corpse at 1080p rim (1650, 900) must be picked");
    const auto rimBox = snap.pick(1700, 950, mnm::reconstruction::TerrainViewport{1600, 860, 1700, 960});
    require(rimBox.boxSelectedActorSlots.size() == 1u && rimBox.boxSelectedActorSlots[0] == 12u,
            "Box-select at 1080p rim (1600..1700, 860..960) must capture rim actor");
}

void testNativeDialogueAndConfirmModal(const QTemporaryDir& dir) {
    const QString path = dir.filePath("overlays.hud-actions");
    HudActionsChannel ch;
    require(ch.create(path), "HudActionsChannel::create failed for V5 overlay test");
    ch.setNativeHudActive(true, true, true);
    require(ch.nativeOverlaysActive(), "nativeOverlaysActive() must track host flag bit 2");

    auto writeRaw = [&](auto&& fill) {
        QFile f(path);
        require(f.open(QIODevice::ReadWrite), "Could not open V5 hud-actions file");
        auto* w = reinterpret_cast<std::uint32_t*>(f.map(0, MNM_HUD_ACTIONS_BYTES));
        require(w != nullptr, "Failed to map V5 hud-actions file");
        const auto hostFlags = w[MNM_HACT_HOST_FLAGS];
        require((hostFlags & MNM_HUD_HOST_FLAG_NATIVE_OVERLAYS_ACTIVE) != 0u,
                "Wire must carry MNM_HUD_HOST_FLAG_NATIVE_OVERLAYS_ACTIVE");
        const auto seq = w[MNM_HACT_ENGINE_SEQ] + 2u;
        for (unsigned i = MNM_HACT_READY; i < MNM_HUD_ACTIONS_WORDS; ++i) w[i] = 0u;
        w[MNM_HACT_ACTIVE_SPELL_SLOT] = MNM_HUD_SLOT_NONE;
        w[MNM_HACT_WIZARD_SLOT] = MNM_HUD_SLOT_NONE;
        w[MNM_HACT_CAMERA_CELL_X] = 0xffffffffu;
        w[MNM_HACT_CAMERA_CELL_Y] = 0xffffffffu;
        fill(w);
        w[MNM_HACT_ENGINE_SEQ] = seq;
        f.unmap(reinterpret_cast<uchar*>(w));
    };

    // 1. V5 Dialogue card snapshot + MNM_HUD_ACTION_ADVANCE_DIALOGUE round-trip.
    writeRaw([](std::uint32_t* w) {
        w[MNM_HACT_READY] = 1u;
        w[MNM_HACT_EPOCH] = 4u;
        w[MNM_HACT_OWNER] = 0u;
        w[MNM_HACT_STATE_FLAGS] = MNM_HUD_STATE_FLAG_DIALOGUE_ACTIVE;
        w[MNM_HACT_DIALOGUE_ACTIVE] = 1u;
        w[MNM_HACT_DIALOGUE_EVENT] = 77u;
        w[MNM_HACT_DIALOGUE_STYLE] = 1u;
        w[MNM_HACT_DIALOGUE_X] = 215u;
        w[MNM_HACT_DIALOGUE_Y] = 220u;
        w[MNM_HACT_DIALOGUE_W] = 410u;
        w[MNM_HACT_DIALOGUE_H] = 160u;
        w[MNM_HACT_DIALOGUE_CANVAS_W] = 800u;
        w[MNM_HACT_DIALOGUE_CANVAS_H] = 600u;
        std::strncpy(reinterpret_cast<char*>(w + MNM_HACT_DIALOGUE_HEADING_FIRST), "Hermes", MNM_HUD_DIALOGUE_HEADING_BYTES - 1u);
        std::strncpy(reinterpret_cast<char*>(w + MNM_HACT_DIALOGUE_PORTRAIT_FIRST), "Hermes", MNM_HUD_DIALOGUE_PORTRAIT_BYTES - 1u);
        std::strncpy(reinterpret_cast<char*>(w + MNM_HACT_DIALOGUE_BODY_FIRST),
                     "Welcome to the Forest of Pain, Cornelius!", MNM_HUD_DIALOGUE_BODY_BYTES - 1u);
    });
    const auto stDlg = ch.read();
    require(stDlg.has_value() && stDlg->ready && stDlg->dialogue.active,
            "V5 dialogue card must decode when ready");
    require(stDlg->dialogue.eventId == 77u && stDlg->dialogue.style == 1u &&
            stDlg->dialogue.heading == "Hermes" && stDlg->dialogue.portrait == "Hermes" &&
            stDlg->dialogue.body.contains("Forest of Pain") &&
            stDlg->dialogue.panel == QRect(215, 220, 410, 160) &&
            stDlg->dialogue.canvas == QSize(800, 600),
            "V5 dialogue card payload mismatch");
    require(ch.advanceDialogue(77u), "advanceDialogue must send semantic action");
    {
        QFile f(path);
        require(f.open(QIODevice::ReadOnly), "Open V5 wire for advanceDialogue check");
        QByteArray raw = f.readAll();
        const auto* w = reinterpret_cast<const std::uint32_t*>(raw.constData());
        require(w[MNM_HACT_ACTION] == MNM_HUD_ACTION_ADVANCE_DIALOGUE && w[MNM_HACT_ARG0] == 77u,
                "Wire must encode MNM_HUD_ACTION_ADVANCE_DIALOGUE + eventId");
    }

    // Exercise NativeDialogueCardWidget on widescreen parent + real installed assets if present.
    QWidget host;
    host.resize(1440, 800);
    NativeDialogueCardWidget cardWidget(&host);
    const char* installedRoot = std::getenv("MNM_INSTALLED_GAME_ROOT");
    if (installedRoot && installedRoot[0]) {
        QString err;
        require(cardWidget.loadAssets(QString::fromUtf8(installedRoot), &err),
                "NativeDialogueCardWidget::loadAssets must load installed speechbox.cfg + fonts");
    }
    std::uint32_t advancedEvent = 0u;
    int skippedCount = 0;
    QObject::connect(&cardWidget, &NativeDialogueCardWidget::advanceRequested,
                     [&](std::uint32_t ev) { advancedEvent = ev; });
    QObject::connect(&cardWidget, &NativeDialogueCardWidget::skipRequested,
                     [&] { ++skippedCount; });
    cardWidget.applyCard(stDlg->dialogue, QRectF(0, 0, 1440, 800), QSize(1440, 800));
    require(cardWidget.activeEventId() == 77u && !cardWidget.isHidden(),
            "NativeDialogueCardWidget must activate and become non-hidden");
    auto* contBtn = cardWidget.findChild<QPushButton*>("nativeDialogueContinue");
    auto* skipBtn = cardWidget.findChild<QPushButton*>("nativeDialogueSkip");
    require(contBtn && skipBtn, "NativeDialogueCardWidget buttons missing");
    contBtn->click();
    require(advancedEvent == 77u, "Continue button must emit advanceRequested(eventId)");
    skipBtn->click();
    require(skippedCount == 1, "Skip button must emit skipRequested()");
    cardWidget.clearCard();
    require(cardWidget.isHidden() && cardWidget.activeEventId() == 0u,
            "clearCard() must hide NativeDialogueCardWidget");

    // 2. V5 ConfirmDialog modal snapshot (ready=0, menu open!) + MNM_HUD_ACTION_ANSWER_MODAL.
    writeRaw([](std::uint32_t* w) {
        w[MNM_HACT_READY] = 0u;
        w[MNM_HACT_MODAL_ACTIVE] = 1u;
        w[MNM_HACT_MODAL_SEQ] = 9u;
        w[MNM_HACT_MODAL_BTN_COUNT] = 2u;
        w[MNM_HACT_MODAL_OWNER_SCREEN] = 17u;
        std::strncpy(reinterpret_cast<char*>(w + MNM_HACT_MODAL_PROMPT_FIRST), "Are you sure?", MNM_HUD_MODAL_PROMPT_BYTES - 1u);
        std::strncpy(reinterpret_cast<char*>(w + MNM_HACT_MODAL_BTN0_FIRST), "Yes", MNM_HUD_MODAL_BTN_BYTES - 1u);
        std::strncpy(reinterpret_cast<char*>(w + MNM_HACT_MODAL_BTN1_FIRST), "No", MNM_HUD_MODAL_BTN_BYTES - 1u);
    });
    const auto stModal = ch.read();
    require(stModal.has_value() && !stModal->ready && stModal->modal.active,
            "V5 modal must decode even when ready=0 (menu screen)");
    require(stModal->modal.sequence == 9u && stModal->modal.buttonCount == 2u &&
            stModal->modal.ownerScreen == 17u && stModal->modal.prompt == "Are you sure?" &&
            stModal->modal.button0 == "Yes" && stModal->modal.button1 == "No",
            "V5 modal payload mismatch");
    require(!ch.answerModal(1u, 8u), "Stale modal sequence must be refused");
    require(!ch.answerModal(2u, 9u), "Out-of-range modal button answer must be refused");
    require(ch.answerModal(1u, 9u), "Valid modal answer must succeed");
    {
        QFile f(path);
        require(f.open(QIODevice::ReadOnly), "Open V5 wire for answerModal check");
        QByteArray raw = f.readAll();
        const auto* w = reinterpret_cast<const std::uint32_t*>(raw.constData());
        require(w[MNM_HACT_ACTION] == MNM_HUD_ACTION_ANSWER_MODAL &&
                w[MNM_HACT_ARG0] == 1u && w[MNM_HACT_ARG1] == 9u,
                "Wire must encode MNM_HUD_ACTION_ANSWER_MODAL + answer + modalSeq");
    }

    // Exercise NativeConfirmModal widget + real dlgback asset if installed.
    NativeConfirmModal modalWidget(&host);
    if (installedRoot && installedRoot[0]) {
        QString err;
        require(modalWidget.loadAssets(QString::fromUtf8(installedRoot), &err),
                "NativeConfirmModal::loadAssets must load Bitmaps/dlgback 800x600.bmp");
    }
    int answerCount = 0;
    std::uint32_t lastAns = 99u, lastSeq = 0u;
    QObject::connect(&modalWidget, &NativeConfirmModal::answerRequested,
                     [&](std::uint32_t a, std::uint32_t s) { ++answerCount; lastAns = a; lastSeq = s; });
    modalWidget.applyModal(stModal->modal);
    require(modalWidget.modalActive() && modalWidget.modalSequence() == 9u && !modalWidget.isHidden(),
            "NativeConfirmModal must activate for modal snapshot");
    auto* btn0 = modalWidget.findChild<QPushButton*>("nativeModalButton0");
    auto* btn1 = modalWidget.findChild<QPushButton*>("nativeModalButton1");
    require(btn0 && btn1 && btn0->text() == "Yes" && btn1->text() == "No",
            "NativeConfirmModal button labels mismatch");
    require(!btn0->isHidden() && !btn1->isHidden(),
            "Two-button confirm modal must show both buttons");
    require(btn0->x() > 400 && btn1->x() > btn0->geometry().right() + 20 &&
            btn0->y() == btn1->y() && btn0->y() > 350 && btn1->geometry().right() < 1040,
            "Confirm modal Yes/No buttons must be laid out side-by-side inside the centered panel even before parent is shown");
    btn1->click();
    btn0->click(); // Must be suppressed (already answered seq 9!)
    require(answerCount == 1 && lastAns == 1u && lastSeq == 9u,
            "NativeConfirmModal must emit exactly one answer per sequence");
    modalWidget.clearModal();
    require(!modalWidget.modalActive() && modalWidget.isHidden(),
            "clearModal() must hide NativeConfirmModal");
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QTemporaryDir dir;
    require(dir.isValid(), "Temporary dir creation failed");
    try {
        testScenePickSnapshot();
        testHostPickCoordinatorAndWire(dir);
        testHudActionsAndLiveHudWidget(dir);
        testInputForwarderDecoupling(dir);
        testRimMaintenanceWindowAllViews();
        testNativeViewportProjections(dir);
        testNativeDialogueAndConfirmModal(dir);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what());
        return 1;
    }
    std::printf("PASS: host-picking-decoupling\n");
    return 0;
}
