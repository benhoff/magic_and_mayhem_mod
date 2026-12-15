#pragma once

#include "gl_viewport.hpp"
#include <QString>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

class QApplication;
class QWidget;

struct PureNativeEmbeddedBattleSpec {
  std::filesystem::path assetsRoot;
  std::string realmScenario;
  std::vector<unsigned> summonRoster;
  std::uint32_t seed = 17;
  bool enableAudio = true;
  bool silentAudio = false;
  GlViewport::Scaling scaling = GlViewport::Scaling::Sharp;
  std::function<void(bool victory, std::uint32_t ticksElapsed)> onOutcomeContinued;
  std::function<void()> onExitRequested;
};

QWidget *createEmbeddedPureNativeBattle(PureNativeEmbeddedBattleSpec spec, QWidget *parent = nullptr);
void initializeEmbeddedPureNativeBattleForTests(QWidget *battleWidget);
bool isEmbeddedPureNativeBattleReady(const QWidget *battleWidget);

int runPureNativeBattle(QApplication &app, const QString &modeName, const QString &assetsRoot,
                        std::uint32_t seed, const QString &checkpoint, bool commander,
                        bool fullscreen, GlViewport::Scaling scaling,
                        const QString &benchmarkReport, unsigned benchmarkTicks, bool smokeTest,
                        const QString &realmScenario = {}, const QString &speciesCsv = {},
                        bool enableAudio = true);
