#include "canvas_producers.hpp"
#include "hud_tooltip_panel.hpp"
#include "../../protocols/include/mnm/canvas_producers_v1.h"
#include "../../protocols/include/mnm/hud_composition_v5.h"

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
    if (file < 0 || fstat(file, &info) || !S_ISREG(info.st_mode) || info.st_size != MNM_HUD_V5_BYTES) {
        if (file >= 0)
            close(file);
        return 2;
    }
    auto *data = static_cast<std::uint8_t *>(mmap(nullptr, MNM_HUD_V5_BYTES,
                                                  PROT_READ | PROT_WRITE, MAP_SHARED, file, 0));
    close(file);
    if (data == MAP_FAILED)
        return 2;
    auto *header = reinterpret_cast<std::uint32_t *>(data);
    auto *state = header + MNM_CL_STATE;
    if (header[MNM_CL_MAGIC] != MNM_HUD_V5_MAGIC || header[MNM_CL_VERSION] != MNM_HUD_V5_VERSION ||
        header[MNM_CL_SIZE] != MNM_HUD_V5_BYTES ||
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
