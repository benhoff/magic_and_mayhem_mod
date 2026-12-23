#pragma once
#include "menu_sprites.hpp"
#include <QPoint>
#include <QRect>
#include <array>
namespace mnm::ui {
struct RealmRegionVisual {
    QImage mask,border;QRect maskRect,borderRect;
    QPoint flagAnchor;
    std::array<QPoint,4> wizardSlots{};
    QVector<QVector<QPoint>> paths;
    QVector<int> pathTargetArtworks;
    bool contains(const QPoint& point) const;
};
struct RealmFlagFrame {MenuSpriteFrame sprite;QPoint displacement;int ticks=1;int spriteIndex=-1;};
struct RealmFlagAnimation {QVector<RealmFlagFrame> frames;bool loop=false;int duration=0;};
struct RealmViewerVisuals {
    std::array<QVector<RealmRegionVisual>,3> regions;
    QVector<RealmFlagAnimation> animations;
};
// Bounded owned PCX shapes/colour-keyed borders, FP paths and ANI display clips.
// Throws on incomplete or unsupported visual inputs. No campaign semantics.
RealmViewerVisuals loadRealmViewerVisuals(const QString& root,const MenuSpriteSheet& flags);
const MenuSpriteFrame& realmFlagFrame(const RealmFlagAnimation&,quint64 tick);
const RealmFlagFrame& realmAnimationFrame(const RealmFlagAnimation&,quint64 tick);
// Shortest road trail between two 1-based artwork ordinals using owned FP paths.
QVector<QPoint> findRealmTravelPath(const QVector<RealmRegionVisual>& regions,int fromArtwork,int toArtwork);
}
