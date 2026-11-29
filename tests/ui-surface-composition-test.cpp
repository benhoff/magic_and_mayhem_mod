#include "../compat/legacy/ui_surface_composition.hpp"
#include "../protocols/include/mnm/canvas_producers_v1.h"
#include <algorithm>
#include <iostream>

namespace {
using Bytes = std::vector<std::uint8_t>;
using mnm::legacy::CanvasProducer;

void put(Bytes &bytes, unsigned offset, unsigned value) {
  for (unsigned i = 0; i < 4; ++i)
    bytes.at(offset + i) = std::uint8_t(value >> (8 * i));
}

CanvasProducer operation(unsigned kind, unsigned id, unsigned width, unsigned height) {
  CanvasProducer result{};
  result.fields[2] = kind;
  result.fields[3] = id;
  result.fields[5] = width;
  result.fields[6] = height;
  return result;
}

Bytes packet(const std::vector<CanvasProducer> &operations) {
  Bytes result(MNM_PRODUCER_HEADER);
  std::copy_n(MNM_PRODUCER_MAGIC, 8, result.begin());
  put(result, 8, 1);
  put(result, 12, MNM_PRODUCER_HEADER);
  put(result, 16, MNM_PRODUCER_BUILD);
  put(result, 20, MNM_PRODUCER_MAX_RECORDS);
  put(result, 24, 1);
  unsigned sequence = 0;
  for (const auto &op : operations) {
    const auto offset = result.size();
    result.resize(offset + MNM_PRODUCER_RECORD);
    for (unsigned i = 0; i < op.fields.size(); ++i)
      put(result, offset + i * 4, op.fields[i]);
    put(result, offset, MNM_PRODUCER_RECORD + op.payload.size());
    put(result, offset + 4, ++sequence);
    put(result, offset + 72, op.payload.size());
    result.insert(result.end(), op.payload.begin(), op.payload.end());
  }
  return result;
}

void expect(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}

Bytes noExternalArtwork(const std::string &) {
  throw std::invalid_argument("Unexpected filename artwork");
}

void refuses(const std::vector<CanvasProducer> &operations) {
  try {
    mnm::legacy::composeUiSurface(packet(operations), noExternalArtwork);
  } catch (const std::invalid_argument &) {
    return;
  } catch (const std::runtime_error &) {
    return;
  }
  throw std::runtime_error("Invalid UI transaction was accepted");
}

void exercise() {
  auto base = operation(MNM_PRODUCER_FILL, 1, 5, 5);
  base.fields[12] = base.fields[13] = 5;
  base.fields[14] = 0x001f;
  auto background = operation(MNM_PRODUCER_FILL, 2, 6, 6);
  background.fields[12] = background.fields[13] = 6;
  background.fields[14] = 0x1234;

  auto bitmap = operation(MNM_PRODUCER_DIB, 1, 5, 5);
  bitmap.fields[14] = 1;
  bitmap.fields[19] = 40;
  bitmap.fields[20] = 48;
  bitmap.payload.resize(88);
  put(bitmap.payload, 0, 40);
  put(bitmap.payload, 4, 4);
  put(bitmap.payload, 8, 4);
  put(bitmap.payload, 12, 1 | (24 << 16));
  for (unsigned i = 42; i < 88; i += 3)
    bitmap.payload[i] = 64;

  auto bevel = operation(MNM_PRODUCER_BEVEL, 1, 5, 5);
  bevel.fields[12] = bevel.fields[13] = 2;
  bevel.fields[14] = 100;
  bevel.fields[15] = 1;

  auto glyph = operation(MNM_PRODUCER_FONT, 1, 5, 5);
  glyph.fields[12] = glyph.fields[13] = 5;
  glyph.fields[16] = 255;
  glyph.fields[19] = 52;
  glyph.fields[20] = 272;
  glyph.payload.resize(324);
  put(glyph.payload, 0, 52);
  put(glyph.payload, 4, 2);
  put(glyph.payload, 8, 1);
  put(glyph.payload, 40, 48);
  put(glyph.payload, 44, 50);
  glyph.payload[49] = 2;
  glyph.payload[50] = 1;
  glyph.payload[51] = 2;
  put(glyph.payload, 56, 0xf800);
  put(glyph.payload, 60, 0x07e0);
  put(glyph.payload, 64, 0x001f);
  put(glyph.payload, 72, 0x3f000000);
  put(glyph.payload, 76, 0x3f800000);

  auto copy = operation(MNM_PRODUCER_COPY, 2, 6, 6);
  copy.fields[4] = 1;
  copy.fields[8] = copy.fields[9] = 1;
  copy.fields[12] = copy.fields[13] = 5;
  copy.fields[14] = 0x001f;
  const std::vector<CanvasProducer> operations{
      operation(MNM_PRODUCER_CREATE, 1, 5, 5), operation(MNM_PRODUCER_CREATE, 2, 6, 6),
      base, background, bitmap, bevel, glyph, copy};
  const auto result = mnm::legacy::composeUiSurface(packet(operations), noExternalArtwork);
  const auto &surface = result.surface.pixels;
  const auto &output = result.output.pixels;
  expect(surface.size() == 25 && output.size() == 36, "Unexpected image extent");
  expect(surface[0] == 0x43e0 && surface[1] == 0x07e0, "Glyph did not read styled artwork");
  expect(surface[2] == 0xf800 && surface[24] == 0x001f, "Bevel did not read bitmap or escaped its extent");
  expect(output[7] == 0x43e0 && output[8] == 0x07e0 && output[9] == 0xf800,
         "Final copy did not read the finished surface");
  expect(output[0] == 0x1234 && output[35] == 0x1234, "Keyed copy overwrote the background");

  auto onto = operations;
  onto.erase(onto.begin() + 3);
  const auto target = mnm::render::Image{6, 6, std::vector<std::uint32_t>(36, 0x1234)};
  auto owned = target;
  mnm::legacy::composeUiSurfaceInto(packet(onto), noExternalArtwork, 2, owned);
  expect(owned.pixels == output, "Existing host destination disagrees with the closed reference");
  owned = target;
  onto.back().fields[14] = UINT32_MAX;
  mnm::legacy::composeUiSurfaceInto(packet(onto), noExternalArtwork, 2, owned);
  expect(owned.pixels[0] == 0x1234 && owned.pixels[35] == 0x001f,
         "Opaque copy did not publish the source key as a regular word");
  onto.back().fields[14] = 0x001f;

  const auto refusesOwned = [&](const auto &input, unsigned id, const auto &image) {
    auto destination = image;
    bool rejected = false;
    try {
      mnm::legacy::composeUiSurfaceInto(packet(input), noExternalArtwork, id, destination);
    } catch (const std::runtime_error &) {
      rejected = true;
    } catch (const std::invalid_argument &) {
      rejected = true;
    }
    expect(rejected && destination.pixels == image.pixels,
           "Refused UI publication changed the destination or was accepted");
  };
  refusesOwned(operations, 2, target);
  refusesOwned(onto, 3, target);
  auto incomplete = target;
  incomplete.pixels.pop_back();
  refusesOwned(onto, 2, incomplete);
  onto.back().fields[8] = 2;
  refusesOwned(onto, 2, target);
  onto.back().fields[8] = 1;
  onto[onto.size() - 2].payload.pop_back();
  refusesOwned(onto, 2, target);

  auto changed = operations;
  std::swap(changed[4], changed[5]);
  const auto reordered = mnm::legacy::composeUiSurface(packet(changed), noExternalArtwork);
  expect(reordered.output.pixels[7] == 0x23e0, "Producer order did not affect the copied pixels");
  changed = operations;
  changed.pop_back();
  refuses(changed);
  changed = operations;
  changed[6].fields[5] = 6;
  refuses(changed);
  changed = operations;
  changed[7].fields[4] = 2;
  refuses(changed);
  changed = operations;
  changed.erase(changed.begin() + 3);
  refuses(changed);
  changed = operations;
  changed.insert(changed.begin() + 2, bevel);
  refuses(changed);
  changed = operations;
  changed.insert(changed.end() - 1, copy);
  refuses(changed);
  changed = operations;
  changed[6].payload.pop_back();
  refuses(changed);
  auto fade = operation(MNM_PRODUCER_FADE, 1, 5, 5);
  fade.fields[7] = 5;
  auto faded = operations;
  faded.insert(faded.end() - 1, fade);
  const auto afterFade = mnm::legacy::composeUiSurface(packet(faded), noExternalArtwork);
  for (unsigned i = 0; i < surface.size(); ++i) {
    const auto expected = i < 20 ? (surface[i] >> 1) & 0x7bef : surface[i];
    expect(afterFade.surface.pixels[i] == expected, "Fade did not read the completed surface");
  }
  expect(afterFade.output.pixels[7] == afterFade.surface.pixels[0],
         "Final copy did not read the faded surface");
  faded[faded.size() - 2].fields[7] = 6;
  refuses(faded);
  faded[faded.size() - 2].fields[7] = 5;
  faded[faded.size() - 2].fields[14] = 1;
  refuses(faded);
  std::cout << "Ordered UI surface, fade and owned keyed/opaque copies with 14 refusals\n";
}
}

int main() {
  try {
    exercise();
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
