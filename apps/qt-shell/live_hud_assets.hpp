#pragma once
#include "../gameplay-hud/hud_snapshot.hpp"
#include <QHash>
#include <QImage>
#include <QString>
#include <QVector>
#include <cstdint>

// Read-only loader for authentic installed Magic & Mayhem HUD artwork and text:
// - CFG/battletooltip.cfg  (spell, item, and UI tooltip titles keyed by STR_NNN)
// - CFG/Spell Summaries.cfg (spell descriptions keyed by spell ID)
// - Sprites/SplIcons.spr   (exact RGB565 spell & item icons indexed by bar iconFrame)
// - Sprites/spotIcons.spr  (36x36 creature portraits indexed by creature type 0..23)
// - Interface/CharacterScreen/800x600/WizardFace0..2.JPG (wizard portraits)
// Never touches PE32 memory or modifies game files.
class LiveHudAssets {
public:
    bool load(const QString& gameRoot, QString* error = nullptr);
    void clear();
    bool loaded() const { return loaded_; }

    QString tooltipName(std::uint32_t tooltipId) const;
    QString spellSummary(std::uint32_t spellId) const;
    QImage icon(std::uint32_t iconFrame) const;
    QImage creaturePortrait(std::uint32_t creatureType, std::uint32_t owner = 0u) const;
    QImage wizardPortrait(std::uint32_t owner = 0u) const;

    int iconCount() const { return int(icons_.size()); }
    int tooltipCount() const { return int(tooltips_.size()); }
    int portraitCount() const { return int(creaturePortraits_.size() + wizardPortraits_.size()); }

    static mnm::hud::SpellAlignment spellAlignment(std::uint32_t spellId);

private:
    bool loaded_ = false;
    QHash<std::uint32_t, QString> tooltips_;
    QHash<std::uint32_t, QString> summaries_;
    QVector<QImage> icons_;
    QVector<QImage> creaturePortraits_;
    QVector<QImage> wizardPortraits_;
};
