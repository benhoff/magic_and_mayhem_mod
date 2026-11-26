#include "../../reconstruction/rendering/world_mutable_consumer.hpp"
#include "../../reconstruction/rendering/world_opaque.hpp"
#include <bit>
#include <iostream>
#include <map>
#include <span>
#include <stdexcept>

using namespace mnm::reconstruction;
using Word = std::uint32_t;

static Word word() {
    Word value;
    if (!(std::cin >> value)) throw std::runtime_error("Truncated replay input");
    return value;
}
static std::int32_t signedWord(Word value) {
    return std::bit_cast<std::int32_t>(value);
}
static std::int16_t half(Word value) {
    return std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(value));
}
static ConsumerClip clip() {
    const auto left = word(), top = word(), right = word(), bottom = word();
    return {signedWord(left), signedWord(top), signedWord(right), signedWord(bottom)};
}
static void output(const ConsumerClip& value) {
    std::cout << ' ' << value.left << ' ' << value.top << ' '
              << value.right << ' ' << value.bottom;
}

int main() try {
    ConsumerState state;
    state.hardware = word() != 0; state.tallVideo = word() != 0;
    state.finalize = word() != 0; state.padding = word();
    state.base = clip(); state.active = clip();
    for (auto& arg : state.finalArguments) arg = word();
    const bool blend = word() != 0;
    const auto count = word();
    if (!count || count > 12320) throw std::runtime_error("Queue size outside replay domain");
    MutableWorldQueue queue{std::make_shared<std::vector<ConsumerRow>>(), count};
    std::map<Word, std::array<WorldOpaqueSource, 4>> packed;
    for (Word i = 0; i < count; ++i) {
        ConsumerRow row;
        row.draw.kind = signedWord(word()); row.draw.source = word();
        row.draw.x = word(); row.draw.y = word();
        const auto offsets = word(), markers = word();
        row.draw.offsetX = half(offsets); row.draw.offsetY = half(offsets >> 16);
        row.auxiliaryMarker = static_cast<std::uint16_t>(markers);
        row.metadata = static_cast<std::uint16_t>(markers >> 16);
        row.sourceHeight = word(); row.sourceOriginY = word();
        row.draw.indexed = word() != 0;
        for (auto& object : row.draw.objectWords) object = word();
        const auto packedMask = word();
        std::array<WorldOpaqueSource, 4> sources{};
        sources[0] = {row.draw.source, !row.draw.indexed};
        for (unsigned j = 1; j < sources.size(); ++j)
            sources[j] = {word(), (packedMask & (1u << j)) != 0};
        if (row.draw.kind == 2)
            packed.emplace(row.draw.source, sources);
        queue.backing->push_back(row);
    }
    const auto returnCount = word();
    if (returnCount > 24576) throw std::runtime_error("Backend return count outside replay domain");
    std::vector<Word> returns;
    for (Word i = 0; i < returnCount; ++i) returns.push_back(word());
    std::size_t next = 0;
    const auto record = [&](unsigned backend, const auto& args) {
        std::cout << "draw " << backend << ' ' << args.size();
        for (auto value : args) std::cout << ' ' << value;
        output(state.active);
        std::cout << '\n';
        if (next == returns.size()) throw std::runtime_error("Missing backend return");
        return returns[next++];
    };
    consumeMutableWorldRows(queue, state, [&](const QueueCall& call) -> Word {
        if (call.backend != QueueBackend::opaque)
            return record(static_cast<unsigned>(call.backend),
                          std::span(call.values.data(), call.count));
        const auto& args = call.values;
        return drawWorldOpaque(packed.at(args[0]), blend, signedWord(args[1]), signedWord(args[2]),
                               signedWord(args[3]), args[4],
            [&](WorldOpaqueEntry entry, Word source, std::int32_t x, std::int32_t y,
                std::int32_t shade, Word palette) {
                if (!source) throw std::runtime_error("Missing packed sprite source");
                const std::array<Word, 5> values{source, Word(x), Word(y), Word(shade), palette};
                return record(17 + static_cast<unsigned>(entry), values);
            });
    }, [](const ConsumerClip& value) {
        std::cout << "clip"; output(value); std::cout << '\n';
    }, [](const auto& args) {
        std::cout << "finalize";
        for (auto value : args) std::cout << ' ' << value;
        std::cout << '\n';
    });
    if (next != returns.size()) throw std::runtime_error("Unconsumed backend returns");
    for (const auto& row : *queue.backing)
        std::cout << "row " << row.draw.y << ' ' << row.auxiliaryMarker << ' '
                  << row.metadata << '\n';
    std::cout << "state"; output(state.active);
    for (auto value : state.finalArguments) std::cout << ' ' << value;
    std::cout << '\n';
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
