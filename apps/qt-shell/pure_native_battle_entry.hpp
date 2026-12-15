#pragma once

#include "gl_viewport.hpp"
#include <QString>
#include <cstdint>

class QApplication;

int runPureNativeBattle(QApplication &app, const QString &modeName, const QString &assetsRoot,
                        std::uint32_t seed, const QString &checkpoint, bool commander,
                        bool fullscreen, GlViewport::Scaling scaling,
                        const QString &benchmarkReport, unsigned benchmarkTicks, bool smokeTest,
                        const QString &realmScenario = {}, const QString &speciesCsv = {},
                        bool enableAudio = true);
