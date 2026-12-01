#include "canvas_producers.hpp"
#include "hud_tooltip_panel.hpp"
#include "../../protocols/include/mnm/canvas_producers_v1.h"
#include "../../protocols/include/mnm/hud_composition_v11.h"
#include "../../reconstruction/rendering/fade_span.hpp"
#include "../../reconstruction/rendering/raster_pixels.h"

#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <thread>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
using mnm::legacy::CanvasProducer;
using mnm::legacy::CanvasProducerReplay;
constexpr auto width = MNM_CONTROL_LIMIT_WIDTH;
constexpr auto height = MNM_CONTROL_LIMIT_HEIGHT;

std::uint32_t word(const std::uint8_t *p) {
    return std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 |
           std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24;
}

void putWord(std::uint8_t *out, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i)
        out[i] = std::uint8_t(value >> (8 * i));
}

void composePortrait(std::uint8_t *shared) {
    const auto *meta = shared + MNM_PORTRAIT_META_AT;
    const auto left = word(meta), top = word(meta + 4);
    const auto right = word(meta + 8), bottom = word(meta + 12);
    if (left >= right || top >= bottom || right > 2048 || bottom > 2048)
        throw std::invalid_argument("Invalid portrait clip");
    const auto *encoded = shared + MNM_PORTRAIT_FRAMES_AT;
    mnm::legacy::CanvasFrameCache frames;
    std::map<std::uint32_t, std::uint16_t> writes;
    for (unsigned i = 0; i < MNM_PORTRAIT_FRAMES; ++i, encoded += MNM_PORTRAIT_RECORD_BYTES) {
        const auto size = word(encoded), x = word(encoded+4), y = word(encoded+8);
        if (size < 40 || size > MNM_CONTROL_LIMIT_FRAME_BYTES || x > 4096 || y > 4096 ||
            word(encoded+12) || word(encoded+16) != size || word(encoded+16+28))
            throw std::invalid_argument("Invalid portrait frame");
        CanvasProducer entry{};
        entry.fields[19] = size;
        entry.payload.assign(encoded+16, encoded+16+size);
        const auto frame = frames.frame(entry, false);
        if (frame->width != MNM_PORTRAIT_TILE || frame->height != MNM_PORTRAIT_TILE ||
            frame->originX != int(8*(i&1)) || frame->originY != int(8*(i>>1)))
            throw std::invalid_argument("Unsupported portrait frame geometry");
        const auto& pixels = std::get<std::vector<std::uint16_t>>(frame->pixels);
        for (unsigned row = 0; row < frame->height; ++row)
            for (unsigned col = 0; col < frame->width; ++col) {
                const int px = int(x) - frame->originX + int(col);
                const int py = int(y) - frame->originY + int(row);
                const auto at = row * frame->width + col;
                if (px >= int(left) && px < int(right) && py >= int(top) &&
                    py < int(bottom) && frame->opaqueMask[at])
                    writes[(std::uint32_t(py)<<16) | std::uint32_t(px)] = pixels[at];
            }
    }
    auto *out = shared + MNM_PORTRAIT_REPLY_AT;
    putWord(out, writes.size());
    out += 4;
    for (const auto& [position,pixel] : writes) {
        putWord(out, position);
        putWord(out+4, pixel);
        out += 8;
    }
}

void composeCombatHud(std::uint8_t *shared, unsigned command) {
    const auto *meta = shared + MNM_COMBAT_META_AT;
    const auto left = word(meta), top = word(meta + 4);
    const auto right = word(meta + 8), bottom = word(meta + 12);
    if (left >= right || top >= bottom || right > 2048 || bottom > 2048 ||
        right - left > MNM_COMBAT_EDGE_MAX || bottom - top > MNM_COMBAT_EDGE_MAX)
        throw std::invalid_argument("Invalid combat HUD clip");
    const auto stride = right - left;
    const auto size = stride * (bottom - top);
    std::vector<std::uint8_t> mask(size), pixels(size * 2);
    unsigned covered = 0;
    const auto store = [&](unsigned x, unsigned y, std::uint16_t value) {
        const auto at = y * stride + x;
        covered += mask[at] == 0;
        mask[at] = 1;
        pixels[2 * at] = std::uint8_t(value);
        pixels[2 * at + 1] = std::uint8_t(value >> 8);
    };
    const auto *source = shared + MNM_COMBAT_SOURCE_AT;
    const auto count = word(meta + 4 * MNM_COMBAT_COUNT);
    if (command == MNM_HUD_PORTRAIT_HEALTH) {
        const auto mode = word(meta + 4 * MNM_COMBAT_MODE);
        const auto keyLow = word(meta + 4 * MNM_COMBAT_KEY_LOW);
        const auto keyHigh = word(meta + 4 * MNM_COMBAT_KEY_HIGH);
        if (stride != MNM_HEALTH_WIDTH || bottom - top != MNM_HEALTH_WIDTH ||
            count > MNM_HEALTH_WIDTH || mode > MNM_HEALTH_LOSS || keyLow > keyHigh || keyHigh > 65535)
            throw std::invalid_argument("Invalid combat HUD health rail");
        const auto start = mode == MNM_HEALTH_GAIN ? count : 0;
        const auto end = mode == MNM_HEALTH_LOSS ? count : MNM_HEALTH_WIDTH;
        for (auto y = start; y < end; ++y) {
            const auto *row = source + 2 * (y * MNM_HEALTH_SOURCE_WIDTH + (y < count ? 81 : 0));
            for (unsigned x = 0; x < MNM_HEALTH_WIDTH; ++x) {
                const auto value = std::uint16_t(row[2 * x] | row[2 * x + 1] << 8);
                if (value < keyLow || value > keyHigh)
                    store(x, y, value);
            }
        }
    } else {
        const auto extraCount = word(shared + MNM_COMBAT_EXTRA_AT);
        const bool mana = command == MNM_HUD_PORTRAIT_MANA;
        if (mana ? (count || !extraCount || extraCount > MNM_COMBAT_MANA_MAX) :
                   (!count || count > MNM_COMBAT_MAX_FRAMES || extraCount > MNM_COMBAT_BADGE_MAX))
            throw std::invalid_argument("Invalid combat HUD layer count");
        mnm::legacy::CanvasFrameCache frames;
        const auto signedWord = [](std::uint32_t value) {
            return std::int64_t(value) - (value > 0x7fffffffu ? 0x100000000LL : 0);
        };
        const auto paint = [&](const std::uint8_t *record, unsigned limit, bool extra) {
            const auto length = word(record);
            const auto x = signedWord(word(record + 4)), y = signedWord(word(record + 8));
            const auto format = word(record + 12);
            const auto *data = record + 16;
            const auto maxFormat = extra
                ? (mana ? MNM_COMBAT_MANA_BANDS : 0u)
                : static_cast<std::uint32_t>(MNM_COMBAT_FRAME_GRAYSCALE);
            if (length < 48 || length > limit || format > maxFormat ||
                word(data) != length || word(data + 28) ||
                x < -4096 || x > 4096 || y < -4096 || y > 4096)
                throw std::invalid_argument("Invalid combat HUD frame");
            CanvasProducer request{};
            request.fields[19] = length;
            request.payload.assign(data, data + length);
            const bool indexed = mana && format;
            const auto frame = frames.frame(request, indexed);
            const auto *words = std::get_if<std::vector<std::uint16_t>>(&frame->pixels);
            const auto *indices = std::get_if<std::vector<std::uint8_t>>(&frame->pixels);
            const auto *palette = indexed ? shared + MNM_COMBAT_MANA_PALETTES_AT +
                                             (format - 1) * MNM_COMBAT_MANA_PALETTE_BYTES : nullptr;
            const auto originX = x - frame->originX;
            const auto originY = y - frame->originY;
            // The original horizontally clipped grayscale path copies raw colour.
            const bool gray = !extra && format == MNM_COMBAT_FRAME_GRAYSCALE &&
                              originX >= left && originX + frame->width <= right;
            for (unsigned row = 0; row < frame->height; ++row)
                for (unsigned col = 0; col < frame->width; ++col) {
                    const auto px = originX + col;
                    const auto py = originY + row;
                    const auto at = row * frame->width + col;
                    if (px >= left && px < right && py >= top && py < bottom && frame->opaqueMask[at]) {
                        const auto index = indexed ? 2 * (*indices)[at] : 0;
                        const auto value = indexed ? std::uint16_t(palette[index] | palette[index + 1] << 8) : (*words)[at];
                        store(unsigned(px - left), unsigned(py - top), gray ? mnm_raster_gray_word(value, 0) : value);
                    }
                }
        };
        for (unsigned i = 0; i < count; ++i, source += MNM_COMBAT_FRAME_RECORD)
            paint(source, MNM_COMBAT_FRAME_BYTES, false);
        const auto *extra = shared + MNM_COMBAT_EXTRA_FRAMES_AT;
        for (unsigned i = 0; i < extraCount; ++i, extra += MNM_COMBAT_EXTRA_FRAME_RECORD)
            paint(extra, MNM_COMBAT_EXTRA_FRAME_BYTES, true);
    }
    auto *reply = shared + MNM_COMBAT_REPLY_AT;
    putWord(reply, covered);
    std::memcpy(reply + 4, mask.data(), mask.size());
    std::memcpy(reply + 4 + MNM_COMBAT_WORDS, pixels.data(), pixels.size());
}

CanvasProducer operation(unsigned kind) {
    CanvasProducer op{};
    op.fields[2] = kind;
    op.fields[3] = 1;
    op.fields[5] = width;
    op.fields[6] = height;
    return op;
}

mnm::render::Image composeTooltip(const std::uint8_t *shared, unsigned w, unsigned h, bool text) {
    const auto *atlas = shared + MNM_HUD_TOOLTIP_ATLAS_AT;
    auto panel = mnm::legacy::composeHudTooltipPanel({atlas, atlas + MNM_HUD_TOOLTIP_ATLAS_BYTES}, w, h);
    if (!text)
        return panel;
    const auto count = word(shared + MNM_HUD_TEXT_META_AT + MNM_HUD_TEXT_COUNT * 4);
    if (!count || count > MNM_HUD_TEXT_GLYPHS)
        throw std::invalid_argument("Invalid tooltip glyph count");

    mnm::render::CanvasSequence canvas;
    canvas.create(1, int(w), int(h));
    canvas.update(1, 0, 0, panel);
    mnm::legacy::CanvasFrameCache frames;
    const auto *at = shared + MNM_HUD_TEXT_GLYPHS_AT;
    for (unsigned i = 0; i < count; ++i, at += MNM_CONTROL_LIMIT_RECORD_BYTES) {
        const auto size = word(at + 19 * 4);
        if (size < 40 || size > MNM_CONTROL_LIMIT_FRAME_BYTES || word(at+96) != size ||
            word(at+96+28) || word(at+40) || word(at+44) || word(at+48) != w || word(at+52) != h)
            throw std::invalid_argument("Invalid tooltip glyph frame or clip");
        const auto x = std::int64_t(word(at+32)) - (word(at+32)>0x7fffffffu ? 0x100000000LL : 0);
        const auto y = std::int64_t(word(at+36)) - (word(at+36)>0x7fffffffu ? 0x100000000LL : 0);
        if (x < -4096 || x > 4096 || y < -4096 || y > 4096)
            throw std::invalid_argument("Invalid tooltip glyph position");
        const auto *table = at + 96 + size;
        if (word(table) || word(table+4)!=0xf800 || word(table+8)!=0x07e0 || word(table+12)!=31)
            throw std::invalid_argument("Invalid tooltip glyph format");
        std::array<float,64> coverage;
        for (unsigned j = 0; j < coverage.size(); ++j) {
            const auto bits = word(table + 16 + j * 4);
            std::memcpy(&coverage[j], &bits, sizeof bits);
        }
        CanvasProducer glyph{};
        glyph.fields[19] = size;
        glyph.payload.assign(at+96, at+96+size);
        canvas.glyph(1, *frames.frame(glyph, true), int(x), int(y),
                     {0, 0, int(w), int(h)}, {0, 0, 0}, coverage);
    }
    return canvas.read(1);
}

mnm::render::Image compose(const std::uint8_t *request, unsigned count,
                           const std::vector<std::uint8_t> &bitmap) {
    if (!count || count > MNM_CONTROL_LIMIT_GLYPHS)
        throw std::invalid_argument("Invalid Control Limit glyph count");
    CanvasProducerReplay replay([&](const std::string &) { return bitmap; });
    replay.apply(operation(MNM_PRODUCER_CREATE));
    auto fill = operation(MNM_PRODUCER_FILL);
    fill.fields[12] = width;
    fill.fields[13] = height;
    fill.fields[14] = 31;
    replay.apply(fill);
    auto art = operation(MNM_PRODUCER_BMP);
    art.payload = {0};
    replay.apply(art);

    for (unsigned i = 0; i < count; ++i, request += MNM_CONTROL_LIMIT_RECORD_BYTES) {
        auto glyph = operation(MNM_PRODUCER_FONT);
        auto &r = glyph.fields;
        const auto size = word(request + 19 * 4);
        if (size < 40 || size > MNM_CONTROL_LIMIT_FRAME_BYTES ||
            word(request + 96) != size || word(request + 96 + 28) != 0)
            throw std::invalid_argument("Invalid Control Limit glyph size");
        for (unsigned field = 8; field <= 17; ++field)
            r[field] = word(request + field * 4);
        if (r[10] != 0 || r[11] != 0 || r[12] != width || r[13] != height ||
            r[15] > 31 || r[16] > 63 || r[17] > 31)
            throw std::invalid_argument("Invalid Control Limit glyph clip or tint");
        r[19] = size;
        r[20] = 272;
        glyph.payload.assign(request + 96, request + 96 + size + 272);
        replay.apply(glyph);
    }
    return replay.read(1);
}

mnm::render::Image composeChatConsole(const std::uint8_t *shared) {
    const auto *edge = shared + MNM_CARD_EDGE_AT;
    const auto background = word(edge + 4 * MNM_CARD_BACKGROUND);
    const auto advance = word(edge + 4 * MNM_CARD_CURSOR_ADVANCE);
    if (background > MNM_CARD_BACKGROUND_FILL)
        throw std::invalid_argument("Invalid Chat Console background");
    const auto width = background == MNM_CARD_BACKGROUND_FILL ? MNM_CARD_FILL_WIDTH : MNM_CARD_WIDTH;
    const auto height = background == MNM_CARD_BACKGROUND_FILL ? MNM_CARD_FILL_HEIGHT : MNM_CARD_HEIGHT;
    if (advance > width - 23)
        throw std::invalid_argument("Invalid Chat Console cursor");

    CanvasProducerReplay replay([](const std::string &) -> std::vector<std::uint8_t> {
        throw std::invalid_argument("Chat Console artwork must be inline");
    });
    auto create = operation(MNM_PRODUCER_CREATE);
    create.fields[5] = width;
    create.fields[6] = height;
    replay.apply(create);

    auto artwork = create;
    if (background == MNM_CARD_BACKGROUND_FILL) {
        artwork.fields[2] = MNM_PRODUCER_FILL;
        artwork.fields[12] = width;
        artwork.fields[13] = height;
        artwork.fields[14] = 0x5ac0;
    } else {
        const auto size = word(shared + MNM_CARD_META_AT + MNM_CARD_PCX_BYTES * 4);
        if (size < 897 || size > MNM_CARD_PCX_MAX)
            throw std::invalid_argument("Invalid Chat Console PCX size");
        const auto *input = shared + MNM_CARD_SOURCE_AT;
        artwork.fields[2] = MNM_PRODUCER_PCX;
        artwork.fields[14] = width;
        artwork.fields[15] = height;
        artwork.fields[19] = size;
        artwork.payload.assign(input, input + size);
        const auto *palette = input + MNM_CARD_PCX_MAX;
        artwork.payload.insert(artwork.payload.end(), palette, palette + MNM_CARD_PALETTE_BYTES);
    }
    replay.apply(artwork);

    const auto paintRecords = [&](const std::uint8_t *record, unsigned count, bool typed) {
        const auto limit = typed ? MNM_CARD_TYPED_MAX : MNM_CARD_PAINT_MAX;
        if (count > limit)
            throw std::invalid_argument("Invalid Chat Console paint count");
        for (unsigned i = 0; i < count; ++i, record += MNM_CONTROL_LIMIT_RECORD_BYTES) {
            const auto kind = word(record + 8);
            const auto length = word(record + 19 * 4);
            const auto x = word(record + 8 * 4), y = word(record + 9 * 4);
            if ((kind != MNM_PRODUCER_FONT && (typed || kind != MNM_PRODUCER_RASTER)) ||
                length < 48 || length > MNM_CONTROL_LIMIT_FRAME_BYTES ||
                word(record + 96) != length || word(record + 96 + 28) ||
                x >= width || y >= height)
                throw std::invalid_argument("Invalid Chat Console icon or glyph");
            auto paint = create;
            paint.fields[2] = kind;
            paint.fields[8] = x;
            paint.fields[9] = y;
            paint.fields[12] = width;
            paint.fields[13] = height;
            paint.fields[19] = length;
            if (kind == MNM_PRODUCER_RASTER)
                paint.fields[15] = 8;
            else
                paint.fields[20] = 272;
            paint.payload.assign(record + 96, record + 96 + length + paint.fields[20]);
            replay.apply(paint);
        }
    };
    paintRecords(shared + MNM_CARD_PAINT_AT, word(shared + MNM_CARD_PAINT_META_AT), false);
    paintRecords(shared + MNM_CARD_TYPED_AT, word(edge + 4 * MNM_CARD_TYPED_COUNT), true);

    auto wash = create;
    wash.fields[2] = MNM_PRODUCER_WASH;
    wash.fields[10] = 21 + advance;
    wash.fields[11] = 48;
    wash.fields[12] = 23 + advance;
    wash.fields[13] = 72;
    replay.apply(wash);
    return replay.read(1);
}

void prepareHudCopy(std::uint8_t *shared) {
    auto *meta = shared + MNM_HUD_COPY_META_AT;
    const auto width = word(meta + 4 * MNM_HUD_COPY_WIDTH);
    const auto height = word(meta + 4 * MNM_HUD_COPY_HEIGHT);
    const auto keyed = word(meta + 4 * MNM_HUD_COPY_KEYED);
    const auto low = word(meta + 4 * MNM_HUD_COPY_KEY_LOW);
    const auto high = word(meta + 4 * MNM_HUD_COPY_KEY_HIGH);
    if (!width || width > MNM_HUD_COPY_MAX_WIDTH || !height || height > MNM_HUD_COPY_MAX_HEIGHT ||
        keyed > 1 || low > high || high > 65535)
        throw std::invalid_argument("Invalid HUD copy");
    const auto *input = shared + MNM_HUD_COPY_SOURCE_AT;
    auto *output = shared + MNM_HUD_COPY_RUNS_AT;
    unsigned runs = 0;
    for (unsigned y = 0; y < height; ++y) {
        const auto *row = input + 2 * y * width;
        const auto visible = [&](unsigned x) {
            const auto color = unsigned(row[2 * x]) | unsigned(row[2 * x + 1]) << 8;
            return !keyed || color < low || color > high;
        };
        unsigned x = 0;
        while (x < width) {
            while (x < width && !visible(x)) ++x;
            const auto start = x;
            while (x < width && visible(x)) ++x;
            if (start == x) break;
            if (runs == MNM_HUD_COPY_MAX_RUNS)
                throw std::invalid_argument("HUD copy exceeds run capacity");
            const unsigned parts[]{y, start, x - start};
            for (const auto part : parts) {
                *output++ = std::uint8_t(part);
                *output++ = std::uint8_t(part >> 8);
            }
            ++runs;
        }
    }
    putWord(meta + 4 * MNM_HUD_COPY_RUN_COUNT, runs);
}

void fadeDisplay(std::uint8_t *pixels, unsigned words, unsigned format) {
    if (!words || words > MNM_DISPLAY_FADE_WORDS || words % 2 || format > 1)
        throw std::invalid_argument("Invalid display fade layout");
    for (unsigned i = 0; i < words; ++i, pixels += 2) {
        const auto value = std::uint16_t(pixels[0] | pixels[1] << 8);
        const auto faded = mnm::reconstruction::rendering::fadeWord(value, format);
        pixels[0] = std::uint8_t(faded);
        pixels[1] = std::uint8_t(faded >> 8);
    }
}

void reply(std::uint8_t *output, const mnm::render::Image& tile) {
    for (auto pixel : tile.pixels) {
        *output++ = std::uint8_t(pixel);
        *output++ = std::uint8_t(pixel >> 8);
    }
}
}

int main(int argc, char **argv) {
    if (argc != 3)
        return 2;
    std::ifstream input(argv[2], std::ios::binary);
    const std::vector<std::uint8_t> bitmap{std::istreambuf_iterator<char>(input), {}};
    if (!input.is_open() || bitmap.size() < 54 || bitmap.size() > 65536)
        return 2;
    const int file = open(argv[1], O_RDWR | O_NOFOLLOW);
    struct stat info{};
    if (file < 0 || fstat(file, &info) || !S_ISREG(info.st_mode) || info.st_size != MNM_HUD_V11_BYTES) {
        if (file >= 0)
            close(file);
        return 2;
    }
    auto *data = static_cast<std::uint8_t *>(mmap(nullptr, MNM_HUD_V11_BYTES,
                                                  PROT_READ | PROT_WRITE, MAP_SHARED, file, 0));
    close(file);
    if (data == MAP_FAILED)
        return 2;
    auto *header = reinterpret_cast<std::uint32_t *>(data);
    auto *state = header + MNM_CL_STATE;
    if (header[MNM_CL_MAGIC] != MNM_HUD_V11_MAGIC || header[MNM_CL_VERSION] != MNM_HUD_V11_VERSION ||
        header[MNM_CL_SIZE] != MNM_HUD_V11_BYTES ||
        __atomic_load_n(state, __ATOMIC_ACQUIRE) != MNM_CL_STARTING)
        return 2;
    __atomic_store_n(state, MNM_CL_IDLE, __ATOMIC_RELEASE);
    while (true) {
        if (__atomic_load_n(state, __ATOMIC_ACQUIRE) != MNM_CL_REQUEST) {
            std::this_thread::sleep_for(std::chrono::microseconds(250));
            continue;
        }
        try {
            const auto *meta = data + MNM_HUD_META_AT;
            const auto command = word(meta + MNM_HUD_COMMAND * 4);
            switch (command) {
            case MNM_HUD_CONTROL_LIMIT:
                reply(data + MNM_CONTROL_LIMIT_REPLY_AT,
                      compose(data + MNM_CONTROL_LIMIT_HEADER_BYTES, header[MNM_CL_COUNT], bitmap));
                break;
            case MNM_HUD_TOOLTIP:
            case MNM_HUD_TOOLTIP_TEXT:
                reply(data + MNM_HUD_TOOLTIP_REPLY_AT, composeTooltip(data,
                    word(meta + MNM_HUD_WIDTH * 4), word(meta + MNM_HUD_HEIGHT * 4),
                    command == MNM_HUD_TOOLTIP_TEXT));
                break;
            case MNM_HUD_PORTRAIT:
                composePortrait(data);
                break;
            case MNM_HUD_SPELL_SLOT:
            case MNM_HUD_PORTRAIT_HEALTH:
            case MNM_HUD_PORTRAIT_MANA:
                composeCombatHud(data, command);
                break;
            case MNM_HUD_FINAL_COPY:
                prepareHudCopy(data);
                break;
            case MNM_HUD_DISPLAY_FADE:
                fadeDisplay(data + MNM_DISPLAY_FADE_DATA_AT,
                            word(data + MNM_HUD_FADE_LAYOUT_AT), word(data + MNM_HUD_FADE_LAYOUT_AT + 4));
                break;
            case MNM_HUD_CHAT_CONSOLE:
                reply(data + MNM_HUD_TOOLTIP_REPLY_AT, composeChatConsole(data));
                break;
            default:
                throw std::invalid_argument("Unknown HUD composition command");
            }
            header[MNM_CL_RESULT] = 1;
        } catch (const std::exception &error) {
            std::cerr << error.what() << '\n';
            header[MNM_CL_RESULT] = 0;
        }
        __atomic_store_n(state, MNM_CL_REPLY, __ATOMIC_RELEASE);
    }
}
