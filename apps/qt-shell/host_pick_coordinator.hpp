#pragma once
#include "host_pick_channel.hpp"
#include <QJsonObject>
#include <QPoint>
#include <QRect>
#include <QSize>
#include <memory>
#include <mutex>
#include <optional>

namespace mnm::scene {
struct LiveSceneHostPickOverride;
struct ScenePickSnapshot;
} // namespace mnm::scene

struct HostPickDispatch {
    bool decoupled = false;
    bool insideWorld = false;
    bool allowBoxSelect = false;
    QPoint pe32SafePoint;
    std::uint32_t hoverKind = 0;
    std::uint32_t actorSlot = MNM_HOST_PICK_NONE_SLOT;
    std::uint32_t artifactSlot = MNM_HOST_PICK_NONE_SLOT;
};

// Thread-safe coordinator shared between the render worker (publishes immutable
// ScenePickSnapshots on every World frame) and the GUI thread (evaluates picks
// synchronously on mouse move/click/box-select and writes host_pick_v1 before
// forwarding canonical World clicks). Keeps SceneSession types behind
// mnm-resident-live-scene.
class HostPickCoordinator {
public:
    HostPickCoordinator();
    ~HostPickCoordinator();

    bool open(const QString& channelPath);
    void close();
    bool active() const;

    // Called by render worker before SceneSession::drawScene to apply immediate
    // host-picked hover & native box-select highlights without 1-frame lag.
    mnm::scene::LiveSceneHostPickOverride currentOverride() const;

    // Called by render worker right after SceneSession produces a new frame.
    void updateSnapshot(std::shared_ptr<const mnm::scene::ScenePickSnapshot> snapshot);

    // Called synchronously by GUI thread on mouse move / click.
    HostPickDispatch updatePointer(QPoint nativePos, QSize nativeSize, bool hudCaptured);

    // Called synchronously by GUI thread during native box-select drag & release.
    void updateBoxSelect(std::optional<QRect> nativeBox, bool commit, bool additive);

    void heartbeat(bool alive);
    QJsonObject report() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
