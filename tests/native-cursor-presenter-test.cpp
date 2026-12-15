#include "cursor_shape_channel.hpp"
#include "native_cursor_presenter.hpp"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QWidget>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

std::vector<std::uint8_t> makeSyntheticCur(std::uint16_t hotX, std::uint16_t hotY) {
    constexpr std::uint32_t w = 32, h = 32;
    constexpr std::uint32_t xorSize = w * h * 4;
    constexpr std::uint32_t andSize = h * 4;
    constexpr std::uint32_t dibSize = 40 + xorSize + andSize;
    std::vector<std::uint8_t> out(22 + dibSize, 0);
    auto put16 = [&](std::size_t off, std::uint16_t v) {
        out[off] = std::uint8_t(v & 0xffu);
        out[off + 1] = std::uint8_t((v >> 8) & 0xffu);
    };
    auto put32 = [&](std::size_t off, std::uint32_t v) {
        out[off] = std::uint8_t(v & 0xffu);
        out[off + 1] = std::uint8_t((v >> 8) & 0xffu);
        out[off + 2] = std::uint8_t((v >> 16) & 0xffu);
        out[off + 3] = std::uint8_t((v >> 24) & 0xffu);
    };
    put16(0, 0);
    put16(2, 2);
    put16(4, 1);
    out[6] = w;
    out[7] = h;
    put16(10, hotX);
    put16(12, hotY);
    put32(14, dibSize);
    put32(18, 22);
    put32(22, 40);
    put32(26, w);
    put32(30, h * 2);
    put16(34, 1);
    put16(36, 32);
    for (std::size_t i = 0; i < w * h; ++i) {
        out[62 + i * 4 + 0] = 0x20;
        out[62 + i * 4 + 1] = 0xb0;
        out[62 + i * 4 + 2] = 0xff;
        out[62 + i * 4 + 3] = 0xff;
    }
    return out;
}

void writeChannelWords(const QString& path, const std::uint32_t words[16]) {
    QFile file(path);
    require(file.open(QIODevice::ReadWrite), "open channel file for synthetic PE32 write");
    require(file.seek(0), "seek channel start");
    require(file.write(reinterpret_cast<const char*>(words), 64) == 64, "write 64-byte seqlock");
    require(file.flush(), "flush channel file");
}
} // namespace

int main(int argc, char** argv) try {
    QApplication app(argc, argv);

    // 1. CursorShapeChannel seqlock protocol validation.
    QTemporaryDir dir;
    require(dir.isValid(), "temp dir");
    const QString path = dir.filePath("channel.bin.cursor");
    CursorShapeChannel channel;
    require(channel.create(path), "create cursor shape channel");
    require(!channel.read().has_value(), "fresh unready channel must return nullopt");

    std::uint32_t words[16] = {
        MNM_CURSOR_SHAPE_MAGIC0, MNM_CURSOR_SHAPE_MAGIC1, 1u, MNM_CURSOR_SHAPE_BYTES,
        2u, 1u, 5u, 1u, 0u, 123u, 0u, 0u, 0u, 0u, 0u, 0u};
    writeChannelWords(path, words);
    auto state = channel.read();
    require(state.has_value() && state->sequence == 2u && state->cursorId == 5u &&
            state->softwareMode && !state->hidden && state->tick == 123u,
            "coherent cursor ID 5 (spell) must decode");

    // Hidden cursor ID 22.
    words[4] = 4u;
    words[6] = MNM_CURSOR_ID_HIDDEN;
    words[8] = 1u;
    writeChannelWords(path, words);
    state = channel.read();
    require(state.has_value() && state->cursorId == MNM_CURSOR_ID_HIDDEN && state->hidden,
            "cursor ID 22 must decode as hidden");

    // Odd seqlock (torn write) must be rejected.
    words[4] = 5u;
    writeChannelWords(path, words);
    require(!channel.read().has_value(), "odd seqlock sequence must be rejected");

    // Out-of-range cursor ID (>22) must be rejected.
    words[4] = 6u;
    words[6] = 23u;
    words[8] = 0u;
    writeChannelWords(path, words);
    require(!channel.read().has_value(), "cursor ID > 22 must be rejected");

    // Non-zero reserved word must be rejected.
    words[4] = 8u;
    words[6] = 16u;
    words[12] = 1u;
    writeChannelWords(path, words);
    require(!channel.read().has_value(), "non-zero reserved word must be rejected");

    // 2. NativeCursorPresenter .cur decoding & PE32 ID / edge-scroll mapping.
    const auto decoded = NativeCursorPresenter::decodeCurBytes(makeSyntheticCur(9, 13));
    require(decoded.has_value() && decoded->hotSpot() == QPoint(9, 13),
            "synthetic .cur decoding failed");
    require(!NativeCursorPresenter::decodeCurBytes({0, 1, 2, 3}).has_value(),
            "truncated .cur must be rejected");

    require(NativeCursorPresenter::edgeScrollCursorId(0, -1) == 6u, "scroll up ID");
    require(NativeCursorPresenter::edgeScrollCursorId(1, 0) == 7u, "scroll right ID");
    require(NativeCursorPresenter::edgeScrollCursorId(0, 1) == 8u, "scroll down ID");
    require(NativeCursorPresenter::edgeScrollCursorId(-1, 0) == 9u, "scroll left ID");
    require(NativeCursorPresenter::edgeScrollCursorId(-1, -1) == 10u, "scroll up-left ID");
    require(NativeCursorPresenter::edgeScrollCursorId(1, -1) == 11u, "scroll up-right ID");
    require(NativeCursorPresenter::edgeScrollCursorId(-1, 1) == 12u, "scroll down-left ID");
    require(NativeCursorPresenter::edgeScrollCursorId(1, 1) == 13u, "scroll down-right ID");
    require(NativeCursorPresenter::edgeScrollCursorId(0, 0) == MNM_CURSOR_ID_DEFAULT, "default ID");

    NativeCursorPresenter presenter;
    const QString installedCursors =
        argc > 1 ? QString::fromLocal8Bit(argv[1]) : QStringLiteral("working/game-nocd/Cursors");
    if (QDir(installedCursors).exists()) {
        const int loaded = presenter.loadFromDirectory(installedCursors);
        require(loaded == 22, "expected all 22 visible PE32 cursor IDs loaded from Cursors/");
        for (std::uint32_t id = 0; id < MNM_CURSOR_ID_HIDDEN; ++id)
            require(presenter.hasLoadedAsset(id), "missing loaded .cur asset for PE32 ID");
    }

    QWidget viewport;
    CursorShapeState castState{10u, 5u, 42u, true, false};
    auto applied = presenter.apply(viewport, castState, {0, 0}, true);
    require(applied == 5u && presenter.appliedCursorId() == 5u,
            "PE32 cast cursor ID 5 should be applied");

    // Native edge scrolling overrides PE32 cursor shape with crisp 8-way scroll cursor.
    applied = presenter.apply(viewport, castState, {-1, -1}, true);
    require(applied == 10u && presenter.appliedCursorId() == 10u,
            "edge scroll cursor should override PE32 shape");

    // Hidden PE32 cursor applies Qt::BlankCursor.
    CursorShapeState hiddenState{12u, MNM_CURSOR_ID_HIDDEN, 43u, true, true};
    applied = presenter.apply(viewport, hiddenState, {0, 0}, true);
    require(applied == MNM_CURSOR_ID_HIDDEN && viewport.cursor().shape() == Qt::BlankCursor,
            "hidden cursor ID 22 must set Qt::BlankCursor");

    // Inactive viewport resets cursor cleanly.
    applied = presenter.apply(viewport, castState, {0, 0}, false);
    require(!applied.has_value() && !presenter.appliedCursorId().has_value(),
            "inactive viewport must reset native cursor");

    std::cout << "native-cursor-presenter-test: all checks passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "native-cursor-presenter-test failed: " << error.what() << '\n';
    return 1;
}
