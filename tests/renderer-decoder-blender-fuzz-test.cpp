#include "ambient_weather.hpp"
#include "blit.hpp"
#include "capture.hpp"
#include "commands.hpp"
#include "dib.hpp"
#include "frame_clock.hpp"
#include "pe32_iso_projection.hpp"
#include "pe32_light_fow_mist.hpp"
#include "pe32_vfx_particles.hpp"
#include "pixel_rows.hpp"
#include "spell_vfx.hpp"
#include "../fonts/font_pixels.hpp"
#include "../minimap/minimap.hpp"
#include "../minimap/overlays.hpp"
#include "../sprite-transforms/sprite_transforms.hpp"
#include "../sprites/row_effect.hpp"
#include "../sprites/sprite.hpp"
#include "../sprites/tint_colour.hpp"
#include "../sprites/tint_outline.hpp"
extern "C" {
#include "../sprites/word_clipped.h"
#include "../sprites/word_raster.h"
}
#include "../../assets/asset_file.hpp"
#include "../../assets/sprite_loader.hpp"
#include <QByteArray>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace mnm::render;

struct Rng {
    std::uint64_t state = 0x243f6a8885a308d3ull;
    explicit Rng(std::uint64_t seed) : state(seed ? seed : 1ull) {}
    std::uint64_t next64() {
        std::uint64_t z = (state += 0x9e3779b97f4a7c15ull);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    }
    std::uint32_t next32() { return static_cast<std::uint32_t>(next64()); }
    std::size_t range(std::size_t n) { return n ? static_cast<std::size_t>(next64() % n) : 0u; }
    std::int32_t srange(std::int32_t lo, std::int32_t hi) {
        const auto span = static_cast<std::uint64_t>(std::int64_t(hi) - std::int64_t(lo)) + 1ull;
        return static_cast<std::int32_t>(std::int64_t(lo) + static_cast<std::int64_t>(next64() % span));
    }
    bool coin() { return (next64() & 1ull) != 0ull; }
};

void require(bool ok, const char* msg) {
    if (!ok)
        throw std::runtime_error(msg);
}

void putLe16(std::vector<std::uint8_t>& v, std::size_t at, std::uint16_t val) {
    v[at] = static_cast<std::uint8_t>(val & 0xffu);
    v[at + 1] = static_cast<std::uint8_t>((val >> 8) & 0xffu);
}

void putLe32(std::vector<std::uint8_t>& v, std::size_t at, std::uint32_t val) {
    for (unsigned i = 0; i < 4; ++i)
        v[at + i] = static_cast<std::uint8_t>((val >> (i * 8)) & 0xffu);
}

void mutateBytes(Rng& rng, std::vector<std::uint8_t>& buf, std::size_t maxLen = 8192u) {
    const unsigned ops = 1u + static_cast<unsigned>(rng.range(4u));
    for (unsigned op = 0; op < ops; ++op) {
        const unsigned kind = static_cast<unsigned>(rng.range(6u));
        if (kind == 0u && !buf.empty()) {
            buf[rng.range(buf.size())] ^= static_cast<std::uint8_t>(1u << rng.range(8u));
        } else if (kind == 1u && !buf.empty()) {
            buf[rng.range(buf.size())] = static_cast<std::uint8_t>(rng.next32());
        } else if (kind == 2u && buf.size() >= 4u) {
            constexpr std::uint32_t kVals[] = {
                0u, 1u, 2u, 4u, 8u, 16u, 24u, 32u, 40u, 48u, 64u, 2048u, 2049u, 0x7fffffffu, 0x80000000u, 0xffffffffu};
            putLe32(buf, rng.range(buf.size() - 3u), kVals[rng.range(std::size(kVals))]);
        } else if (kind == 3u && buf.size() >= 2u) {
            constexpr std::uint16_t kVals[] = {0u, 1u, 4u, 8u, 16u, 24u, 32u, 0x7fffu, 0xffffu};
            putLe16(buf, rng.range(buf.size() - 1u), kVals[rng.range(std::size(kVals))]);
        } else if (kind == 4u && !buf.empty()) {
            buf.resize(rng.range(buf.size()));
        } else if (kind == 5u && buf.size() < maxLen) {
            const std::size_t extra = 1u + rng.range(64u);
            const std::size_t old = buf.size();
            buf.resize(std::min(maxLen, old + extra));
            for (std::size_t i = old; i < buf.size(); ++i)
                buf[i] = static_cast<std::uint8_t>(rng.next32());
        }
    }
}

DibInput makeValidDib(unsigned w, unsigned h, unsigned bits) {
    DibInput d{};
    std::vector<std::uint8_t> hdr(40, 0);
    putLe32(hdr, 0, 40u);
    putLe32(hdr, 4, w);
    putLe32(hdr, 8, h);
    putLe16(hdr, 12, 1u);
    putLe16(hdr, 14, static_cast<std::uint16_t>(bits));
    const std::size_t stride = ((std::size_t(w) * bits + 31u) / 32u) * 4u;
    putLe32(hdr, 20, static_cast<std::uint32_t>(stride * h));
    std::memcpy(d.header.data(), hdr.data(), 40);
    d.usage = (bits == 24u) ? 1u : 0u;
    const unsigned colors = (bits == 24u) ? 0u : (1u << bits);
    d.palette.resize(colors * 4u);
    for (std::size_t i = 0; i < d.palette.size(); ++i)
        d.palette[i] = static_cast<std::uint8_t>(i * 3u);
    d.pixels.resize(stride * h, 0x5au);
    return d;
}

void fuzzDibAndPixelRows(Rng& rng) {
    const std::array<DibInput, 4> seeds{{
        makeValidDib(7, 5, 1),
        makeValidDib(9, 4, 4),
        makeValidDib(11, 6, 8),
        makeValidDib(5, 3, 24),
    }};
    for (const auto& s : seeds) {
        const Image img = decodeDibRgb(s);
        require(img.width > 0 && img.height > 0 && img.pixels.size() == std::size_t(img.width) * img.height,
                "Valid DIB seed failed");
    }
    for (int iter = 0; iter < 1500; ++iter) {
        DibInput d = seeds[rng.range(seeds.size())];
        std::vector<std::uint8_t> hdr(d.header.begin(), d.header.end());
        mutateBytes(rng, hdr, 40u);
        if (hdr.size() == 40u)
            std::memcpy(d.header.data(), hdr.data(), 40u);
        if (rng.coin())
            mutateBytes(rng, d.palette, 2048u);
        if (rng.coin())
            mutateBytes(rng, d.pixels, 4096u);
        if (rng.range(4u) == 0u)
            d.usage = rng.next32();
        try {
            const Image img = decodeDibRgb(d);
            require(img.width > 0 && img.height > 0 && img.pixels.size() == std::size_t(img.width) * img.height,
                    "Decoded DIB invariant violated");
        } catch (const std::exception&) {
        }
    }

    // PixelRows pack/unpack with positive/negative/extreme pitches & guard bytes.
    const std::array<PixelFormat, 5> fmts{{
        {8, {0, 0, 0}},
        {16, {0xf800u, 0x07e0u, 0x001fu}},
        {16, {0x7c00u, 0x03e0u, 0x001fu}},
        {24, {0xff0000u, 0x00ff00u, 0x0000ffu}},
        {32, {0x00ff0000u, 0x0000ff00u, 0x000000ffu}},
    }};
    for (int iter = 0; iter < 800; ++iter) {
        PixelFormat fmt = fmts[rng.range(fmts.size())];
        if (rng.range(5u) == 0u) {
            fmt.bits = rng.next32() % 40u;
            fmt.masks = {rng.next32(), rng.next32(), rng.next32()};
        }
        PixelRows rows;
        rows.width = rng.srange(-2, 32);
        rows.height = rng.srange(-2, 32);
        constexpr std::int32_t kPitches[] = {
            std::numeric_limits<std::int32_t>::min(), -128, -64, -1, 0, 1, 64, 128,
            std::numeric_limits<std::int32_t>::max()};
        rows.pitch = rng.coin() ? kPitches[rng.range(std::size(kPitches))] : rng.srange(-256, 256);
        rows.bytes.resize(rng.range(4096u), 0xa5u);
        rows.firstRow = rng.range(rows.bytes.size() + 16u);
        try {
            const Image img = unpackPixelRows(rows, fmt);
            const auto before = rows.bytes;
            packPixelRows(img, fmt, rows);
            require(rows.bytes.size() == before.size(), "packPixelRows changed byte vector size");
        } catch (const std::exception&) {
        }
    }
}

void fuzzCaptureAndCommandStreams(Rng& rng) {
    // Valid MNMBLT01 capture seed (4x4 -> 8x8 RGB565).
    std::vector<std::uint8_t> capSeed(128u + 4u * 4u * 2u + 2u * (8u * 8u * 2u), 0u);
    std::memcpy(capSeed.data(), "MNMBLT01", 8);
    putLe32(capSeed, 8, 1u);
    putLe32(capSeed, 12, 1u);
    putLe32(capSeed, 48, 4u);
    putLe32(capSeed, 52, 4u);
    putLe32(capSeed, 64, 4u);
    putLe32(capSeed, 68, 4u);
    putLe32(capSeed, 72, 4u);
    putLe32(capSeed, 76, 4u);
    putLe32(capSeed, 80, 8u);
    putLe32(capSeed, 84, 8u);
    putLe32(capSeed, 88, 16u);
    putLe32(capSeed, 92, 0xf800u);
    putLe32(capSeed, 96, 0x07e0u);
    putLe32(capSeed, 100, 0x001fu);
    putLe32(capSeed, 104, 32u);
    putLe32(capSeed, 108, 128u);
    (void)decodeCaptureData(QByteArray(reinterpret_cast<const char*>(capSeed.data()), qsizetype(capSeed.size())));

    for (int iter = 0; iter < 1500; ++iter) {
        std::vector<std::uint8_t> cand = capSeed;
        mutateBytes(rng, cand, 4096u);
        try {
            const auto decoded = decodeCaptureData(
                QByteArray(reinterpret_cast<const char*>(cand.data()), qsizetype(cand.size())));
            (void)encodeNative(decoded.command.source, decoded.command.bits);
        } catch (const std::exception&) {
        }
    }

    // CommandDecoder (MNMCMD01..05) bounded & fragmented streaming mutation fuzzer.
    auto makeHeader = [](const char* magic, std::uint32_t ver) {
        std::vector<std::uint8_t> h(16, 0);
        std::memcpy(h.data(), magic, 8);
        putLe32(h, 8, ver);
        putLe32(h, 12, 16u);
        return h;
    };
    const std::array<std::vector<std::uint8_t>, 5> cmdSeeds{{
        makeHeader("MNMCMD01", 1),
        makeHeader("MNMCMD02", 2),
        makeHeader("MNMCMD03", 3),
        makeHeader("MNMCMD04", 4),
        makeHeader("MNMCMD05", 5),
    }};
    for (int iter = 0; iter < 1500; ++iter) {
        std::vector<std::uint8_t> stream = cmdSeeds[rng.range(cmdSeeds.size())];
        // Append 1..4 synthetic records (opcodes 1..20) before mutating.
        const unsigned nrec = 1u + static_cast<unsigned>(rng.range(4u));
        for (unsigned r = 0; r < nrec; ++r) {
            const std::size_t pLen = rng.range(80u);
            const std::size_t base = stream.size();
            stream.resize(base + 12u + pLen);
            putLe32(stream, base, 1u + static_cast<std::uint32_t>(rng.range(20u)));
            putLe32(stream, base + 4, r + 1u);
            putLe32(stream, base + 8, static_cast<std::uint32_t>(pLen));
            for (std::size_t i = 0; i < pLen; ++i)
                stream[base + 12 + i] = static_cast<std::uint8_t>(rng.next32());
        }
        mutateBytes(rng, stream, 4096u);
        try {
            if (rng.coin()) {
                (void)decodeCommands(QByteArray(reinterpret_cast<const char*>(stream.data()), qsizetype(stream.size())));
            } else {
                CommandDecoder dec(rng.coin() ? CommandStreamMode::Bounded : CommandStreamMode::Streaming);
                std::size_t pos = 0;
                while (pos < stream.size()) {
                    const std::size_t chunk = 1u + rng.range(std::min<std::size_t>(19u, stream.size() - pos));
                    (void)dec.append(QByteArray(reinterpret_cast<const char*>(stream.data() + pos), qsizetype(chunk)));
                    pos += chunk;
                }
                dec.finish();
            }
        } catch (const std::exception&) {
        }
    }
}

std::vector<std::uint8_t> makeValidWordSprite(std::uint32_t w, std::uint32_t h,
                                              std::int32_t ox, std::int32_t oy) {
    const std::size_t table = 40u + std::size_t(h) * 8u;
    std::vector<std::uint8_t> controls;
    std::vector<std::uint8_t> colours;
    std::vector<std::pair<std::size_t, std::size_t>> rowOffsets;
    for (std::uint32_t y = 0; y < h; ++y) {
        rowOffsets.emplace_back(controls.size(), colours.size());
        const std::uint8_t skip = static_cast<std::uint8_t>(std::min<std::uint32_t>(y, w));
        const std::uint8_t run = static_cast<std::uint8_t>(w - skip);
        controls.push_back(skip);
        if (run > 0u) {
            controls.push_back(run);
            for (unsigned i = 0; i < run; ++i) {
                colours.push_back(static_cast<std::uint8_t>((i + y) * 13u));
                colours.push_back(0x3cu);
            }
        }
    }
    const std::size_t controlBase = table;
    const std::size_t colourBase = controlBase + controls.size();
    const std::size_t total = colourBase + colours.size();
    std::vector<std::uint8_t> out(total, 0u);
    putLe32(out, 0, static_cast<std::uint32_t>(total));
    putLe32(out, 4, w);
    putLe32(out, 8, h);
    putLe32(out, 12, static_cast<std::uint32_t>(ox));
    putLe32(out, 16, static_cast<std::uint32_t>(oy));
    putLe32(out, 28, UINT32_MAX);
    for (std::uint32_t y = 0; y < h; ++y) {
        putLe32(out, 40u + y * 8u, static_cast<std::uint32_t>(controlBase + rowOffsets[y].first));
        putLe32(out, 44u + y * 8u, static_cast<std::uint32_t>(colourBase + rowOffsets[y].second));
    }
    std::memcpy(out.data() + controlBase, controls.data(), controls.size());
    std::memcpy(out.data() + colourBase, colours.data(), colours.size());
    return out;
}

void fuzzWordRasterizers(Rng& rng) {
    const std::array<std::vector<std::uint8_t>, 3> seeds{{
        makeValidWordSprite(6, 5, 2, 2),
        makeValidWordSprite(12, 8, -3, 1),
        makeValidWordSprite(1, 1, 0, 0),
    }};
    std::vector<std::uint8_t> canvasBuf(64u * 64u * 2u, 0u);
    MnmWordCanvas canvas{canvasBuf.data(), canvasBuf.size(), 32u, 32u, 40u};
    for (const auto& s : seeds) {
        MnmWordDraw d{};
        require(mnm_word_sprite_draw(s.data(), s.size(), &canvas, 10, 10, &d) == MNM_WORD_OK,
                "Valid word sprite draw failed");
        MnmWordClip clip{0, 0, 32, 32};
        MnmWordClippedDraw cd{};
        require(mnm_word_sprite_clip_draw(s.data(), s.size(), &canvas, &clip, 10, 10, &cd) == MNM_WORD_OK,
                "Valid clipped word sprite draw failed");
    }

    constexpr std::int32_t kCoords[] = {
        std::numeric_limits<std::int32_t>::min(), -5000, -4096, -10, 0, 10, 31, 32, 4096, 5000,
        std::numeric_limits<std::int32_t>::max()};
    for (int iter = 0; iter < 3000; ++iter) {
        std::vector<std::uint8_t> frame = seeds[rng.range(seeds.size())];
        mutateBytes(rng, frame, 4096u);
        if (rng.coin() && frame.size() >= 4u)
            putLe32(frame, 0, static_cast<std::uint32_t>(frame.size()));
        const std::uint32_t cw = static_cast<std::uint32_t>(rng.range(48u));
        const std::uint32_t ch = static_cast<std::uint32_t>(rng.range(48u));
        const std::uint32_t stride = cw + static_cast<std::uint32_t>(rng.range(16u));
        std::vector<std::uint8_t> cbytes(std::max<std::size_t>(1u, std::size_t(stride) * ch * 2u), 0x33u);
        MnmWordCanvas c{cbytes.data(), cbytes.size(), cw, ch, stride};
        const std::int32_t ax = kCoords[rng.range(std::size(kCoords))];
        const std::int32_t ay = kCoords[rng.range(std::size(kCoords))];
        MnmWordDraw d{};
        (void)mnm_word_sprite_draw(frame.data(), frame.size(), &c, ax, ay, &d);
        MnmWordClip clip{rng.srange(-4, 40), rng.srange(-4, 40), rng.srange(-4, 40), rng.srange(-4, 40)};
        MnmWordClippedDraw cd{};
        (void)mnm_word_sprite_clip_draw(frame.data(), frame.size(), &c, &clip, ax, ay, &cd);
    }
}

mnm::assets::Sprite makeSyntheticSprite(Rng& rng, bool indexed) {
    mnm::assets::Sprite sp;
    sp.storage = indexed ? mnm::assets::SpriteStorage::indexed8 : mnm::assets::SpriteStorage::rgb565;
    if (indexed) {
        mnm::assets::SpritePalette pal{};
        for (unsigned i = 0; i < 256u; ++i)
            pal[i] = {static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(255u - i), static_cast<std::uint8_t>(i * 3u)};
        sp.palettes.push_back(pal);
    }
    mnm::assets::SpriteFrame f;
    f.width = static_cast<std::uint32_t>(1u + rng.range(24u));
    f.height = static_cast<std::uint32_t>(1u + rng.range(24u));
    f.originX = rng.srange(-16, 16);
    f.originY = rng.srange(-16, 16);
    if (indexed)
        f.paletteIndex = 0u;
    const std::size_t n = std::size_t(f.width) * f.height;
    f.opaqueMask.assign(n, 0u);
    std::vector<std::uint8_t> idxPx(n, 0u);
    std::vector<std::uint16_t> wPx(n, 0u);
    for (std::uint32_t y = 0; y < f.height; ++y) {
        std::uint32_t x = 0;
        while (x < f.width) {
            const std::uint32_t gap = static_cast<std::uint32_t>(rng.range(4u));
            x += gap;
            if (x >= f.width)
                break;
            const std::uint32_t len = 1u + static_cast<std::uint32_t>(rng.range(std::min<std::uint32_t>(6u, f.width - x)));
            f.opaqueRuns.push_back({y, x, x + len});
            for (std::uint32_t k = 0; k < len; ++k) {
                const std::size_t at = std::size_t(y) * f.width + x + k;
                f.opaqueMask[at] = 1u;
                idxPx[at] = static_cast<std::uint8_t>((at * 17u + 1u) & 0xffu);
                wPx[at] = static_cast<std::uint16_t>((at * 257u + 1u) & 0xffffu);
            }
            x += len;
        }
    }
    if (indexed)
        f.pixels = std::move(idxPx);
    else
        f.pixels = std::move(wPx);
    sp.frames.push_back(std::move(f));
    return sp;
}

void fuzzSpritesTransformsFontsMinimap(Rng& rng, const std::filesystem::path& installRoot) {
    // Load real installed sprites if available and exercise prepare + transform + row/tint planners.
    if (!installRoot.empty() && std::filesystem::exists(installRoot / "Sprites")) {
        auto store = mnm::assets::AssetStore::create(installRoot);
        if (auto* ptr = std::get_if<mnm::assets::AssetStore>(&store)) {
            std::size_t tested = 0;
            for (const auto& entry : std::filesystem::directory_iterator(installRoot / "Sprites")) {
                if (tested >= 12u)
                    break;
                if (!entry.is_regular_file())
                    continue;
                auto ext = entry.path().extension().string();
                std::transform(ext.begin(), ext.end(), ext.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (ext != ".spr")
                    continue;
                auto opened = ptr->open("Sprites/" + entry.path().filename().string());
                if (auto* f = std::get_if<std::unique_ptr<mnm::assets::AssetFile>>(&opened)) {
                    auto loadedSp = mnm::assets::loadSprite(**f);
                    if (auto* sp = std::get_if<mnm::assets::Sprite>(&loadedSp)) {
                        if (!sp->frames.empty()) {
                            (void)prepareSpriteFrame(*sp, 0u);
                            SpriteTransform tr{};
                            tr.kind = SpriteTransformKind::outerOutline;
                            tr.colour = 0xf800u;
                            (void)transformSpriteFrame(*sp, 0u, tr);
                            ++tested;
                        }
                    }
                }
            }
        }
    }

    // Synthetic + corrupted sprites through prepare, transform, row_effect, tint_outline, font_pixels.
    for (int iter = 0; iter < 500; ++iter) {
        auto sp = makeSyntheticSprite(rng, rng.coin());
        if (rng.range(4u) == 0u) {
            auto& f = sp.frames[0];
            if (rng.coin())
                f.originX = rng.coin() ? std::numeric_limits<std::int32_t>::min() : std::numeric_limits<std::int32_t>::max();
            if (rng.coin() && !f.opaqueMask.empty())
                f.opaqueMask[rng.range(f.opaqueMask.size())] = static_cast<std::uint8_t>(rng.range(4u));
            if (rng.coin() && !f.opaqueRuns.empty())
                f.opaqueRuns[0].right += static_cast<std::uint32_t>(rng.range(8u));
        }
        try {
            (void)prepareSpriteFrame(sp, 0u, nullptr, {}, rng.coin());
        } catch (const std::exception&) {
        }
        SpriteTransform tr{};
        tr.kind = static_cast<SpriteTransformKind>(rng.range(12u));
        tr.region = {rng.srange(-2, 16), rng.srange(-2, 16), rng.srange(-2, 32), rng.srange(-2, 32)};
        tr.width = rng.srange(-2, 48);
        tr.height = rng.srange(-2, 48);
        tr.colour = static_cast<std::uint16_t>(rng.next32());
        try {
            (void)transformSpriteFrame(sp, 0u, tr);
        } catch (const std::exception&) {
        }

        SpriteRowEffect re;
        re.kind = rng.coin() ? RowEffectKind::placeSource : RowEffectKind::sampleDestination;
        re.wholeRunClip = rng.coin();
        re.offsets.resize(sp.frames[0].height);
        for (auto& off : re.offsets)
            off = rng.srange(-2, 35);
        try {
            (void)planRowEffect(sp.frames[0], re, rng.srange(-40, 40), rng.srange(-40, 40),
                                rng.srange(-2, 16), rng.srange(-2, 16), rng.srange(1, 64), rng.srange(1, 64), 64, 64);
        } catch (const std::exception&) {
        }
        try {
            (void)tintOutlineSpans(sp.frames[0], rng.srange(-40, 40), rng.srange(-40, 40),
                                   rng.srange(-2, 16), rng.srange(1, 64), 64, 64);
        } catch (const std::exception&) {
        }
        try {
            (void)tintColour565(rng.next32(), rng.next32(), rng.next32(), rng.srange(-140, 140));
        } catch (const std::exception&) {
        }

        // drawFontPixels
        Image dst{48, 48, std::vector<std::uint32_t>(48u * 48u, 0x1234u)};
        FontDrawPlan plan;
        plan.font = std::make_shared<mnm::assets::Sprite>(sp);
        for (int g = 0; g < 3; ++g)
            plan.glyphs.push_back({0u, rng.srange(-10, 60), rng.srange(-10, 60)});
        try {
            drawFontPixels(dst, plan, {0, 0, 48, 48});
        } catch (const std::exception&) {
        }
    }

    // Minimap terrain & overlays fuzzer.
    const std::array<std::uint16_t, 9> mmPal{0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u};
    for (int iter = 0; iter < 500; ++iter) {
        const int pw = 1 + static_cast<int>(rng.range(64u));
        const int ph = 1 + static_cast<int>(rng.range(64u));
        const int ps = pw + static_cast<int>(rng.range(8u));
        MinimapPlane dst{pw, ph, ps, std::vector<std::uint16_t>(std::size_t(ps) * ph, 0u), nullptr};
        MinimapPlane prev{pw, ph, ps, std::vector<std::uint16_t>(std::size_t(ps) * ph, 0x1234u), nullptr};
        MinimapTerrain t{};
        t.width = 2 * (1 + static_cast<int>(rng.range(16u)));
        t.height = 1 + static_cast<int>(rng.range(16u));
        t.centerX = rng.srange(-2, t.width + 2);
        t.centerY = rng.srange(-2, t.height + 2);
        t.rootX = rng.srange(-32, 64);
        t.rootY = rng.srange(-32, 64);
        t.orientation = static_cast<unsigned>(rng.range(6u));
        t.colours.assign(std::size_t(t.width) * t.height, 0x4321u);
        if (rng.coin()) {
            t.hidden.resize(t.colours.size());
            for (auto& h : t.hidden)
                h = static_cast<std::uint8_t>(rng.range(3u));
        }
        try {
            drawMinimapTerrain(dst, t, rng.coin() ? &prev : nullptr);
        } catch (const std::exception&) {
        }

        MinimapOverlayView ov{t.width, t.height, rng.srange(-2, t.width), rng.srange(-2, t.height),
                              t.width, t.height, rng.srange(-16, 48), rng.srange(-16, 48),
                              static_cast<unsigned>(rng.range(5u)), rng.coin()};
        try {
            (void)drawMinimapCellMarker(dst, ov, {rng.srange(-4, 32), rng.srange(-4, 32), static_cast<unsigned>(rng.range(11u)), rng.coin()}, mmPal, rng.coin());
        } catch (const std::exception&) {
        }
        try {
            std::vector<MinimapCreatureMarker> ms;
            for (int k = 0; k < 5; ++k)
                ms.push_back({rng.srange(-4, 32), rng.srange(-4, 32), rng.coin()});
            (void)drawMinimapCreatureMarkers(dst, ov, ms, rng.coin());
        } catch (const std::exception&) {
        }
        try {
            MinimapCameraOutline ol{};
            ol.viewportWidth = rng.srange(-100, 4096);
            ol.viewportHeight = rng.srange(-100, 4096);
            ol.corners = {{{1, 0}, {0, 1}, {-1, 0}, {0, -1}}};
            ol.skipOuterBorder = rng.coin();
            const auto clamped = clampMinimapCameraOutline(dst, ov, ol);
            (void)drawMinimapCameraOutline(dst, ov, clamped);
        } catch (const std::exception&) {
        }
    }
}

void fuzzScenesProjectionLightVfxWeather(Rng& rng) {
    constexpr int kIntEdges[] = {
        std::numeric_limits<int>::min(), std::numeric_limits<int>::min() + 1,
        -100000, -1024, -128, -1, 0, 1, 16, 127, 1024, 100000,
        std::numeric_limits<int>::max() - 1, std::numeric_limits<int>::max()};
    const float qnan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const float fEdges[] = {0.0f, -0.0f, 0.5f, 1.0f, -1.0f, 32.0f, -32.0f, 1e12f, -1e12f, 1e30f, -1e30f, inf, -inf, qnan};

    // 1. pe32_iso_projection
    for (int iter = 0; iter < 500; ++iter) {
        Pe32IsoCamera cam;
        cam.viewLeft = kIntEdges[rng.range(std::size(kIntEdges))];
        cam.viewTop = kIntEdges[rng.range(std::size(kIntEdges))];
        cam.viewWidth = rng.srange(-100, 4096);
        cam.viewHeight = rng.srange(-100, 4096);
        cam.rotation = static_cast<std::uint8_t>(rng.next32());
        cam.tileX = rng.srange(-100, 100);
        cam.tileY = rng.srange(-100, 100);
        cam.tileZ = rng.srange(-16, 32);
        cam.offX = rng.srange(-32, 32);
        cam.offY = rng.srange(-32, 32);
        cam.offZ = rng.srange(-16, 16);
        const int mw = 1 + static_cast<int>(rng.range(128u));
        const int mh = 1 + static_cast<int>(rng.range(128u));
        (void)pe32TruncDiv2(kIntEdges[rng.range(std::size(kIntEdges))]);
        (void)pe32WrapToroidalSubDelta(kIntEdges[rng.range(std::size(kIntEdges))], mw * 32);
        (void)pe32ProjectSubTile(cam, rng.srange(-4096, 4096), rng.srange(-4096, 4096), rng.srange(-256, 256), mw, mh);
        (void)pe32PickTileAtZ(cam, rng.srange(-2000, 2000), rng.srange(-2000, 2000), rng.srange(-8, 16), mw, mh);
        (void)pe32IsWithinSelectTolerance({rng.srange(-1000, 1000), rng.srange(-1000, 1000)},
                                          {rng.srange(-1000, 1000), rng.srange(-1000, 1000)},
                                          kIntEdges[rng.range(std::size(kIntEdges))]);
    }
    (void)pe32ParseSelectToleranceFromChaosCfg("[GLOBAL_OPTIONS]\nSelectTolerence=999999999999999\n");

    // 2. pe32_light_fow_mist
    for (int a : kIntEdges) {
        (void)clampPe32AmbientLight(a);
        (void)clampPe32LightRamp(a);
        (void)clampPe32NegativeLightLevel(a);
        (void)pe32KernelVoxelValue(a, kIntEdges[rng.range(std::size(kIntEdges))],
                                   kIntEdges[rng.range(std::size(kIntEdges))],
                                   kIntEdges[rng.range(std::size(kIntEdges))],
                                   kIntEdges[rng.range(std::size(kIntEdges))]);
    }
    for (int iter = 0; iter < 200; ++iter) {
        try {
            (void)pe32AmortizedBatchSize(kIntEdges[rng.range(std::size(kIntEdges))],
                                         kIntEdges[rng.range(std::size(kIntEdges))],
                                         kIntEdges[rng.range(std::size(kIntEdges))], rng.coin());
        } catch (const std::exception&) {
        }
    }
    {
        std::string ini = "[GLOBAL_OPTIONS]\nAmbientLight=99999999999\nLightRamp=-99999999999\n"
                          "IndicatorLightLevel=-200\nObjectLightLevel=50\nNoLightSources=TRUE\n";
        (void)parsePe32LightConfigFromChaosCfg(ini);
        Pe32LightFowGrid grid(16, 16, 8);
        std::vector<Pe32FowUnitProbe> units{{4, 4, 2, 0, true, true, 33}, {-5, 20, -2, 0, true, true, 1}};
        std::vector<Pe32DynamicLightSource> lights{{8, 8, 4, 15, true, true}, {100, -100, 50, 99, true, true}};
        Pe32VisionRelations rel{0, [](int a, int b) { return a == b; }, 0, 0};
        for (int t = 0; t < 10; ++t)
            (void)grid.stepTick(units, rel, lights);
        (void)grid.displayAt(-1000, 1000, -50);
        (void)grid.displayAt(1000, -1000, 5000);
        (void)grid.exportLayerVisibilityU8(-5);
        (void)grid.exportLayerVisibilityU8(999);
        (void)grid.exportMaxColumnVisibilityU8();
        (void)grid.exportFowOverlayVisibilityU8();
    }

    // 3. pe32_vfx_particles
    for (int iter = 0; iter < 400; ++iter) {
        Pe32SubTilePos pos{kIntEdges[rng.range(std::size(kIntEdges))],
                           kIntEdges[rng.range(std::size(kIntEdges))],
                           kIntEdges[rng.range(std::size(kIntEdges))]};
        (void)pe32SubTileToTile(pos);
        (void)pe32StepBaseParticle(pos, kIntEdges[rng.range(std::size(kIntEdges))],
                                   kIntEdges[rng.range(std::size(kIntEdges))],
                                   kIntEdges[rng.range(std::size(kIntEdges))],
                                   rng.srange(-16, 1024), rng.srange(-16, 1024), rng.srange(-16, 512));
        (void)pe32TexturedGoreScale(kIntEdges[rng.range(std::size(kIntEdges))],
                                    kIntEdges[rng.range(std::size(kIntEdges))],
                                    kIntEdges[rng.range(std::size(kIntEdges))],
                                    kIntEdges[rng.range(std::size(kIntEdges))],
                                    fEdges[rng.range(std::size(fEdges))],
                                    fEdges[rng.range(std::size(fEdges))]);
        (void)pe32ClampPestFlyVelocity(kIntEdges[rng.range(std::size(kIntEdges))],
                                       kIntEdges[rng.range(std::size(kIntEdges))]);
        (void)pe32SyrinxCharmParticleCount(kIntEdges[rng.range(std::size(kIntEdges))],
                                           kIntEdges[rng.range(std::size(kIntEdges))]);
    }
    {
        Pe32ParticleManager pm(512, 512, 128);
        for (int i = 0; i < 60; ++i) {
            pm.spawnSpellCastParticle({rng.srange(-100, 600), rng.srange(-100, 600), rng.srange(-20, 200)},
                                      rng.srange(-20, 20), rng.srange(-20, 20), rng.srange(-20, 20), rng.srange(-10, 127), 1u);
            pm.spawnBloodOrGore({100, 100, 32}, rng.srange(-10, 10), rng.srange(-10, 10), rng.srange(-10, 20), 2u);
            pm.spawnPestFly({100, 100, 32}, {120, 120, 40}, 3u);
        }
        pm.spawnCharmBurst({100, 100, 32}, 2, 2, 4u);
        for (int t = 0; t < 15; ++t)
            (void)pm.stepTick();
        (void)pm.pruneKindNotInTags(Pe32ParticleKind::pestFly, {3u});
    }

    // 3b. Pe32LightningPool + projectPe32LightningSegments + pe32BuildFloatingNumberDigits
    {
        for (int sub : kIntEdges) {
            for (int bs : {-2, -1, 0, 1, 100})
                (void)pe32LightningMaxSegments(sub, bs);
            (void)pe32BuildFloatingNumberDigits(
                {kIntEdges[rng.range(std::size(kIntEdges))], kIntEdges[rng.range(std::size(kIntEdges))],
                 kIntEdges[rng.range(std::size(kIntEdges))]},
                sub, kIntEdges[rng.range(std::size(kIntEdges))]);
        }
        Pe32LightningPool pool(rng.srange(-10, 1024), rng.srange(-10, 1024));
        auto prng = [&rng]() { return rng.next32(); };
        for (int iter = 0; iter < 150; ++iter) {
            Pe32LightningBoltParams bp;
            bp.initial = {kIntEdges[rng.range(std::size(kIntEdges))],
                          kIntEdges[rng.range(std::size(kIntEdges))],
                          kIntEdges[rng.range(std::size(kIntEdges))],
                          kIntEdges[rng.range(std::size(kIntEdges))],
                          kIntEdges[rng.range(std::size(kIntEdges))],
                          kIntEdges[rng.range(std::size(kIntEdges))]};
            bp.lifetime = kIntEdges[rng.range(std::size(kIntEdges))];
            bp.style = kIntEdges[rng.range(std::size(kIntEdges))];
            bp.subdivisions = rng.srange(-4, 12);
            bp.jitterPercent = kIntEdges[rng.range(std::size(kIntEdges))];
            bp.branchStyle = rng.srange(-2, 5);
            bp.branchChancePercent = kIntEdges[rng.range(std::size(kIntEdges))];
            (void)pool.spawnBolt(bp, prng);
            (void)pool.spawnSkyStrike(
                {kIntEdges[rng.range(std::size(kIntEdges))],
                 kIntEdges[rng.range(std::size(kIntEdges))],
                 kIntEdges[rng.range(std::size(kIntEdges))]},
                rng.srange(-2, 10), rng.coin(), prng);
            (void)pool.spawnEntityArc(
                {rng.srange(-200, 1200), rng.srange(-200, 1200), rng.srange(-64, 256)},
                {rng.srange(-200, 1200), rng.srange(-200, 1200), rng.srange(-64, 256)},
                rng.srange(-2, 10), rng.srange(-1, 6), 0, 0, rng.srange(-2, 6), rng.srange(-10, 100), prng);
            Pe32IsoCamera cam;
            cam.viewWidth = 640;
            cam.viewHeight = 480;
            (void)projectPe32LightningSegments(pool, cam, rng.srange(-4, 64), rng.srange(-4, 64),
                                               Rect{0, 0, 640, 480}, fEdges[rng.range(std::size(fEdges))]);
            (void)pool.stepTick();
        }
    }

    // 3c. FixedStepRenderClock edge fuzzing
    {
        for (int iter = 0; iter < 200; ++iter) {
            FrameClockConfig cfg;
            cfg.simHz = fEdges[rng.range(std::size(fEdges))];
            cfg.targetRenderHz = fEdges[rng.range(std::size(fEdges))];
            cfg.speedMultiplier = fEdges[rng.range(std::size(fEdges))];
            cfg.maxFrameDeltaMs = fEdges[rng.range(std::size(fEdges))];
            cfg.maxStepsPerFrame = static_cast<unsigned>(rng.range(16u));
            try {
                FixedStepRenderClock clk(cfg);
                clk.setSpeedMultiplier(fEdges[rng.range(std::size(fEdges))]);
                clk.setTargetRenderHz(fEdges[rng.range(std::size(fEdges))]);
                (void)clk.renderIntervalMs();
                for (int step = 0; step < 5; ++step)
                    (void)clk.advance(fEdges[rng.range(std::size(fEdges))], rng.coin());
            } catch (const std::invalid_argument&) {
            }
        }
    }

    // 4. ambient_weather & spell_vfx with NaN / Inf / huge floats / extreme clips
    Image canvas{64, 64, std::vector<std::uint32_t>(64u * 64u, 0x0841u)};
    for (int iter = 0; iter < 300; ++iter) {
        WeatherConfig wc;
        wc.kind = static_cast<WeatherKind>(rng.range(8u));
        wc.intensity = fEdges[rng.range(std::size(fEdges))];
        wc.windX = fEdges[rng.range(std::size(fEdges))];
        wc.speedScale = fEdges[rng.range(std::size(fEdges))];
        wc.maxParticles = static_cast<std::uint32_t>(rng.range(40u));
        wc.compositeMode = rng.coin() ? CompositeMode::half : CompositeMode::additive;
        const Rect clip{rng.srange(-10, 70), rng.srange(-10, 70), rng.srange(-10, 70), rng.srange(-10, 70)};
        (void)renderAmbientWeather(canvas, wc, fEdges[rng.range(std::size(fEdges))],
                                   fEdges[rng.range(std::size(fEdges))],
                                   fEdges[rng.range(std::size(fEdges))], clip);
        if (iter < 60) {
            const Rect vp = (iter % 3 == 0)
                                ? Rect{kIntEdges[rng.range(std::size(kIntEdges))],
                                       kIntEdges[rng.range(std::size(kIntEdges))],
                                       kIntEdges[rng.range(std::size(kIntEdges))],
                                       kIntEdges[rng.range(std::size(kIntEdges))]}
                                : Rect{0, 0, 64, 64};
            (void)emitAmbientWeatherDraws(wc, vp, fEdges[rng.range(std::size(fEdges))],
                                          fEdges[rng.range(std::size(fEdges))],
                                          fEdges[rng.range(std::size(fEdges))]);
        }

        // Water effects + shore mask + draw emitters
        std::vector<WaterTileInstance> wts;
        wts.push_back({kIntEdges[rng.range(std::size(kIntEdges))],
                       kIntEdges[rng.range(std::size(kIntEdges))],
                       kIntEdges[rng.range(std::size(kIntEdges))],
                       kIntEdges[rng.range(std::size(kIntEdges))],
                       kIntEdges[rng.range(std::size(kIntEdges))],
                       kIntEdges[rng.range(std::size(kIntEdges))],
                       static_cast<std::uint8_t>(rng.next32()), rng.coin()});
        wts.push_back({rng.srange(-20, 80), rng.srange(-20, 80), rng.srange(-10, 80), rng.srange(-10, 40),
                       rng.srange(-1000, 1000), rng.srange(-1000, 1000), static_cast<std::uint8_t>(rng.next32()), rng.coin()});
        WaterSurfaceStyle ws;
        ws.waveSpeed = fEdges[rng.range(std::size(fEdges))];
        ws.shimmerDensity = fEdges[rng.range(std::size(fEdges))];
        (void)renderWaterEffects(canvas, wts, fEdges[rng.range(std::size(fEdges))], ws, clip);
        if (iter < 60) {
            const Rect vp = (iter % 3 == 0)
                                ? Rect{kIntEdges[rng.range(std::size(kIntEdges))],
                                       kIntEdges[rng.range(std::size(kIntEdges))],
                                       kIntEdges[rng.range(std::size(kIntEdges))],
                                       kIntEdges[rng.range(std::size(kIntEdges))]}
                                : Rect{0, 0, 64, 64};
            (void)emitWaterSurfaceDraws(wts, vp, fEdges[rng.range(std::size(fEdges))], ws);
            (void)emitAmbientEnvironmentDraws(wc, wts, vp, fEdges[rng.range(std::size(fEdges))],
                                              fEdges[rng.range(std::size(fEdges))],
                                              fEdges[rng.range(std::size(fEdges))], ws);
            const std::vector<std::uint8_t> waterGrid(16u, static_cast<std::uint8_t>(rng.range(2u)));
            (void)computeWaterShoreMask(4, 4, waterGrid, kIntEdges[rng.range(std::size(kIntEdges))],
                                        kIntEdges[rng.range(std::size(kIntEdges))]);
        }

        // Spell VFX
        VfxGroundRing ring = makeCastWindupRing(
            fEdges[rng.range(std::size(fEdges))], fEdges[rng.range(std::size(fEdges))],
            fEdges[rng.range(std::size(fEdges))], fEdges[rng.range(std::size(fEdges))],
            fEdges[rng.range(std::size(fEdges))], {200, 180, 255});
        ring.centerX = fEdges[rng.range(std::size(fEdges))];
        ring.centerY = fEdges[rng.range(std::size(fEdges))];
        ring.radiusX = fEdges[rng.range(std::size(fEdges))];
        ring.radiusY = fEdges[rng.range(std::size(fEdges))];
        ring.thickness = fEdges[rng.range(std::size(fEdges))];
        ring.phase = fEdges[rng.range(std::size(fEdges))];
        ring.style = static_cast<VfxRingStyle>(rng.range(5u));
        (void)drawGroundRing(canvas, ring, clip);

        VfxBeam beam;
        beam.x0 = fEdges[rng.range(std::size(fEdges))];
        beam.y0 = fEdges[rng.range(std::size(fEdges))];
        beam.x1 = fEdges[rng.range(std::size(fEdges))];
        beam.y1 = fEdges[rng.range(std::size(fEdges))];
        beam.coreRadius = fEdges[rng.range(std::size(fEdges))];
        beam.glowRadius = fEdges[rng.range(std::size(fEdges))];
        beam.jaggedness = fEdges[rng.range(std::size(fEdges))];
        beam.segments = static_cast<std::uint32_t>(rng.range(32u));
        (void)drawLightningArc(canvas, beam, clip);

        VfxProjectileTrail trail;
        trail.tailX = fEdges[rng.range(std::size(fEdges))];
        trail.tailY = fEdges[rng.range(std::size(fEdges))];
        trail.headX = fEdges[rng.range(std::size(fEdges))];
        trail.headY = fEdges[rng.range(std::size(fEdges))];
        trail.headRadius = fEdges[rng.range(std::size(fEdges))];
        trail.tailRadius = fEdges[rng.range(std::size(fEdges))];
        (void)drawProjectileTrail(canvas, trail, clip);

        if (iter < 60) {
            SpellVfxFrame frame;
            frame.groundRings.push_back(ring);
            frame.beams.push_back(beam);
            frame.projectiles.push_back(trail);
            (void)emitSpellVfxDraws(frame, {0, 0, 64, 64}, CompositeMode::additive);

            IsometricFogTransform xform;
            xform.centerX = fEdges[rng.range(std::size(fEdges))];
            xform.centerY = fEdges[rng.range(std::size(fEdges))];
            xform.originCellX = fEdges[rng.range(std::size(fEdges))];
            xform.originCellY = fEdges[rng.range(std::size(fEdges))];
            xform.dCellX_dx = fEdges[rng.range(std::size(fEdges))];
            xform.dCellX_dy = fEdges[rng.range(std::size(fEdges))];
            xform.dCellY_dx = fEdges[rng.range(std::size(fEdges))];
            xform.dCellY_dy = fEdges[rng.range(std::size(fEdges))];
            std::vector<std::uint8_t> vis(16u, static_cast<std::uint8_t>(rng.next32()));
            IsometricFogStyle isoStyle;
            isoStyle.bilinearFeather = rng.coin();
            isoStyle.minTileSize = rng.srange(-8, 128);
            (void)emitIsometricFogOfWarDraws(4, 4, vis, xform, {0, 0, 64, 64}, isoStyle);
        }

        FogOfWarGrid fow;
        fow.width = 4;
        fow.height = 4;
        fow.visibility.assign(16u, static_cast<std::uint8_t>(rng.next32()));
        fow.cellWidth = fEdges[rng.range(std::size(fEdges))];
        fow.cellHeight = fEdges[rng.range(std::size(fEdges))];
        fow.originX = fEdges[rng.range(std::size(fEdges))];
        fow.originY = fEdges[rng.range(std::size(fEdges))];
        (void)applyFeatheredFogOfWar(canvas, fow, {}, clip);
    }
}

} // namespace

int main(int argc, char** argv) {
    try {
        const std::filesystem::path installRoot = (argc >= 2) ? std::filesystem::path(argv[1]) : std::filesystem::path{};
        Rng rng(0x7c1f9b31u);
        fuzzDibAndPixelRows(rng);
        fuzzCaptureAndCommandStreams(rng);
        fuzzWordRasterizers(rng);
        fuzzSpritesTransformsFontsMinimap(rng, installRoot);
        fuzzScenesProjectionLightVfxWeather(rng);
        std::cout << "renderer-decoder-blender-fuzz-test: all checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "renderer-decoder-blender-fuzz-test failed: " << e.what() << '\n';
        return 1;
    }
}
