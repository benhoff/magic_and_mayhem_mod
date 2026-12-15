#pragma once
#include "../gameplay-hud/hud_snapshot.hpp"
#include <QHash>
#include <QImage>
#include <QString>
#include <QVector>
#include <cstdint>

// Read-only installed asset provider for the live native gameplay HUD:
// - CFG/battletooltip.cfg  (exact spell & item names via STR_XX)
// - CFG/Spell Summaries.cfg (exact spell tooltip descriptions via STR_XX)
// - Sprites/SplIcons.spr   (exact RGB565 spell & item icons indexed by bar iconFrame)
// Never touches original/ directly and degrades gracefully when assets are absent.
class LiveHudAssets {
public:
    bool load(const QString& gameRoot, QString* error = nullptr);
    void clear();

    bool loaded() const { return loaded_; }
    QString tooltipName(std::uint32_t tooltipId) const;
    QString spellSummary(std::uint32_t spellId) const;
    QImage icon(std::uint32_t iconFrame) const;

    static mnm::hud::SpellAlignment spellAlignment(std::uint32_t spellId);

private:
    bool loaded_ = false;
    QHash<std::uint32_t, QString> tooltips_;
    QHash<std::uint32_t, QString> summaries_;
    QVector<QImage> icons_;
};
