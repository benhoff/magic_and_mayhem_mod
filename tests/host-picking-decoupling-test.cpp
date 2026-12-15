#include "box_select_overlay.hpp"
#include "gl_viewport.hpp"
#include "host_pick_channel.hpp"
#include "host_pick_coordinator.hpp"
#include "hud_actions_channel.hpp"
#include "input_forwarder.hpp"
#include "live_gameplay_hud.hpp"
#include "../apps/scene-session/live_world_player.hpp"
#include <QApplication>
#include <QFile>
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
    words[MNM_HACT_SPELL_SLOT_COUNT] = 3u;
    words[MNM_HACT_SELECTED_COUNT] = 2u;
    words[MNM_HACT_WIZARD_SLOT] = 0u;
    words[MNM_HACT_WIZARD_HEALTH] = 420u;
    words[MNM_HACT_CAMERA_VIEW] = 1u;
    words[MNM_HACT_MAP_WIDTH] = 48u;
    words[MNM_HACT_MAP_HEIGHT] = 48u;
    words[MNM_HACT_MAP_LAYERS] = 4u;
    words[MNM_HACT_WORLD_LEFT] = 0u;
    words[MNM_HACT_WORLD_TOP] = 0u;
    words[MNM_HACT_WORLD_RIGHT] = 800u;
    words[MNM_HACT_WORLD_BOTTOM] = 480u;
    // Slot 0: spell 17, Slot 1: item 5, Slot 2: spell 73
    words[MNM_HACT_SLOTS_FIRST + 0] = MNM_HUD_SLOT_KIND_SPELL;
    words[MNM_HACT_SLOTS_FIRST + 1] = 17u;
    words[MNM_HACT_SLOTS_FIRST + 2] = activeSpellSlot == 0u ? std::uint32_t(MNM_HUD_SLOT_FLAG_SELECTED) : 0u;
    words[MNM_HACT_SLOTS_FIRST + 3] = MNM_HUD_SLOT_KIND_ITEM;
    words[MNM_HACT_SLOTS_FIRST + 4] = 5u;
    words[MNM_HACT_SLOTS_FIRST + 5] = 0u;
    words[MNM_HACT_SLOTS_FIRST + 6] = MNM_HUD_SLOT_KIND_SPELL;
    words[MNM_HACT_SLOTS_FIRST + 7] = 73u;
    words[MNM_HACT_SLOTS_FIRST + 8] = activeSpellSlot == 2u ? std::uint32_t(MNM_HUD_SLOT_FLAG_SELECTED) : 0u;
    for (unsigned i = 118u; i < MNM_HUD_ACTIONS_WORDS; ++i) words[i] = 0u;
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
    writeEngineHudState(hudPath, 2u, 9u, 0u, 0u, MNM_HUD_OUTCOME_NONE, 0u, false);

    const auto st = channel.read();
    require(st && st->ready && st->epoch == 9u && st->owner == 0u &&
            st->wizardHealth == 420u && st->barSlots.size() == 3u &&
            st->activeSpellSlot == 0u && st->worldRect == QRect(0, 0, 800, 480),
            "HudActionsChannel read state mismatch");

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
    QObject::connect(&hud, &LiveGameplayHud::togglePauseRequested, [&] {
        require(channel.togglePause(), "togglePause failed");
    });
    QObject::connect(&hud, &LiveGameplayHud::openMenuRequested, [&] {
        require(channel.openMenu(), "openMenu failed");
    });

    hud.applyState(st);

    // Click spell slot 2 ("Spell #73") inside WizardSpellBar -> semantic SELECT_SPELL_SLOT(2)
    auto* spellBtn = hud.findChild<QPushButton*>(QStringLiteral("Spell #73"));
    require(spellBtn != nullptr, "LiveGameplayHud must expose native spell button for slot 2");
    spellBtn->click();
    std::uint32_t req = 0, act = 0, a0 = 0, a1 = 0, a2 = 0;
    readHostHudRequest(hudPath, req, act, a0, a1, a2);
    require(req == 1u && act == MNM_HUD_ACTION_SELECT_SPELL_SLOT && a0 == 2u && a1 == 0u,
            "Clicking native spell button must emit SELECT_SPELL_SLOT(2)");

    // Click Pause -> TOGGLE_PAUSE
    auto* pauseBtn = hud.findChild<QPushButton*>(QStringLiteral("liveHudPause"));
    require(pauseBtn != nullptr, "Pause button missing");
    pauseBtn->click();
    readHostHudRequest(hudPath, req, act, a0, a1, a2);
    require(req == 2u && act == MNM_HUD_ACTION_TOGGLE_PAUSE,
            "Clicking native Pause button must emit TOGGLE_PAUSE");

    // Click Stop -> STOP_SELECTION
    auto* stopBtn = hud.findChild<QPushButton*>(QStringLiteral("liveHudStop"));
    require(stopBtn != nullptr && stopBtn->isEnabled(), "Stop button missing/disabled");
    stopBtn->click();
    readHostHudRequest(hudPath, req, act, a0, a1, a2);
    require(req == 3u && act == MNM_HUD_ACTION_STOP_SELECTION,
            "Clicking native Stop button must emit STOP_SELECTION");

    // Click Focus Wizard -> SELECT_WIZARD(focus=1)
    auto* wizBtn = hud.findChild<QPushButton*>(QStringLiteral("hudFocusWizard"));
    require(wizBtn != nullptr, "Focus wizard button missing");
    wizBtn->click();
    readHostHudRequest(hudPath, req, act, a0, a1, a2);
    require(req == 4u && act == MNM_HUD_ACTION_SELECT_WIZARD && a0 == 1u,
            "Clicking native Focus Wizard button must emit SELECT_WIZARD(1)");

    // Click Rotate CW -> ROTATE_CAMERA(1)
    auto* rotCwBtn = hud.findChild<QPushButton*>(QStringLiteral("liveHudRotCw"));
    require(rotCwBtn != nullptr, "Rotate CW button missing");
    rotCwBtn->click();
    readHostHudRequest(hudPath, req, act, a0, a1, a2);
    require(req == 5u && act == MNM_HUD_ACTION_ROTATE_CAMERA && a0 == 1u,
            "Clicking native Rotate CW button must emit ROTATE_CAMERA(1)");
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
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what());
        return 1;
    }
    std::printf("PASS: host-picking-decoupling\n");
    return 0;
}
