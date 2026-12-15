#pragma once
#include "../../protocols/include/mnm/hud_actions_v1.h"
#include <QElapsedTimer>
#include <QFile>
#include <QRect>
#include <QString>
#include <array>
#include <cstdint>
#include <optional>
#include <vector>

struct HudActionSlot {
    std::uint32_t kind = 0;  // MNM_HUD_SLOT_KIND_SPELL / ITEM
    std::uint32_t id = 0;
    std::uint32_t flags = 0;
    bool selected() const { return (flags & MNM_HUD_SLOT_FLAG_SELECTED) != 0u; }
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
    std::uint32_t cameraView = 0;
    std::uint32_t mapWidth = 0;
    std::uint32_t mapHeight = 0;
    std::uint32_t mapLayers = 0;
    QRect worldRect;
    std::vector<HudActionSlot> barSlots;
    bool ready = false;
    bool pending = false;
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
        }
        publish(alive);
    }

    std::optional<HudActionsState> read() const {
        if (!words_ || !mnm_hud_actions_header(words_)) return std::nullopt;
        const auto seq = __atomic_load_n(words_ + MNM_HACT_ENGINE_SEQ, __ATOMIC_ACQUIRE);
        if (!seq || (seq & 1u)) return std::nullopt;
        constexpr unsigned kCount = MNM_HUD_ACTIONS_WORDS - MNM_HACT_READY;
        std::uint32_t row[kCount];
        for (unsigned i = 0; i < kCount; ++i)
            row[i] = __atomic_load_n(words_ + MNM_HACT_READY + i, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (seq != __atomic_load_n(words_ + MNM_HACT_ENGINE_SEQ, __ATOMIC_ACQUIRE))
            return std::nullopt;
        // Validate reserved trailing engine words.
        for (unsigned i = 118u - MNM_HACT_READY; i < kCount; ++i)
            if (row[i] != 0u) return std::nullopt;

        const auto ready = row[MNM_HACT_READY - MNM_HACT_READY];
        const auto epoch = row[MNM_HACT_EPOCH - MNM_HACT_READY];
        const auto owner = row[MNM_HACT_OWNER - MNM_HACT_READY];
        const auto outcome = row[MNM_HACT_OUTCOME - MNM_HACT_READY];
        const auto slotCount = row[MNM_HACT_SPELL_SLOT_COUNT - MNM_HACT_READY];
        if (ready > 1u || outcome > MNM_HUD_OUTCOME_REFUSED || slotCount > MNM_HUD_MAX_SPELL_SLOTS ||
            (ready && (!epoch || owner >= 80u))) {
            return std::nullopt;
        }
        if (seq != sequence_) {
            sequence_ = seq;
            publication_.restart();
        }
        if (!publication_.isValid() || publication_.elapsed() > 1000) return std::nullopt;

        HudActionsState out;
        out.sequence = seq;
        out.ready = ready != 0u;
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
        out.cameraView = row[MNM_HACT_CAMERA_VIEW - MNM_HACT_READY];
        out.mapWidth = row[MNM_HACT_MAP_WIDTH - MNM_HACT_READY];
        out.mapHeight = row[MNM_HACT_MAP_HEIGHT - MNM_HACT_READY];
        out.mapLayers = row[MNM_HACT_MAP_LAYERS - MNM_HACT_READY];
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
            out.barSlots.push_back(HudActionSlot{row[base + 0u], row[base + 1u], row[base + 2u]});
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
            action_, arg0_, arg1_, arg2_, 0u, 0u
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
    mutable std::uint32_t sequence_ = 0;
    mutable QElapsedTimer publication_;
};
