#pragma once
#include <filesystem>
#include <memory>
#include <optional>

class QWidget;

namespace mnm::scene {
std::unique_ptr<QWidget> openGreenhengeViewer(const std::filesystem::path& install,
                                            const std::optional<std::filesystem::path>& terrain = std::nullopt);
}
