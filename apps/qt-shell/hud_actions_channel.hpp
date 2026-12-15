#pragma once
#include "../../protocols/include/mnm/hud_actions_v1.h"
#include <QElapsedTimer>
#include <QFile>
#include <QRect>
#include <QString>
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

struct HudActionSlot {
    std::uint32_t kind = 0;  // MNM_HUD_SLOT_KIND_SPELL / ITEM
    std::uint32_t id = 0;
    std::uint32_t flags = 0;
    std::uint32_t manaCost = 0;
    std::uint32_t count = 0;
    std::uint32_t iconFrame = 0;
    std::uint32_t tooltipId = 0;
    std::uint32_t cooldownTicks = 0;
    bool selected() const { return (flags & MNM_HUD_SLOT_FLAG_SELECTED) != 0u; }
    bool disabled() const { return (flags & MNM_HUD_SLOT_FLAG_DISABLED) != 0u; }
    bool affordable() const { return (flags & MNM_HUD_SLOT_FLAG_AFFORDABLE) != 0u; }
    bool onCooldown() const { return (flags & MNM_HUD_SLOT_FLAG_COOLDOWN) != 0u || cooldownTicks > 0u; }
};

struct HudActionUnit {
    std::uint32_t slot = 0;
    std::uint32_t type = 0;
    std::uint32_t faction = 0; // MNM_HUD_FACTION_*
    std::uint32_t flags = 0;   // MNM_HUD_UNIT_FLAG_*
    std::uint32_t health = 0;
    std::uint32_t maxHealth = 1;
    int cellX = 0;
    int cellY = 0;
    int cellZ = 0;
    std::uint32_t owner = 0;
    std::uint32_t action = 0;
    int controlGroup = -1; // -1=none, 0..9
    bool selected() const { return (flags & MNM_HUD_UNIT_FLAG_SELECTED) != 0u; }
    bool wizard() const { return (flags & MNM_HUD_UNIT_FLAG_WIZARD) != 0u; }
    bool producing() const { return (flags & MNM_HUD_UNIT_FLAG_PRODUCING) != 0u; }
    bool haste() const { return (flags & MNM_HUD_UNIT_FLAG_HASTE) != 0u; }
    bool poison() const { return (flags & MNM_HUD_UNIT_FLAG_POISON) != 0u; }
    bool shield() const { return (flags & MNM_HUD_UNIT_FLAG_SHIELD) != 0u; }
    bool invisible() const { return (flags & MNM_HUD_UNIT_FLAG_INVISIBLE) != 0u; }
    bool levitate() const { return (flags & MNM_HUD_UNIT_FLAG_LEVITATE) != 0u; }
};

struct HudActionRival {
    std::uint32_t slot = 0;
    std::uint32_t owner = 0;
    std::uint32_t faction = MNM_HUD_FACTION_ENEMY;
    bool alive = false;
    std::uint32_t health = 0;
    std::uint32_t maxHealth = 1;
};

struct HudActionHoverTarget {
    std::uint32_t kind = MNM_HUD_HOVER_TARGET_NONE; // 0=none, 1=unit, 2=artifact
    std::uint32_t slot = 0;
    std::uint32_t type = 0;
    std::uint32_t faction = MNM_HUD_FACTION_NEUTRAL;
    std::uint32_t flags = 0;
    std::uint32_t health = 0;
    std::uint32_t maxHealth = 1;
    std::uint32_t owner = 0;
    std::uint32_t action = 0;
    std::uint32_t extra = 0;
    bool valid() const { return kind != MNM_HUD_HOVER_TARGET_NONE; }
    bool isUnit() const { return kind == MNM_HUD_HOVER_TARGET_UNIT; }
    bool isArtifact() const { return kind == MNM_HUD_HOVER_TARGET_ARTIFACT; }
};

struct HudActionAlert {
    std::uint32_t sequence = 0;
    std::uint32_t ttlTicks = 0;
    QString text;
};

struct HudDialogueCardSnapshot {
    bool active = false;
    std::uint32_t eventId = 0;
    std::uint32_t style = 0;
    QRect panel;
    QSize canvas;
    QString heading;
    QString portrait;
    QString body;
};

struct HudConfirmModalSnapshot {
    bool active = false;
    std::uint32_t sequence = 0;
    std::uint32_t buttonCount = 0;
    std::uint32_t ownerScreen = 0;
    QString prompt;
    QString button0;
    QString button1;
};

struct HudActionsState {
    std::uint32_t sequence = 0;
    std::uint32_t epoch = 0;
    std::uint32_t owner = 0;
    std::uint32_t ack = 0;
    std::uint32_t outcome = 0;
    std::uint32_t inputMode = 0;
    bool paused = false;
    std::uint32_t hoverKind = 0;
    std::uint32_t activeSpellSlot = MNM_HUD_SLOT_NONE;
    std::uint32_t selectedCount = 0;
    std::uint32_t wizardSlot = MNM_HUD_SLOT_NONE;
    std::uint32_t wizardHealth = 0;
    std::uint32_t wizardMaxHealth = 0;
    std::uint32_t wizardMana = 0;
    std::uint32_t wizardMaxMana = 0;
    std::uint32_t controlUsed = 0;
    std::uint32_t controlLimit = 0;
    std::uint32_t manaRate = 0;
    std::uint32_t manaPeriod = 0;
    std::uint32_t manaProducers = 0;
    std::uint32_t enemyWizardHealth = 0;
    std::uint32_t enemyWizardMaxHealth = 0;
    std::uint32_t cameraView = 0;
    int cameraCellX = -1;
    int cameraCellY = -1;
    std::uint32_t mapWidth = 0;
    std::uint32_t mapHeight = 0;
    std::uint32_t mapLayers = 0;
    std::uint32_t stateFlags = 0;
    std::uint32_t worldTick = 0;
    std::uint32_t bypassHudGroup1 = 0;
    std::uint32_t bypassMinimap = 0;
    std::uint32_t bypassPostQueue = 0;
    std::uint32_t bypassCursorOverlay = 0;
    std::array<std::uint32_t, MNM_HUD_MAX_GROUPS> groupCounts{};
    std::uint32_t idleCount = 0;
    std::uint32_t alertSeq = 0;
    QRect worldRect;
    std::vector<HudActionSlot> barSlots;
    std::vector<HudActionUnit> units;
    std::vector<HudActionRival> rivals;
    HudActionHoverTarget hoverTarget;
    std::vector<HudActionAlert> alerts;
    HudDialogueCardSnapshot dialogue;
    HudConfirmModalSnapshot modal;
    bool ready = false;
    bool pending = false;

    bool dialogueActive() const { return (stateFlags & MNM_HUD_STATE_FLAG_DIALOGUE_ACTIVE) != 0u; }
    bool bannerActive() const { return (stateFlags & MNM_HUD_STATE_FLAG_BANNER_ACTIVE) != 0u; }
};

// Session-owned versioned wire for semantic HUD actions and live HUD state.
// Presentation widgets consume HudActionsState and trigger semantic methods;
// wire offsets and PE32 details stay strictly behind this adapter.
class HudActionsChannel {
public:
    ~HudActionsChannel() { close(); }

    void close() {
        if (words_) {
            publish(false);
            file_.unmap(reinterpret_cast<uchar*>(words_));
            words_ = nullptr;
        }
        file_.close();
        request_ = heartbeat_ = sequence_ = 0;
        expectedEpoch_ = 0;
        expectedOwner_ = 80;
        action_ = arg0_ = arg1_ = arg2_ = 0;
        hostFlags_ = 0;
        publication_.invalidate();
    }

    bool create(const QString& path) {
        close();
        file_.setFileName(path);
        if (!file_.open(QIODevice::ReadWrite | QIODevice::Truncate)) return false;
        std::array<std::uint32_t, MNM_HUD_ACTIONS_WORDS> header{};
        header[0] = MNM_HUD_ACTIONS_MAGIC0;
        header[1] = MNM_HUD_ACTIONS_MAGIC1;
        header[2] = MNM_HUD_ACTIONS_VERSION;
        header[3] = MNM_HUD_ACTIONS_BYTES;
        if (file_.write(reinterpret_cast<const char*>(header.data()), MNM_HUD_ACTIONS_BYTES) !=
                qint64(MNM_HUD_ACTIONS_BYTES) ||
            !file_.flush()) {
            close();
            return false;
        }
        words_ = reinterpret_cast<std::uint32_t*>(file_.map(0, MNM_HUD_ACTIONS_BYTES));
        return words_ != nullptr;
    }

    void heartbeat(bool alive) {
        if (!alive) {
            expectedEpoch_ = 0;
            expectedOwner_ = 80;
            hostFlags_ = 0;
        }
        publish(alive);
    }

    void setNativeHudActive(bool active, bool nativeCursor = false, bool nativeOverlays = false) {
        std::uint32_t next = hostFlags_ & ~(MNM_HUD_HOST_FLAG_NATIVE_HUD_ACTIVE |
                                            MNM_HUD_HOST_FLAG_NATIVE_CURSOR_ACTIVE |
                                            MNM_HUD_HOST_FLAG_NATIVE_OVERLAYS_ACTIVE);
        if (active) next |= MNM_HUD_HOST_FLAG_NATIVE_HUD_ACTIVE;
        if (active && nativeCursor) next |= MNM_HUD_HOST_FLAG_NATIVE_CURSOR_ACTIVE;
        if (nativeOverlays) next |= MNM_HUD_HOST_FLAG_NATIVE_OVERLAYS_ACTIVE;
        if (next != hostFlags_ || active || nativeOverlays) {
            hostFlags_ = next;
            publish(true);
        }
    }

    bool nativeHudActive() const {
        return (hostFlags_ & MNM_HUD_HOST_FLAG_NATIVE_HUD_ACTIVE) != 0u;
    }

    bool nativeCursorActive() const {
        return (hostFlags_ & MNM_HUD_HOST_FLAG_NATIVE_CURSOR_ACTIVE) != 0u;
    }

    bool nativeOverlaysActive() const {
        return (hostFlags_ & MNM_HUD_HOST_FLAG_NATIVE_OVERLAYS_ACTIVE) != 0u;
    }

    void resetFreshness() const {
        publication_.invalidate();
    }

    std::optional<HudActionsState> read() const {
        if (!words_ || !mnm_hud_actions_header(words_)) return std::nullopt;
        constexpr unsigned kCount = MNM_HUD_ACTIONS_WORDS - MNM_HACT_READY;
        std::uint32_t row[kCount];
        std::uint32_t seq = 0u;
        bool consistent = false;
        for (int attempt = 0; attempt < 4; ++attempt) {
            seq = __atomic_load_n(words_ + MNM_HACT_ENGINE_SEQ, __ATOMIC_ACQUIRE);
            if (!seq || (seq & 1u)) continue;
            for (unsigned i = 0; i < kCount; ++i)
                row[i] = __atomic_load_n(words_ + MNM_HACT_READY + i, __ATOMIC_RELAXED);
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
            if (seq == __atomic_load_n(words_ + MNM_HACT_ENGINE_SEQ, __ATOMIC_ACQUIRE)) {
                consistent = true;
                break;
            }
        }
        if (!consistent) return std::nullopt;
        for (unsigned i = MNM_HACT_ENGINE_RES_FIRST - MNM_HACT_READY; i < kCount; ++i)
            if (row[i] != 0u) return std::nullopt;

        const auto ready = row[MNM_HACT_READY - MNM_HACT_READY];
        const auto epoch = row[MNM_HACT_EPOCH - MNM_HACT_READY];
        const auto owner = row[MNM_HACT_OWNER - MNM_HACT_READY];
        const auto outcome = row[MNM_HACT_OUTCOME - MNM_HACT_READY];
        const auto slotCount = row[MNM_HACT_SPELL_SLOT_COUNT - MNM_HACT_READY];
        const auto unitCount = row[MNM_HACT_UNIT_COUNT - MNM_HACT_READY];
        const auto stateFlags = row[MNM_HACT_STATE_FLAGS - MNM_HACT_READY];
        const auto rivalCount = row[MNM_HACT_RIVAL_COUNT - MNM_HACT_READY];
        const auto alertCount = row[MNM_HACT_ALERT_COUNT - MNM_HACT_READY];
        const auto hoverValid = row[MNM_HACT_HOVER_VALID - MNM_HACT_READY];
        const auto dlgActive = row[MNM_HACT_DIALOGUE_ACTIVE - MNM_HACT_READY];
        const auto dlgStyle = row[MNM_HACT_DIALOGUE_STYLE - MNM_HACT_READY];
        const auto modalActive = row[MNM_HACT_MODAL_ACTIVE - MNM_HACT_READY];
        const auto modalBtnCount = row[MNM_HACT_MODAL_BTN_COUNT - MNM_HACT_READY];
        if (ready > 1u || outcome > MNM_HUD_OUTCOME_REFUSED ||
            slotCount > MNM_HUD_MAX_SPELL_SLOTS || unitCount > MNM_HUD_MAX_UNITS ||
            (stateFlags & ~MNM_HUD_STATE_ALL_FLAGS) != 0u ||
            rivalCount > MNM_HUD_MAX_RIVALS || alertCount > MNM_HUD_MAX_ALERTS ||
            hoverValid > MNM_HUD_HOVER_TARGET_ARTIFACT ||
            dlgActive > 1u || dlgStyle > 33u ||
            modalActive > 1u || modalBtnCount > 2u ||
            (ready && (!epoch || owner >= 80u))) {
            return std::nullopt;
        }
        if (seq != sequence_) {
            sequence_ = seq;
            publication_.restart();
        }
        const bool fresh = publication_.isValid() && publication_.elapsed() <= 350;

        HudActionsState out;
        out.sequence = seq;
        out.ready = fresh && (ready != 0u);
        out.epoch = epoch;
        out.owner = owner;
        out.ack = row[MNM_HACT_ACK_ID - MNM_HACT_READY];
        out.outcome = outcome;
        out.pending = request_ != out.ack;
        out.inputMode = row[MNM_HACT_INPUT_MODE - MNM_HACT_READY];
        out.paused = row[MNM_HACT_PAUSED - MNM_HACT_READY] != 0u;
        out.hoverKind = row[MNM_HACT_HOVER_KIND - MNM_HACT_READY];
        out.activeSpellSlot = row[MNM_HACT_ACTIVE_SPELL_SLOT - MNM_HACT_READY];
        out.selectedCount = row[MNM_HACT_SELECTED_COUNT - MNM_HACT_READY];
        out.wizardSlot = row[MNM_HACT_WIZARD_SLOT - MNM_HACT_READY];
        out.wizardHealth = row[MNM_HACT_WIZARD_HEALTH - MNM_HACT_READY];
        out.wizardMaxHealth = row[MNM_HACT_WIZARD_MAX_HEALTH - MNM_HACT_READY];
        out.wizardMana = row[MNM_HACT_WIZARD_MANA - MNM_HACT_READY];
        out.wizardMaxMana = row[MNM_HACT_WIZARD_MAX_MANA - MNM_HACT_READY];
        out.controlUsed = row[MNM_HACT_CONTROL_USED - MNM_HACT_READY];
        out.controlLimit = row[MNM_HACT_CONTROL_LIMIT - MNM_HACT_READY];
        out.manaRate = row[MNM_HACT_MANA_RATE - MNM_HACT_READY];
        out.manaPeriod = row[MNM_HACT_MANA_PERIOD - MNM_HACT_READY];
        out.manaProducers = row[MNM_HACT_MANA_PRODUCERS - MNM_HACT_READY];
        out.enemyWizardHealth = row[MNM_HACT_ENEMY_WIZARD_HEALTH - MNM_HACT_READY];
        out.enemyWizardMaxHealth = row[MNM_HACT_ENEMY_WIZARD_MAX_HEALTH - MNM_HACT_READY];
        out.cameraView = row[MNM_HACT_CAMERA_VIEW - MNM_HACT_READY];
        out.cameraCellX = int(std::int32_t(row[MNM_HACT_CAMERA_CELL_X - MNM_HACT_READY]));
        out.cameraCellY = int(std::int32_t(row[MNM_HACT_CAMERA_CELL_Y - MNM_HACT_READY]));
        out.mapWidth = row[MNM_HACT_MAP_WIDTH - MNM_HACT_READY];
        out.mapHeight = row[MNM_HACT_MAP_HEIGHT - MNM_HACT_READY];
        out.mapLayers = row[MNM_HACT_MAP_LAYERS - MNM_HACT_READY];
        out.stateFlags = stateFlags;
        out.worldTick = row[MNM_HACT_WORLD_TICK - MNM_HACT_READY];
        out.bypassHudGroup1 = row[MNM_HACT_BYPASS_HUD_GROUP1 - MNM_HACT_READY];
        out.bypassMinimap = row[MNM_HACT_BYPASS_MINIMAP - MNM_HACT_READY];
        out.bypassPostQueue = row[MNM_HACT_BYPASS_POST_QUEUE - MNM_HACT_READY];
        out.bypassCursorOverlay = row[MNM_HACT_BYPASS_CURSOR_OVERLAY - MNM_HACT_READY];
        for (unsigned g = 0; g < MNM_HUD_MAX_GROUPS; ++g) {
            out.groupCounts[g] = row[(MNM_HACT_GROUP_COUNTS_FIRST - MNM_HACT_READY) + g];
        }
        out.idleCount = row[MNM_HACT_IDLE_COUNT - MNM_HACT_READY];
        out.alertSeq = row[MNM_HACT_ALERT_SEQ - MNM_HACT_READY];
        const int wl = int(std::int32_t(row[MNM_HACT_WORLD_LEFT - MNM_HACT_READY]));
        const int wt = int(std::int32_t(row[MNM_HACT_WORLD_TOP - MNM_HACT_READY]));
        const int wr = int(std::int32_t(row[MNM_HACT_WORLD_RIGHT - MNM_HACT_READY]));
        const int wb = int(std::int32_t(row[MNM_HACT_WORLD_BOTTOM - MNM_HACT_READY]));
        if (wr > wl && wb > wt && wr <= 4096 && wb <= 4096 && wl >= 0 && wt >= 0) {
            out.worldRect = QRect(wl, wt, wr - wl, wb - wt);
        }
        out.barSlots.reserve(slotCount);
        for (unsigned s = 0; s < slotCount; ++s) {
            const unsigned base = (MNM_HACT_SLOTS_FIRST - MNM_HACT_READY) + s * MNM_HUD_SLOT_WORDS;
            const auto meta = row[base + 5u];
            const auto cd = row[(MNM_HACT_SLOT_COOLDOWNS_FIRST - MNM_HACT_READY) + s];
            out.barSlots.push_back(HudActionSlot{
                row[base + 0u],
                row[base + 1u],
                row[base + 2u],
                row[base + 3u],
                row[base + 4u],
                meta & 0xffffu,
                (meta >> 16) & 0xffffu,
                cd
            });
        }
        out.units.reserve(unitCount);
        for (unsigned u = 0; u < unitCount; ++u) {
            const unsigned base = (MNM_HACT_UNITS_FIRST - MNM_HACT_READY) + u * MNM_HUD_UNIT_WORDS;
            const auto idWord = row[base + 0u];
            const auto vitals = row[base + 1u];
            const auto cell = row[base + 2u];
            const auto extra = row[base + 3u];
            const auto hp = vitals & 0xffffu;
            const auto mh = (vitals >> 16) & 0xffffu;
            const auto gPlusOne = (extra >> 16) & 0xfu;
            out.units.push_back(HudActionUnit{
                idWord & 0xffu,
                (idWord >> 8) & 0xffu,
                (idWord >> 16) & 0x3u,
                idWord >> 18,
                hp,
                mh > 0u ? mh : std::max(1u, hp),
                int(cell & 0x3ffu),
                int((cell >> 10) & 0x3ffu),
                int((cell >> 20) & 0x3ffu),
                extra & 0xffu,
                (extra >> 8) & 0xffu,
                (gPlusOne >= 1u && gPlusOne <= MNM_HUD_MAX_GROUPS) ? int(gPlusOne - 1u) : -1
            });
        }
        out.rivals.reserve(rivalCount);
        for (unsigned r = 0; r < rivalCount; ++r) {
            const unsigned base = (MNM_HACT_RIVALS_FIRST - MNM_HACT_READY) + r * MNM_HUD_RIVAL_WORDS;
            const auto w0 = row[base + 0u];
            const auto w1 = row[base + 1u];
            const auto hp = w1 & 0xffffu;
            const auto mh = (w1 >> 16) & 0xffffu;
            out.rivals.push_back(HudActionRival{
                w0 & 0xffu,
                (w0 >> 8) & 0xffu,
                (w0 >> 16) & 0x3u,
                ((w0 >> 18) & 0x1u) != 0u,
                hp,
                mh > 0u ? mh : std::max(1u, hp)
            });
        }
        if (hoverValid != MNM_HUD_HOVER_TARGET_NONE) {
            const auto hid = row[MNM_HACT_HOVER_ID - MNM_HACT_READY];
            const auto hvit = row[MNM_HACT_HOVER_VITALS - MNM_HACT_READY];
            const auto hmeta = row[MNM_HACT_HOVER_META - MNM_HACT_READY];
            const auto hp = hvit & 0xffffu;
            const auto mh = (hvit >> 16) & 0xffffu;
            out.hoverTarget = HudActionHoverTarget{
                hoverValid,
                hid & 0xffu,
                (hid >> 8) & 0xffu,
                (hid >> 16) & 0x3u,
                hid >> 18,
                hp,
                mh > 0u ? mh : std::max(1u, hp),
                hmeta & 0xffu,
                (hmeta >> 8) & 0xffu,
                row[MNM_HACT_HOVER_EXTRA - MNM_HACT_READY]
            };
        }
        out.alerts.reserve(alertCount);
        for (unsigned a = 0; a < alertCount; ++a) {
            const unsigned base = (MNM_HACT_ALERTS_FIRST - MNM_HACT_READY) + a * MNM_HUD_ALERT_WORDS;
            const auto header = row[base + 0u];
            char textBuf[MNM_HUD_ALERT_TEXT_BYTES + 1u];
            std::memcpy(textBuf, &row[base + 1u], MNM_HUD_ALERT_TEXT_BYTES);
            textBuf[MNM_HUD_ALERT_TEXT_BYTES] = '\0';
            QString text = QString::fromLatin1(textBuf).trimmed();
            if (!text.isEmpty()) {
                out.alerts.push_back(HudActionAlert{
                    header & 0xffffu,
                    (header >> 16) & 0xffffu,
                    std::move(text)
                });
            }
        }
        auto readString = [&](unsigned firstWord, unsigned maxBytes) -> QString {
            std::vector<char> buf(maxBytes + 1u, '\0');
            std::memcpy(buf.data(), &row[firstWord - MNM_HACT_READY], maxBytes);
            buf[maxBytes] = '\0';
            return QString::fromLatin1(buf.data());
        };
        if (fresh && ready && dlgActive == 1u) {
            const auto dx = row[MNM_HACT_DIALOGUE_X - MNM_HACT_READY];
            const auto dy = row[MNM_HACT_DIALOGUE_Y - MNM_HACT_READY];
            const auto dw = row[MNM_HACT_DIALOGUE_W - MNM_HACT_READY];
            const auto dh = row[MNM_HACT_DIALOGUE_H - MNM_HACT_READY];
            const auto cw = row[MNM_HACT_DIALOGUE_CANVAS_W - MNM_HACT_READY];
            const auto ch = row[MNM_HACT_DIALOGUE_CANVAS_H - MNM_HACT_READY];
            if (((cw == 800u && ch == 600u) || (cw == 640u && ch == 480u)) &&
                dw > 0u && dh > 0u && dw <= cw && dh <= ch &&
                dx <= cw - dw && dy <= ch - dh) {
                out.dialogue.active = true;
                out.dialogue.eventId = row[MNM_HACT_DIALOGUE_EVENT - MNM_HACT_READY];
                out.dialogue.style = dlgStyle;
                out.dialogue.panel = QRect(int(dx), int(dy), int(dw), int(dh));
                out.dialogue.canvas = QSize(int(cw), int(ch));
                out.dialogue.heading = readString(MNM_HACT_DIALOGUE_HEADING_FIRST, MNM_HUD_DIALOGUE_HEADING_BYTES).trimmed();
                out.dialogue.portrait = readString(MNM_HACT_DIALOGUE_PORTRAIT_FIRST, MNM_HUD_DIALOGUE_PORTRAIT_BYTES).trimmed();
                out.dialogue.body = readString(MNM_HACT_DIALOGUE_BODY_FIRST, MNM_HUD_DIALOGUE_BODY_BYTES).trimmed();
            }
        }
        if (fresh && modalActive == 1u && modalBtnCount >= 1u && modalBtnCount <= 2u) {
            const auto mseq = row[MNM_HACT_MODAL_SEQ - MNM_HACT_READY];
            if (mseq != 0u) {
                out.modal.active = true;
                out.modal.sequence = mseq;
                out.modal.buttonCount = modalBtnCount;
                out.modal.ownerScreen = row[MNM_HACT_MODAL_OWNER_SCREEN - MNM_HACT_READY];
                out.modal.prompt = readString(MNM_HACT_MODAL_PROMPT_FIRST, MNM_HUD_MODAL_PROMPT_BYTES).trimmed();
                out.modal.button0 = readString(MNM_HACT_MODAL_BTN0_FIRST, MNM_HUD_MODAL_BTN_BYTES).trimmed();
                out.modal.button1 = readString(MNM_HACT_MODAL_BTN1_FIRST, MNM_HUD_MODAL_BTN_BYTES).trimmed();
                if (out.modal.button0.isEmpty()) out.modal.button0 = QStringLiteral("OK");
            }
        }
        return out;
    }

    bool selectSpellSlot(std::uint32_t slot) {
        return send(MNM_HUD_ACTION_SELECT_SPELL_SLOT, slot, 0u, 0u);
    }
    bool selectSpellById(std::uint32_t spellId) {
        return send(MNM_HUD_ACTION_SELECT_SPELL_SLOT, spellId, 1u, 0u);
    }
    bool cancelSpell() { return send(MNM_HUD_ACTION_CANCEL_SPELL, 0u, 0u, 0u); }
    bool selectActor(std::uint32_t slot, bool toggle) {
        return send(MNM_HUD_ACTION_SELECT_ACTOR, slot, toggle ? 1u : 0u, 0u);
    }
    bool selectAll() { return send(MNM_HUD_ACTION_SELECT_ALL, 0u, 0u, 0u); }
    bool selectGroup(std::uint32_t group, bool focus = false) {
        if (group >= MNM_HUD_MAX_GROUPS) return false;
        return send(MNM_HUD_ACTION_SELECT_GROUP, group, focus ? 1u : 0u, 0u);
    }
    bool selectIdle() { return send(MNM_HUD_ACTION_SELECT_IDLE, 0u, 0u, 0u); }
    bool orderMoveCell(std::uint32_t x, std::uint32_t y, std::uint32_t z = 0u) {
        return send(MNM_HUD_ACTION_ORDER_MOVE_CELL, x, y, z);
    }
    bool focusActor(std::uint32_t slot = MNM_HUD_SLOT_NONE) {
        return send(MNM_HUD_ACTION_FOCUS_ACTOR, slot, 0u, 0u);
    }
    bool moveCameraToCell(std::uint32_t x, std::uint32_t y, std::uint32_t z = 0u) {
        return send(MNM_HUD_ACTION_CAMERA_CELL, x, y, z);
    }
    bool rotateCamera(bool clockwise) {
        return send(MNM_HUD_ACTION_ROTATE_CAMERA, clockwise ? 1u : 0u, 0u, 0u);
    }
    bool stopSelection() { return send(MNM_HUD_ACTION_STOP_SELECTION, 0u, 0u, 0u); }
    bool togglePause() { return send(MNM_HUD_ACTION_TOGGLE_PAUSE, 0u, 0u, 0u); }
    bool openMenu() { return send(MNM_HUD_ACTION_OPEN_MENU, 0u, 0u, 0u); }
    bool selectWizard(bool focus) {
        return send(MNM_HUD_ACTION_SELECT_WIZARD, focus ? 1u : 0u, 0u, 0u);
    }
    bool advanceDialogue(std::uint32_t eventId) {
        return send(MNM_HUD_ACTION_ADVANCE_DIALOGUE, eventId, 0u, 0u);
    }
    bool answerModal(std::uint32_t answer, std::uint32_t modalSeq) {
        const auto state = read();
        if (!state || !state->modal.active || state->modal.sequence != modalSeq ||
            answer >= state->modal.buttonCount || request_ == UINT32_MAX) {
            return false;
        }
        action_ = MNM_HUD_ACTION_ANSWER_MODAL;
        arg0_ = answer;
        arg1_ = modalSeq;
        arg2_ = 0u;
        ++request_;
        publish(true);
        return true;
    }

private:
    bool send(std::uint32_t action, std::uint32_t arg0, std::uint32_t arg1, std::uint32_t arg2) {
        const auto state = read();
        if (!state || !state->ready || request_ == UINT32_MAX) return false;
        expectedEpoch_ = state->epoch;
        expectedOwner_ = state->owner;
        action_ = action;
        arg0_ = arg0;
        arg1_ = arg1;
        arg2_ = arg2;
        ++request_;
        publish(true);
        return true;
    }

    void publish(bool alive) {
        if (!words_) return;
        const auto seq = __atomic_load_n(words_ + MNM_HACT_HOST_SEQ, __ATOMIC_RELAXED);
        __atomic_store_n(words_ + MNM_HACT_HOST_SEQ, seq + 1u, __ATOMIC_SEQ_CST);
        const std::uint32_t row[11] = {
            alive ? 1u : 0u, ++heartbeat_, request_, expectedEpoch_, expectedOwner_,
            action_, arg0_, arg1_, arg2_, alive ? hostFlags_ : 0u, 0u
        };
        for (unsigned i = 0; i < 11u; ++i)
            __atomic_store_n(words_ + MNM_HACT_ALIVE + i, row[i], __ATOMIC_RELAXED);
        __atomic_store_n(words_ + MNM_HACT_HOST_SEQ, seq + 2u, __ATOMIC_RELEASE);
    }

    QFile file_;
    std::uint32_t* words_ = nullptr;
    std::uint32_t request_ = 0, heartbeat_ = 0;
    std::uint32_t expectedEpoch_ = 0, expectedOwner_ = 80;
    std::uint32_t action_ = 0, arg0_ = 0, arg1_ = 0, arg2_ = 0;
    std::uint32_t hostFlags_ = 0;
    mutable std::uint32_t sequence_ = 0;
    mutable QElapsedTimer publication_;
};
