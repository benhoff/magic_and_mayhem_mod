#pragma once

#include <QJsonObject>

namespace mnm::assets {class ResourceManager;}
namespace mnm::legacy {struct CanvasProducerStream;}
namespace mnm::render {struct Image; struct Rect;}
namespace mnm::scene {struct SceneFramePlan;}

QJsonObject compareResidentRaster(const mnm::legacy::CanvasProducerStream&,
    const mnm::scene::SceneFramePlan&, const mnm::assets::ResourceManager&,
    const mnm::render::Image& entry, const mnm::render::Image& reference,
    const mnm::render::Image& candidate, mnm::render::Rect viewport);
