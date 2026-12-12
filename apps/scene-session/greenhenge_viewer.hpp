#pragma once
#include <filesystem>
#include <memory>

class QWidget;

namespace mnm::scene {
std::unique_ptr<QWidget> openGreenhengeViewer(const std::filesystem::path& install,
                                            const std::filesystem::path& terrain);
}
