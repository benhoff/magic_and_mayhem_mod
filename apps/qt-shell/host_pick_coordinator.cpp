#include "host_pick_coordinator.hpp"
#include "../scene-session/live_world_player.hpp"
#include <algorithm>

struct HostPickCoordinator::Impl {
    mutable std::mutex mutex;
    HostPickChannel channel;
    bool enabled = false;
    bool pointerValid = false;
    bool hudCaptured = false;
    bool boxAdditive = false;
    QPoint pointerPos;
    QSize viewportSize;
    std::optional<QRect> boxRect;
    struct PendingBoxCommit {
        std::uint32_t seq = 0;
        bool additive = false;
        std::array<std::uint32_t, MNM_HOST_PICK_MASK_WORDS> mask{};
    };
    std::optional<PendingBoxCommit> pendingBoxCommit;
    std::uint32_t boxCommitSeq = 0;
    std::uint64_t publishes = 0;
    mnm::scene::ScenePickResult lastPick;
    std::shared_ptr<const mnm::scene::ScenePickSnapshot> snapshot;

    HostPickDispatch evaluateAndPublishLocked(bool commitBox) {
        HostPickDispatch dispatch;
        dispatch.decoupled = true;

        const auto& vp = snapshot->viewport;
        const QRect worldRect(vp.left, vp.top, std::max(0, vp.right - vp.left),
                              std::max(0, vp.bottom - vp.top));
        const bool inWorld = !hudCaptured && worldRect.contains(pointerPos);
        dispatch.insideWorld = inWorld;

        const auto fb = channel.readFeedback();
        if (pendingBoxCommit && fb && fb->boxCommitAck >= pendingBoxCommit->seq) {
            pendingBoxCommit.reset();
        }
        QRect pe32Vp = (fb && !fb->pe32Viewport.isEmpty()) ? fb->pe32Viewport : worldRect;
        if (pe32Vp.isEmpty() && !viewportSize.isEmpty()) {
            pe32Vp = QRect(0, 0, viewportSize.width(), viewportSize.height());
        }
        dispatch.pe32SafePoint = !pe32Vp.isEmpty() ? pe32Vp.center() : pointerPos;
        const std::uint32_t inputMode = fb ? fb->inputMode : 0u;
        dispatch.allowBoxSelect = inWorld && inputMode <= 1u;

        std::optional<mnm::reconstruction::TerrainViewport> boxVp;
        if (boxRect) {
            const QRect norm = boxRect->normalized();
            boxVp = mnm::reconstruction::TerrainViewport{
                norm.left(), norm.top(), norm.right() + 1, norm.bottom() + 1};
        }

        const auto pick = (inWorld || boxVp)
            ? snapshot->pick(pointerPos.x(), pointerPos.y(), boxVp)
            : mnm::scene::ScenePickResult{};
        lastPick = pick;

        HostPickPublish pub{};
        pub.active = true;
        pub.mapGeneration = snapshot->mapGeneration;
        pub.worldGeneration = snapshot->worldGeneration;
        pub.cursorX = pointerPos.x();
        pub.cursorY = pointerPos.y();
        pub.viewportW = worldRect.width() > 0 ? worldRect.width() : viewportSize.width();
        pub.viewportH = worldRect.height() > 0 ? worldRect.height() : viewportSize.height();
        pub.nonWaterCount = snapshot->nonWaterCount;

        if (!pointerValid && !boxVp) {
            pub.flags = MNM_HOST_PICK_FLAG_WATER_COUNT;
        } else if (hudCaptured) {
            pub.flags = MNM_HOST_PICK_FLAG_VALID | MNM_HOST_PICK_FLAG_HUD_CAPTURED |
                        MNM_HOST_PICK_FLAG_WATER_COUNT;
        } else if (!inWorld && !boxVp) {
            pub.flags = MNM_HOST_PICK_FLAG_HUD_CAPTURED | MNM_HOST_PICK_FLAG_WATER_COUNT;
        } else {
            pub.flags = MNM_HOST_PICK_FLAG_VALID | MNM_HOST_PICK_FLAG_WATER_COUNT;
            if (pick.ground) {
                pub.flags |= MNM_HOST_PICK_FLAG_GROUND;
                pub.groundX = std::int32_t(pick.ground->column);
                pub.groundY = std::int32_t(pick.ground->row);
                pub.groundZ = std::int32_t(pick.ground->layer);
                pub.groundDepth = pick.groundDepth;
            }
            if (pick.actor) {
                pub.flags |= MNM_HOST_PICK_FLAG_ACTOR;
                pub.actorSlot = pick.actor->slot;
                pub.actorDepth = pick.actorDepth;
            }
            if (pick.artifactSlot) {
                pub.flags |= MNM_HOST_PICK_FLAG_ARTIFACT;
                pub.artifactSlot = *pick.artifactSlot;
                pub.artifactDepth = pick.artifactDepth;
            }
            pub.hoverKind = std::uint32_t(pick.hoverKind);
            if (boxVp) {
                pub.flags |= MNM_HOST_PICK_FLAG_BOX_SELECT;
                pub.boxLeft = boxVp->left;
                pub.boxTop = boxVp->top;
                pub.boxRight = boxVp->right;
                pub.boxBottom = boxVp->bottom;
                for (std::uint32_t slot : pick.boxSelectedActorSlots) {
                    if (slot < 256u) {
                        pub.boxActorMask[slot >> 5] |= (1u << (slot & 31u));
                    }
                }
                if (commitBox) {
                    pub.flags |= MNM_HOST_PICK_FLAG_BOX_COMMIT;
                    if (boxAdditive) pub.flags |= MNM_HOST_PICK_FLAG_BOX_ADDITIVE;
                    ++boxCommitSeq;
                    pendingBoxCommit = PendingBoxCommit{boxCommitSeq, boxAdditive, pub.boxActorMask};
                }
            } else if (pendingBoxCommit) {
                pub.flags |= MNM_HOST_PICK_FLAG_BOX_COMMIT;
                if (pendingBoxCommit->additive) pub.flags |= MNM_HOST_PICK_FLAG_BOX_ADDITIVE;
                pub.boxActorMask = pendingBoxCommit->mask;
            }
        }
        pub.boxCommitSeq = pendingBoxCommit ? pendingBoxCommit->seq : boxCommitSeq;
        channel.publish(pub);
        ++publishes;

        dispatch.hoverKind = pub.hoverKind;
        dispatch.actorSlot = pub.actorSlot;
        dispatch.artifactSlot = pub.artifactSlot;
        return dispatch;
    }
};

HostPickCoordinator::HostPickCoordinator() : impl_(std::make_unique<Impl>()) {}
HostPickCoordinator::~HostPickCoordinator() { close(); }

bool HostPickCoordinator::open(const QString& channelPath) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->enabled = impl_->channel.create(channelPath);
    return impl_->enabled;
}

void HostPickCoordinator::close() {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->enabled = false;
    impl_->snapshot.reset();
    impl_->boxRect.reset();
    impl_->pendingBoxCommit.reset();
    impl_->channel.close();
}

bool HostPickCoordinator::active() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->enabled && impl_->channel.isOpen() && impl_->snapshot != nullptr;
}

mnm::scene::LiveSceneHostPickOverride HostPickCoordinator::currentOverride() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    mnm::scene::LiveSceneHostPickOverride out;
    if (!impl_->enabled || !impl_->channel.isOpen() || impl_->hudCaptured) return out;
    out.active = impl_->pointerValid || impl_->boxRect.has_value();
    if (impl_->boxRect) {
        const QRect norm = impl_->boxRect->normalized();
        out.boxSelectRect = mnm::reconstruction::TerrainViewport{
            norm.left(), norm.top(), norm.right() + 1, norm.bottom() + 1};
    } else if (impl_->lastPick.hoverKind == mnm::reconstruction::WorldHitClass::actor && impl_->lastPick.actor) {
        out.hoverActorSlot = impl_->lastPick.actor->slot;
    } else if (impl_->lastPick.hoverKind == mnm::reconstruction::WorldHitClass::artifact && impl_->lastPick.artifactSlot) {
        out.hoverArtifactSlot = *impl_->lastPick.artifactSlot;
    }
    return out;
}

void HostPickCoordinator::updateSnapshot(std::shared_ptr<const mnm::scene::ScenePickSnapshot> snapshot) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->snapshot = std::move(snapshot);
    if (!impl_->enabled || !impl_->channel.isOpen() || !impl_->snapshot) return;
    impl_->evaluateAndPublishLocked(/*commitBox=*/false);
}

HostPickDispatch HostPickCoordinator::updatePointer(QPoint nativePos, QSize nativeSize, bool hudCaptured) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->pointerPos = nativePos;
    impl_->viewportSize = nativeSize;
    impl_->hudCaptured = hudCaptured;
    impl_->pointerValid = true;
    if (!impl_->enabled || !impl_->channel.isOpen() || !impl_->snapshot) return {};
    return impl_->evaluateAndPublishLocked(/*commitBox=*/false);
}

void HostPickCoordinator::updateBoxSelect(std::optional<QRect> nativeBox, bool commit, bool additive) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->boxRect = nativeBox;
    impl_->boxAdditive = additive;
    if (!impl_->enabled || !impl_->channel.isOpen() || !impl_->snapshot) {
        if (commit) impl_->boxRect.reset();
        return;
    }
    impl_->evaluateAndPublishLocked(commit);
    if (commit) impl_->boxRect.reset();
}

void HostPickCoordinator::heartbeat(bool alive) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (!impl_->enabled || !impl_->channel.isOpen()) return;
    if (!alive) {
        HostPickPublish off{};
        impl_->channel.publish(off);
        return;
    }
    if (impl_->snapshot) impl_->evaluateAndPublishLocked(/*commitBox=*/false);
}

QJsonObject HostPickCoordinator::report() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    QJsonObject out{
        {"enabled", impl_->enabled},
        {"publishes", QString::number(impl_->publishes)},
        {"box_commits", QString::number(impl_->boxCommitSeq)},
    };
    if (const auto fb = impl_->channel.readFeedback()) {
        out.insert("applied_worlds", QString::number(fb->appliedWorlds));
        out.insert("sync_clicks", QString::number(fb->syncClicks));
        out.insert("box_commit_ack", QString::number(fb->boxCommitAck));
        out.insert("box_commit_selected", QString::number(fb->boxCommitSelected));
        out.insert("resolved_hover_kind", int(fb->resolvedHoverKind));
        out.insert("input_mode", int(fb->inputMode));
        out.insert("rim_maint_worlds", QString::number(fb->rimMaintWorlds));
        out.insert("rim_maint_cells", QString::number(fb->rimMaintCells));
        out.insert("direct_maint_worlds", QString::number(fb->directMaintWorlds));
    }
    return out;
}
