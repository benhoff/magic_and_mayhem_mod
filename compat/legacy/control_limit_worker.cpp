#include "canvas_producers.hpp"
#include "hud_tooltip_panel.hpp"
#include "../../protocols/include/mnm/canvas_producers_v1.h"

#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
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

CanvasProducer operation(unsigned kind) {
    CanvasProducer op{};
    op.fields[2] = kind;
    op.fields[3] = 1;
    op.fields[5] = width;
    op.fields[6] = height;
    return op;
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
    if (file < 0 || fstat(file, &info) || !S_ISREG(info.st_mode) || info.st_size != MNM_HUD_COMPOSE_BYTES) {
        if (file >= 0)
            close(file);
        return 2;
    }
    auto *data = static_cast<std::uint8_t *>(mmap(nullptr, MNM_HUD_COMPOSE_BYTES,
                                                  PROT_READ | PROT_WRITE, MAP_SHARED, file, 0));
    close(file);
    if (data == MAP_FAILED)
        return 2;
    auto *header = reinterpret_cast<std::uint32_t *>(data);
    auto *state = header + MNM_CL_STATE;
    if (header[MNM_CL_MAGIC] != MNM_HUD_COMPOSE_MAGIC || header[MNM_CL_VERSION] != MNM_HUD_COMPOSE_VERSION ||
        header[MNM_CL_SIZE] != MNM_HUD_COMPOSE_BYTES ||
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
            switch (word(meta + MNM_HUD_COMMAND * 4)) {
            case MNM_HUD_CONTROL_LIMIT:
                reply(data + MNM_CONTROL_LIMIT_REPLY_AT,
                      compose(data + MNM_CONTROL_LIMIT_HEADER_BYTES, header[MNM_CL_COUNT], bitmap));
                break;
            case MNM_HUD_TOOLTIP: {
                const auto *atlas = data + MNM_HUD_TOOLTIP_ATLAS_AT;
                reply(data + MNM_HUD_TOOLTIP_REPLY_AT, mnm::legacy::composeHudTooltipPanel(
                    {atlas, atlas + MNM_HUD_TOOLTIP_ATLAS_BYTES}, word(meta + MNM_HUD_WIDTH * 4),
                    word(meta + MNM_HUD_HEIGHT * 4)));
                break;
            }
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
