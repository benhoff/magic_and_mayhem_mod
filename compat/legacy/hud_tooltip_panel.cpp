#include "hud_tooltip_panel.hpp"

#include <algorithm>
#include <array>
#include <stdexcept>

namespace mnm::legacy {

render::Image composeHudTooltipPanel(const std::vector<std::uint8_t>& atlas,
                                    unsigned width, unsigned height) {
    constexpr int tile = 8;
    if (width < 9 || height < 9 || width > MNM_HUD_TOOLTIP_WIDTH_MAX ||
        height > MNM_HUD_TOOLTIP_HEIGHT_MAX || atlas.size() != MNM_HUD_TOOLTIP_ATLAS_BYTES)
        throw std::invalid_argument("Unsupported tooltip panel extent");

    assets::SpriteLimits limits;
    limits.inputBytes = MNM_HUD_TOOLTIP_ATLAS_BYTES;
    limits.frames = 9;
    limits.width = limits.height = tile;
    limits.pixels = limits.frames * tile * tile;
    auto decoded = assets::decodeSprite(atlas, limits);
    const auto *sprite = std::get_if<assets::Sprite>(&decoded);
    if (!sprite || sprite->version != 4 || sprite->headerFlags ||
        sprite->storage != assets::SpriteStorage::rgb565 || sprite->frames.size() != 9)
        throw std::invalid_argument("Unsupported tooltip atlas");

    constexpr std::array<std::array<int, 2>, 9> origins{{
        {0, 0}, {7, 0}, {0, 7}, {7, 7}, {0, 0},
        {7, 0}, {0, 7}, {0, 0}, {0, 0},
    }};
    for (std::size_t i = 0; i < origins.size(); ++i) {
        const auto& frame = sprite->frames[i];
        if (frame.width != tile || frame.height != tile ||
            frame.originX != origins[i][0] || frame.originY != origins[i][1])
            throw std::invalid_argument("Unsupported tooltip frame geometry");
    }
    const auto& center = sprite->frames[8];
    if (std::find(center.opaqueMask.begin(), center.opaqueMask.end(), 0) != center.opaqueMask.end())
        throw std::invalid_argument("Transparent tooltip background");

    const int right = int(width), bottom = int(height);
    const render::Rect bounds{0, 0, right, bottom};
    constexpr std::uint32_t panel = 1;
    constexpr int directWords = 8;
    const std::array<std::uint16_t, 256> unusedPalette{};
    render::CanvasSequence canvas;
    canvas.create(panel, right, bottom);
    const auto paint = [&](unsigned frame, int x, int y) {
        canvas.raster(panel, sprite->frames[frame], x, y, bounds, 0, directWords, unusedPalette);
    };

    for (int y = 0; y < bottom; y += tile)
        for (int x = 0; x < right; x += tile)
            paint(8, x, y);
    for (int x = tile; x < right; x += tile)
        paint(4, x, 0);
    for (int x = tile; x < right; x += tile)
        paint(6, x, bottom - 1);
    for (int y = tile; y < bottom; y += tile)
        paint(7, 0, y);
    for (int y = tile; y < bottom; y += tile)
        paint(5, right - 1, y);
    paint(0, 0, 0);
    paint(1, right - 1, 0);
    paint(2, 0, bottom - 1);
    paint(3, right - 1, bottom - 1);
    return canvas.read(panel);
}

}
