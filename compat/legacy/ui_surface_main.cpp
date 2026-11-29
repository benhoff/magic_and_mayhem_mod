#include "ui_surface_composition.hpp"
#include "../../assets/asset_file.hpp"
#include <fstream>
#include <iostream>

namespace {
using namespace mnm;

std::vector<std::uint8_t> read(const assets::AssetStore &store, const std::string &name,
                               std::int64_t limit) {
  auto file = store.open(name);
  if (const auto *error = std::get_if<assets::Error>(&file))
    throw std::runtime_error("Cannot open " + name + ": " + error->detail);
  auto bytes = assets::readWhole(*std::get<std::unique_ptr<assets::AssetFile>>(file), limit);
  if (const auto *error = std::get_if<assets::Error>(&bytes))
    throw std::runtime_error("Cannot read " + name + ": " + error->detail);
  return std::get<std::vector<std::uint8_t>>(std::move(bytes));
}

assets::AssetStore openDirectory(const std::filesystem::path &root) {
  auto result = assets::AssetStore::create(root);
  if (const auto *error = std::get_if<assets::Error>(&result))
    throw std::runtime_error("Cannot open input directory: " + error->detail);
  return std::get<assets::AssetStore>(std::move(result));
}

void write(const std::filesystem::path &path, const render::Image &image) {
  std::ofstream file(path, std::ios::binary);
  file.exceptions(std::ios::badbit | std::ios::failbit);
  for (auto word : image.pixels) {
    file.put(char(word));
    file.put(char(word >> 8));
  }
  file.close();
}
}

int main(int argc, char **argv) {
  if (argc != 4) {
    std::cerr << "Usage: mnm-compose-ui-surface INPUT.bin ASSET_DIRECTORY NEW_OUTPUT_DIRECTORY\n";
    return 2;
  }
  try {
    const auto input = std::filesystem::absolute(argv[1]);
    const auto packet = read(openDirectory(input.parent_path()), input.filename().string(), 4 * 1024 * 1024);
    const auto artwork = openDirectory(argv[2]);
    const auto result = mnm::legacy::composeUiSurface(packet, [&](const std::string &name) {
      return read(artwork, name, 128 * 1024 * 1024);
    });
    const std::filesystem::path destination(argv[3]);
    if (!std::filesystem::create_directory(destination))
      throw std::runtime_error("Output directory already exists");
    write(destination / "ui-surface.565", result.surface);
    write(destination / "ui-output.565", result.output);
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
