#include "actor_body_source.hpp"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <charconv>
#include <limits>
#include <set>
#include <stdexcept>

namespace mnm::scene {
namespace {
constexpr unsigned redcap = 10;

std::int64_t integer(QJsonValue value, std::int64_t low, std::int64_t high) {
  const auto n = value.toInteger(std::numeric_limits<std::int64_t>::min());
  if (n < low || n > high)
    throw std::invalid_argument("Actor body integer bounds");
  return n;
}

std::uint64_t identity(QJsonValue value) {
  const auto text = value.toString().toLatin1();
  std::uint64_t id = 0;
  const auto end = text.constData() + text.size();
  const auto result = std::from_chars(text.constData(), end, id, 16);
  if (text.size() != 16 || result.ec != std::errc{} || result.ptr != end || !id)
    throw std::invalid_argument("Actor body source identity");
  return id;
}

QJsonArray tuple(QJsonValue value, int size) {
  const auto values = value.toArray();
  if (values.size() != size)
    throw std::invalid_argument("Actor body tuple size");
  return values;
}

int coordinate(QJsonValue value) {
  return int(integer(value, std::numeric_limits<int>::min(),
                     std::numeric_limits<int>::max()));
}

game::Point point(QJsonValue value) {
  const auto values = tuple(value, 3);
  return {coordinate(values[0]), coordinate(values[1]), coordinate(values[2])};
}

const SceneTypeProfile &
bodyProfile(const std::vector<SceneTypeProfile> &profiles) {
  const SceneTypeProfile *selected = nullptr;
  for (const auto &profile : profiles) {
    if (profile.family != game::Family::creature || profile.type != redcap)
      continue;
    if (selected || profile.owner || profile.width != 1 ||
        profile.layers.empty() || profile.layers.front().channel != 0 ||
        profile.layers.front().attachment ||
        profile.layers.front().animation.resource.kind !=
            assets::ResourceKind::creature)
      throw std::invalid_argument("Actor body needs one ordinary Redcap profile");
    selected = &profile;
  }
  if (!selected)
    throw std::invalid_argument("Missing Redcap scene profile");
  return *selected;
}
} // namespace

SceneSourceSnapshot decodeActorBodyFrame(
    const assets::Bytes &bytes, game::Point dimensions,
    const std::vector<SceneTypeProfile> &profiles) {
  if (bytes.size() > 64 * 1024)
    throw std::length_error("Actor body frame exceeds 64 KiB");
  const auto doc = QJsonDocument::fromJson(QByteArray(
      reinterpret_cast<const char *>(bytes.data()), qsizetype(bytes.size())));
  const auto frame = doc.object();
  if (frame.size() != 6 || frame.value("version").toInteger() != 1 ||
      !frame.value("actors").isArray())
    throw std::invalid_argument("Actor body frame header");
  const auto actors = frame.value("actors").toArray();
  if (actors.size() > 256)
    throw std::length_error("Actor body row budget");
  const auto &profile = bodyProfile(profiles);
  const auto &style = profile.layers.front();
  constexpr auto maxWord = std::numeric_limits<std::uint32_t>::max();
  SceneSourceSnapshot source;
  source.epoch = identity(frame.value("session"));
  source.revision = identity(frame.value("generation"));
  source.tick = std::uint32_t(integer(frame.value("tick"), 0, maxWord));
  source.sourceView = unsigned(integer(frame.value("view"), 0, 3));
  source.dimensions = dimensions;
  source.entities.reserve(std::size_t(actors.size()));
  std::set<unsigned> slots;
  for (const auto row : actors) {
    const auto actor = row.toObject();
    if (actor.size() != 8)
      throw std::invalid_argument("Actor body row fields");
    SceneEntitySource entity;
    entity.identity.slot = unsigned(integer(actor.value("slot"), 0, 255));
    entity.identity.generation =
        std::uint32_t(integer(actor.value("allocation"), 1, maxWord));
    if (!slots.insert(entity.identity.slot).second)
      throw std::invalid_argument("Duplicate actor body slot");
    entity.type = redcap;
    entity.owner = coordinate(actor.value("owner"));
    entity.health = std::uint32_t(integer(actor.value("health"), 0, maxWord));
    entity.cell = point(actor.value("cell"));
    entity.fine = point(actor.value("fine"));
    auto body = style;
    body.livingOnly = false;
    body.animation = {};
    body.animation.resource = style.animation.resource;
    body.animation.fixedFrame = unsigned(integer(actor.value("frame"), 0, 8192));
    const auto offset = tuple(actor.value("offset"), 2);
    body.animation.fixedFrameOffset = reconstruction::AnimationOffset{
        coordinate(offset[0]), coordinate(offset[1])};
    entity.layers.push_back(std::move(body));
    source.entities.push_back(std::move(entity));
  }
  return source;
}
} // namespace mnm::scene
