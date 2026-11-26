#include "../../compat/legacy/world_rolling_handoff.hpp"
#include "../../compat/legacy/world_rolling_session.hpp"
#include <QCryptographicHash>
#include <QFile>
#include <QGuiApplication>
#include <iostream>

namespace {
void require(bool condition, const char* error) {
    if (!condition) throw std::runtime_error(error);
}
std::vector<std::uint8_t> read(const char* path, qint64 limit) {
    QFile file(QString::fromLocal8Bit(path));
    require(file.open(QIODevice::ReadOnly) && file.size() > 0 && file.size() <= limit,
            "Source or request extent refused");
    const auto bytes = file.readAll();
    require(bytes.size() == file.size(), "Incomplete source or request");
    return {bytes.begin(), bytes.end()};
}
}

int main(int argc, char** argv) try {
    require(argc == 4, "Expected first World source, batch request and installed asset root");
    const QGuiApplication application(argc, argv);
    const auto raw = read(argv[1], 16 * 1024 * 1024);
    const auto request = read(argv[2], 197184);
    const auto source = mnm::legacy::decodeCanvasProducers(raw, false);
    const auto handoff = mnm::legacy::prepareRollingHandoff(
        source, 0, request, 1, 0, mnm::legacy::WorldBatchSourcePolicy::ownedV5, false);
    auto opened = mnm::assets::AssetStore::create(argv[3]);
    if (const auto* error = std::get_if<mnm::assets::Error>(&opened))
        throw std::runtime_error(error->detail);
    const auto store = std::get<mnm::assets::AssetStore>(std::move(opened));
    mnm::render::GlBlitter renderer;
    mnm::legacy::WorldRollingSession cpu(renderer, store, true);
    mnm::legacy::WorldRollingSession gpu(renderer, store, false, true);
    const auto expected = cpu.consumeOwned(1, handoff.stream);
    const auto readbacks = renderer.stats().nativeReadbacks;
    const auto frame = gpu.consumeResident(1, handoff.stream);
    require(frame.valid() && renderer.stats().nativeReadbacks == readbacks && !gpu.worldReadbacks(),
            "Resident render used unexpected readback");
    const auto actual = gpu.diagnosticReadResident(renderer);
    require(!expected.pixels.empty() && actual.width == expected.width &&
            actual.height == expected.height && actual.pixels == expected.pixels,
            "Complete native GPU and CPU World planes differ");
    const QByteArrayView words(reinterpret_cast<const char *>(actual.pixels.data()),
                               qsizetype(actual.pixels.size() * sizeof(actual.pixels.front())));
    const auto digest = QCryptographicHash::hash(words, QCryptographicHash::Sha256).toHex();
    std::cout << "{\"success\":true,\"width\":" << actual.width << ",\"height\":"
              << actual.height << ",\"words_compared\":" << actual.pixels.size()
              << ",\"rgb565_sha256\":\"" << digest.constData()
              << "\",\"original_pixels_compared\":false}\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
