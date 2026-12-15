#pragma once
#include "../../protocols/include/mnm/host_pick_v1.h"
#include <QElapsedTimer>
#include <QFile>
#include <QRect>
#include <QString>
#include <array>
#include <cstdint>
#include <mutex>
#include <optional>

struct HostPickPublish {
    bool active = false;
    std::uint32_t flags = 0;
    std::uint32_t mapGeneration = 0;
    std::uint64_t worldGeneration = 0;
    std::int32_t cursorX = 0;
    std::int32_t cursorY = 0;
    std::int32_t viewportW = 0;
    std::int32_t viewportH = 0;
    std::int32_t groundX = -1;
    std::int32_t groundY = -1;
    std::int32_t groundZ = -1;
    std::int32_t groundDepth = 0;
    std::int32_t actorDepth = 0;
    std::int32_t artifactDepth = 0;
    std::uint32_t actorSlot = MNM_HOST_PICK_NONE_SLOT;
    std::uint32_t artifactSlot = MNM_HOST_PICK_NONE_SLOT;
    std::uint32_t hoverKind = 0;
    std::uint32_t boxCommitSeq = 0;
    std::int32_t boxLeft = 0;
    std::int32_t boxTop = 0;
    std::int32_t boxRight = 0;
    std::int32_t boxBottom = 0;
    std::array<std::uint32_t, MNM_HOST_PICK_MASK_WORDS> boxActorMask{};
    std::uint32_t nonWaterCount = 0;
};

struct HostPickFeedback {
    std::uint32_t sequence = 0;
    std::uint32_t appliedWorlds = 0;
    std::uint32_t syncClicks = 0;
    std::uint32_t boxCommitAck = 0;
    std::uint32_t boxCommitSelected = 0;
    std::uint32_t resolvedHoverKind = 0;
    std::uint32_t inputMode = 0;
    std::uint32_t rimMaintWorlds = 0;
    std::uint32_t rimMaintCells = 0;
    std::uint32_t directMaintWorlds = 0;
    QRect pe32Viewport;
    bool fresh = false;
};

// Session-layer writer/reader for <world-continuous>.pick (host_pick_v1).
// Thread-safe so both the GUI thread (synchronous pointer/click/box updates)
// and the render worker thread (per-World re-picks) can publish cleanly.
class HostPickChannel {
public:
    ~HostPickChannel() { close(); }

    void close() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (words_) {
            HostPickPublish inactive{};
            publishLocked(inactive);
            file_.unmap(reinterpret_cast<uchar*>(words_));
            words_ = nullptr;
        }
        file_.close();
        heartbeat_ = 0;
        lastFeedbackSeq_ = 0;
        feedbackClock_.invalidate();
    }

    bool create(const QString& path) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (words_) {
            file_.unmap(reinterpret_cast<uchar*>(words_));
            words_ = nullptr;
        }
        file_.close();
        file_.setFileName(path);
        if (!file_.open(QIODevice::ReadWrite | QIODevice::Truncate)) return false;
        std::array<std::uint32_t, MNM_HOST_PICK_WORDS> initial{};
        initial[0] = MNM_HOST_PICK_MAGIC0;
        initial[1] = MNM_HOST_PICK_MAGIC1;
        initial[2] = MNM_HOST_PICK_VERSION;
        initial[3] = MNM_HOST_PICK_BYTES;
        initial[MNM_HPK_ACTOR_SLOT] = MNM_HOST_PICK_NONE_SLOT;
        initial[MNM_HPK_ARTIFACT_SLOT] = MNM_HOST_PICK_NONE_SLOT;
        if (file_.write(reinterpret_cast<const char*>(initial.data()), MNM_HOST_PICK_BYTES) !=
                qint64(MNM_HOST_PICK_BYTES) ||
            !file_.flush()) {
            file_.close();
            return false;
        }
        words_ = reinterpret_cast<std::uint32_t*>(file_.map(0, MNM_HOST_PICK_BYTES));
        if (!words_) {
            file_.close();
            return false;
        }
        heartbeat_ = 0;
        lastFeedbackSeq_ = 0;
        feedbackClock_.invalidate();
        return true;
    }

    bool isOpen() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return words_ != nullptr;
    }

    void publish(const HostPickPublish& state) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!words_) return;
        publishLocked(state);
    }

    std::optional<HostPickFeedback> readFeedback() const {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!words_ || !mnm_host_pick_header(words_)) return std::nullopt;
        const auto seq = __atomic_load_n(words_ + MNM_HPK_ENGINE_SEQ, __ATOMIC_ACQUIRE);
        if (!seq || (seq & 1u)) return std::nullopt;
        std::uint32_t row[15];
        for (unsigned i = 0; i < 15u; ++i)
            row[i] = __atomic_load_n(words_ + MNM_HPK_APPLIED_WORLDS + i, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (seq != __atomic_load_n(words_ + MNM_HPK_ENGINE_SEQ, __ATOMIC_ACQUIRE))
            return std::nullopt;
        for (unsigned i = MNM_HPK_ENGINE_RES_FIRST - MNM_HPK_APPLIED_WORLDS; i < 15u; ++i)
            if (row[i] != 0u) return std::nullopt;

        if (seq != lastFeedbackSeq_) {
            lastFeedbackSeq_ = seq;
            feedbackClock_.restart();
        }
        const int left = int(std::int32_t(row[6]));
        const int top = int(std::int32_t(row[7]));
        const int right = int(std::int32_t(row[8]));
        const int bottom = int(std::int32_t(row[9]));
        QRect vp;
        if (right > left && bottom > top && right <= 4096 && bottom <= 4096 && left >= 0 && top >= 0) {
            vp = QRect(left, top, right - left, bottom - top);
        }
        HostPickFeedback fb;
        fb.sequence = seq;
        fb.appliedWorlds = row[0];
        fb.syncClicks = row[1];
        fb.boxCommitAck = row[2];
        fb.boxCommitSelected = row[3];
        fb.resolvedHoverKind = row[4];
        fb.inputMode = row[5];
        fb.rimMaintWorlds = row[10];
        fb.rimMaintCells = row[11];
        fb.directMaintWorlds = row[12];
        fb.pe32Viewport = vp;
        fb.fresh = feedbackClock_.isValid() && feedbackClock_.elapsed() <= 1500;
        return fb;
    }

private:
    void publishLocked(const HostPickPublish& state) {
        std::uint32_t payload[43]{};
        payload[MNM_HPK_ACTIVE - MNM_HPK_ACTIVE] = state.active ? 1u : 0u;
        payload[MNM_HPK_HEARTBEAT - MNM_HPK_ACTIVE] = ++heartbeat_;
        payload[MNM_HPK_FLAGS - MNM_HPK_ACTIVE] = state.flags & MNM_HOST_PICK_ALL_FLAGS;
        payload[MNM_HPK_MAP_GENERATION - MNM_HPK_ACTIVE] = state.mapGeneration;
        payload[MNM_HPK_WORLD_LO - MNM_HPK_ACTIVE] = std::uint32_t(state.worldGeneration & 0xffffffffu);
        payload[MNM_HPK_WORLD_HI - MNM_HPK_ACTIVE] = std::uint32_t(state.worldGeneration >> 32);
        payload[MNM_HPK_CURSOR_X - MNM_HPK_ACTIVE] = std::uint32_t(state.cursorX);
        payload[MNM_HPK_CURSOR_Y - MNM_HPK_ACTIVE] = std::uint32_t(state.cursorY);
        payload[MNM_HPK_VIEWPORT_W - MNM_HPK_ACTIVE] = std::uint32_t(state.viewportW);
        payload[MNM_HPK_VIEWPORT_H - MNM_HPK_ACTIVE] = std::uint32_t(state.viewportH);
        payload[MNM_HPK_GROUND_X - MNM_HPK_ACTIVE] = std::uint32_t(state.groundX);
        payload[MNM_HPK_GROUND_Y - MNM_HPK_ACTIVE] = std::uint32_t(state.groundY);
        payload[MNM_HPK_GROUND_Z - MNM_HPK_ACTIVE] = std::uint32_t(state.groundZ);
        payload[MNM_HPK_GROUND_DEPTH - MNM_HPK_ACTIVE] = std::uint32_t(state.groundDepth);
        payload[MNM_HPK_ACTOR_DEPTH - MNM_HPK_ACTIVE] = std::uint32_t(state.actorDepth);
        payload[MNM_HPK_ARTIFACT_DEPTH - MNM_HPK_ACTIVE] = std::uint32_t(state.artifactDepth);
        payload[MNM_HPK_ACTOR_SLOT - MNM_HPK_ACTIVE] = state.actorSlot;
        payload[MNM_HPK_ARTIFACT_SLOT - MNM_HPK_ACTIVE] = state.artifactSlot;
        payload[MNM_HPK_HOVER_KIND - MNM_HPK_ACTIVE] = state.hoverKind <= 3u ? state.hoverKind : 0u;
        payload[MNM_HPK_BOX_COMMIT_SEQ - MNM_HPK_ACTIVE] = state.boxCommitSeq;
        payload[MNM_HPK_BOX_LEFT - MNM_HPK_ACTIVE] = std::uint32_t(state.boxLeft);
        payload[MNM_HPK_BOX_TOP - MNM_HPK_ACTIVE] = std::uint32_t(state.boxTop);
        payload[MNM_HPK_BOX_RIGHT - MNM_HPK_ACTIVE] = std::uint32_t(state.boxRight);
        payload[MNM_HPK_BOX_BOTTOM - MNM_HPK_ACTIVE] = std::uint32_t(state.boxBottom);
        for (unsigned i = 0; i < MNM_HOST_PICK_MASK_WORDS; ++i)
            payload[MNM_HPK_BOX_MASK_FIRST - MNM_HPK_ACTIVE + i] = state.boxActorMask[i];
        payload[MNM_HPK_NON_WATER_COUNT - MNM_HPK_ACTIVE] = state.nonWaterCount;

        const auto seq = __atomic_load_n(words_ + MNM_HPK_HOST_SEQ, __ATOMIC_RELAXED);
        __atomic_store_n(words_ + MNM_HPK_HOST_SEQ, seq + 1u, __ATOMIC_SEQ_CST);
        for (unsigned i = 0; i < 43u; ++i)
            __atomic_store_n(words_ + MNM_HPK_ACTIVE + i, payload[i], __ATOMIC_RELAXED);
        __atomic_store_n(words_ + MNM_HPK_HOST_SEQ, seq + 2u, __ATOMIC_RELEASE);
    }

    mutable std::mutex mutex_;
    QFile file_;
    std::uint32_t* words_ = nullptr;
    std::uint32_t heartbeat_ = 0;
    mutable std::uint32_t lastFeedbackSeq_ = 0;
    mutable QElapsedTimer feedbackClock_;
};
