#pragma once
#include "../../assets/text.hpp"
#include "../../assets/ui_config_catalog.hpp"
#include "../gameplay-hud/hud_snapshot.hpp"
#include <QCursor>
#include <QHash>
#include <QImage>
#include <QString>
#include <QVector>
#include <cstdint>
#include <optional>
#include <vector>

// Read-only loader for authentic installed Magic & Mayhem HUD artwork, cursors, and UI CFG text:
// - Full UiConfigBundle (CFG/QuickBattleSetup.cfg, CFG/cursors.cfg, CFG/doors.cfg,
//   CFG/speechbox.cfg, CFG/battletooltip.cfg, CFG/messages.cfg, CFG/battle defeat messages.cfg,
//   CFG/interface screens text.cfg, CFG/common dialog text.cfg, CFG/wizardface.cfg,
//   CFG/Spell Summaries.cfg, CFG/mitt.cfg)
// - Bitmaps/cursors.bmp    (400x280 40x40 animated cursor sheet guided by CFG/cursors.cfg)
// - Sprites/SplIcons.spr   (exact RGB565 spell & item icons indexed by bar iconFrame)
// - Sprites/spotIcons.spr  (36x36 creature portraits indexed by creature type 0..23)
// - Interface/CharacterScreen/800x600/WizardFace0..2.JPG (wizard portraits)
// Never touches PE32 memory or modifies game files.
class LiveHudAssets {
public:
    bool load(const QString& gameRoot, QString* error = nullptr);
    void clear();
    bool loaded() const { return loaded_; }

    bool hasUiConfigBundle() const { return uiConfigBundle_.has_value(); }
    const mnm::assets::UiConfigBundle* uiConfigBundle() const {
        return uiConfigBundle_ ? &*uiConfigBundle_ : nullptr;
    }

    QString tooltipName(std::uint32_t tooltipId) const;
    QString spellSummary(std::uint32_t spellId) const;
    QString messageText(std::uint32_t messageId) const;
    QString battleDefeatMessage(std::uint32_t defeatId, const QString& wizardName = {}) const;
    QString interfaceText(std::uint32_t stringId) const;
    QString commonDialogText(std::uint32_t stringId) const;
    QString wizardFaceLabel(std::uint32_t stringId) const;
    QString magicItemName(std::uint32_t itemId) const;

    const mnm::assets::CursorConfigCatalog* cursorCatalog() const {
        return cursorCatalog_ ? &*cursorCatalog_ : nullptr;
    }
    std::vector<QCursor> cursorFrames(std::uint32_t cursorId) const;
    int cursorDelayTicks(std::uint32_t cursorId) const;
    int animatedCursorCount() const { return int(cursorFrames_.size()); }

    QImage icon(std::uint32_t iconFrame) const;
    QImage creaturePortrait(std::uint32_t creatureType, std::uint32_t owner = 0u) const;
    QImage wizardPortrait(std::uint32_t owner = 0u) const;

    // Exact Chaos.exe 0x004db080 (ScrollViewer::OpenScroll) assets:
    // Text/scrolls.txt entries + Bitmaps/Scroll.BMP (520x364 parchment backdrop).
    bool hasScrollText() const { return scrollText_.has_value(); }
    std::size_t scrollCount() const { return scrollText_ ? scrollText_->entries.size() : 0u; }
    mnm::assets::Pe32ResolvedScroll resolveScroll(std::uint32_t scrollId) const;
    QImage scrollBackdrop() const { return scrollBackdrop_; }

    int iconCount() const { return int(icons_.size()); }
    int tooltipCount() const { return int(tooltips_.size()); }
    int portraitCount() const { return int(creaturePortraits_.size() + wizardPortraits_.size()); }

    static mnm::hud::SpellAlignment spellAlignment(std::uint32_t spellId);

private:
    bool loaded_ = false;
    std::optional<mnm::assets::UiConfigBundle> uiConfigBundle_;
    std::optional<mnm::assets::CursorConfigCatalog> cursorCatalog_;
    QHash<std::uint32_t, QString> tooltips_;
    QHash<std::uint32_t, QString> summaries_;
    QHash<std::uint32_t, QString> messages_;
    mnm::assets::CfgStringTable defeatMessages_;
    QHash<std::uint32_t, QString> interfaceStrings_;
    QHash<std::uint32_t, QString> commonDialogStrings_;
    QHash<std::uint32_t, QString> wizardFaceStrings_;
    QHash<std::uint32_t, QString> magicItemNames_;
    QHash<std::uint32_t, std::vector<QCursor>> cursorFrames_;
    QHash<std::uint32_t, int> cursorDelays_;
    QVector<QImage> icons_;
    QVector<QImage> creaturePortraits_;
    QVector<QImage> wizardPortraits_;
    std::optional<mnm::assets::ScrollText> scrollText_;
    QImage scrollBackdrop_;
};
