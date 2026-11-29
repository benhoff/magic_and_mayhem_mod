#include "ui_surface_composition.hpp"
#include "../../assets/asset_file.hpp"
#include <charconv>
#include <fstream>
#include <iostream>
#include <string_view>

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

unsigned number(std::string_view argument) {
  unsigned value = 0;
  const auto result = std::from_chars(argument.data(), argument.data() + argument.size(), value);
  if (result.ec != std::errc{} || result.ptr != argument.data() + argument.size() || !value)
    throw std::invalid_argument("A positive destination ID and extent are required");
  return value;
}

render::Image loadDestination(const std::filesystem::path &path, unsigned width, unsigned height) {
  if (width > 2048 || height > 2048)
    throw std::invalid_argument("Destination extent exceeds the canvas limit");
  const auto input = std::filesystem::absolute(path);
  const auto size = std::size_t(width) * height;
  const auto bytes = read(openDirectory(input.parent_path()), input.filename().string(), size * 2);
  if (bytes.size() != size * 2)
    throw std::invalid_argument("Destination is not a complete tight RGB565 image");
  render::Image result{int(width), int(height), std::vector<std::uint32_t>(size)};
  for (std::size_t i = 0; i < size; ++i)
    result.pixels[i] = bytes[i * 2] | (std::uint32_t(bytes[i * 2 + 1]) << 8);
  return result;
}
}

int main(int argc, char **argv) {
  const bool owned = argc == 9 && std::string_view(argv[4]) == "--onto";
  if (argc != 4 && !owned) {
    std::cerr << "Usage: mnm-compose-ui-surface INPUT.bin ASSET_DIRECTORY NEW_OUTPUT_DIRECTORY"
                 " [--onto FRAME.565 ID WIDTH HEIGHT]\n";
    return 2;
  }
  try {
    const auto input = std::filesystem::absolute(argv[1]);
    const auto packet = read(openDirectory(input.parent_path()), input.filename().string(), 4 * 1024 * 1024);
    const auto artwork = openDirectory(argv[2]);
    const auto source = [&](const std::string &name) {
      return read(artwork, name, 128 * 1024 * 1024);
    };
    mnm::legacy::UiSurfaceComposition result;
    if (owned) {
      result.output = loadDestination(argv[5], number(argv[7]), number(argv[8]));
      mnm::legacy::composeUiSurfaceInto(packet, source, number(argv[6]), result.output);
    } else {
      result = mnm::legacy::composeUiSurface(packet, source);
    }
    const std::filesystem::path destination(argv[3]);
    if (!std::filesystem::create_directory(destination))
      throw std::runtime_error("Output directory already exists");
    if (!owned)
      write(destination / "ui-surface.565", result.surface);
    write(destination / "ui-output.565", result.output);
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
