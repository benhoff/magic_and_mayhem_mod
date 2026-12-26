#pragma once

#include "gl_viewport.hpp"
#include <QString>

class QApplication;

int runPureNativeCampaign(QApplication &app,
                          const QString &assetsRoot,
                          const QString &saveDir,
                          bool enableAudio,
                          bool fullscreen,
                          GlViewport::Scaling scaling,
                          bool smokeTest,
                          bool startTutorial = false,
                          bool fullscreenExplicit = false,
                          bool scalingExplicit = false);
