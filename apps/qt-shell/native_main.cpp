#include "gl_viewport.hpp"
#include "pure_native_battle_entry.hpp"
#include "pure_native_campaign_entry.hpp"

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFile>
#include <QSocketNotifier>
#include <QString>
#include <QStringList>
#include <QSurfaceFormat>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <sys/socket.h>
#include <unistd.h>

namespace {

int gShutdownSignalFds[2] = {-1, -1};
std::atomic<bool> gShutdownRequested{false};

void handleShutdownSignal(int) {
    gShutdownRequested.store(true, std::memory_order_relaxed);
    const char byte = 1;
    if (gShutdownSignalFds[0] >= 0) {
        const ssize_t ignored = ::write(gShutdownSignalFds[0], &byte, 1);
        (void)ignored;
    }
}

void installEarlySignalHandlers() {
    if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, gShutdownSignalFds) != 0)
        return;
    struct sigaction sa {};
    sa.sa_handler = handleShutdownSignal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    ::sigaction(SIGINT, &sa, nullptr);
    ::sigaction(SIGTERM, &sa, nullptr);
}

void attachGracefulShutdownNotifier(QCoreApplication &app) {
    if (gShutdownSignalFds[1] < 0)
        return;
    auto *notifier = new QSocketNotifier(gShutdownSignalFds[1], QSocketNotifier::Read, &app);
    QObject::connect(notifier, &QSocketNotifier::activated, &app, [notifier, &app] {
        notifier->setEnabled(false);
        char buf[16];
        while (::read(gShutdownSignalFds[1], buf, sizeof(buf)) > 0) {
        }
        app.quit();
    });
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &app, [notifier] {
        notifier->setEnabled(false);
        std::signal(SIGINT, SIG_DFL);
        std::signal(SIGTERM, SIG_DFL);
        if (gShutdownSignalFds[0] >= 0) {
            ::close(gShutdownSignalFds[0]);
            gShutdownSignalFds[0] = -1;
        }
        if (gShutdownSignalFds[1] >= 0) {
            ::close(gShutdownSignalFds[1]);
            gShutdownSignalFds[1] = -1;
        }
    });
}

void printUsage() {
    std::fputs(
        "Usage: mnm-native [options]\n"
        "Standalone pure-native Magic & Mayhem player (zero Wine, zero PE32/compat/XCB host).\n"
        "Defaults to --native-campaign when no battle or replay mode is specified.\n\n"
        "Modes:\n"
        "  --native-campaign               Launch the pure-native campaign shell (default)\n"
        "  --native-tutorial               Launch the pure-native Celtic Region 9 Tutorial with Hermes\n"
        "  --native-battle MODE            Launch a pure-native battle (spellbook|realm|standard|power|veterancy|roster)\n"
        "  --replay FILE                   Play back a saved MNMREP01 battle replay (.mnr) (alias: --native-replay)\n"
        "  FILE.mnr                        Positional shortcut to open a saved .mnr replay directly\n\n"
        "Options:\n"
        "  --battle-assets DIR             Installed game assets root (default: <repo>/working/game-clean or working/game-nocd)\n"
        "  --assets DIR                    Alias for --battle-assets\n"
        "  --campaign-saves DIR            Directory for pure-native campaign JSON saves (default: <repo>/working/pure-native-saves)\n"
        "  --save-dir DIR                  Alias for --campaign-saves\n"
        "  --battle-realm SPEC             Installed realm/section for pure-native battle (e.g. Celtic/Forest/CFsec01)\n"
        "  --battle-species CSV            Summon species roster for --battle-realm (e.g. all or 1,5,19,21)\n"
        "  --battle-seed N                 Random seed for --native-battle (default: 17)\n"
        "  --battle-save FILE              Saved .mnw battle checkpoint to resume in --native-battle\n"
        "  --battle-commander              Enable multi-unit commander controls in --native-battle\n"
        "  --no-battle-audio               Disable native WAV sound effects\n"
        "  --silent-audio                  Alias for --no-battle-audio\n"
        "  --native-battle-report FILE     Run bounded automated battle verification/benchmark and write JSON\n"
        "  --native-battle-ticks N         Tick count for --native-battle-report (default: 120)\n"
        "  --fullscreen                    Start presentation fullscreen; F9 toggles\n"
        "  --scaling MODE                  Display scaling: sharp (default), smooth, or integer\n"
        "  --software-rendering            Use Mesa software OpenGL rendering\n"
        "  --repo DIR                      Repository root for default asset/save paths (default: cwd)\n"
        "  --smoke-test                    Open the selected pure-native mode briefly and exit\n"
        "  -h, --help                      Show this help and exit\n\n"
        "Legacy Wine/hybrid modes (e.g. --multiplayer, --live-menus, --resident-world) require mnm-qt-shell.\n",
        stdout);
}

QString resolveDefaultAssetsRoot(const QString &repoDir) {
    const QDir base(repoDir);
    const QString clean = base.filePath(QStringLiteral("working/game-clean"));
    const QString nocd = base.filePath(QStringLiteral("working/game-nocd"));
    if (QFile::exists(QDir(clean).filePath(QStringLiteral("Realms/Celtic/Plains/Terrain.spr"))))
        return clean;
    if (QFile::exists(QDir(nocd).filePath(QStringLiteral("Realms/Celtic/Plains/Terrain.spr"))))
        return nocd;
    return clean;
}

bool isLegacyHybridFlag(const QString &arg) {
    static const QStringList kLegacyFlags = {
        QStringLiteral("--multiplayer"),
        QStringLiteral("--join-multiplayer"),
        QStringLiteral("--create-multiplayer"),
        QStringLiteral("--multiplayer-lobby"),
        QStringLiteral("--multiplayer-game-selection"),
        QStringLiteral("--live-menus"),
        QStringLiteral("--resident-world"),
        QStringLiteral("--native-only"),
        QStringLiteral("--native-commands"),
        QStringLiteral("--frame-readback"),
        QStringLiteral("--embedding-test"),
    };
    for (const auto &flag : kLegacyFlags) {
        if (arg == flag || arg.startsWith(flag + QLatin1Char('='))) {
            return true;
        }
    }
    return false;
}

} // namespace

int main(int argc, char **argv) {
    for (int i = 1; i < argc; ++i) {
        const QString arg = QString::fromLocal8Bit(argv[i]);
        if (arg == QLatin1String("-h") || arg == QLatin1String("--help")) {
            printUsage();
            return 0;
        }
        if (isLegacyHybridFlag(arg)) {
            std::fprintf(
                stderr,
                "mnm-native is strictly Wine-free and does not support legacy/hybrid option '%s'.\n"
                "Use mnm-qt-shell (or ./run-native.sh --wine-hosted) for legacy Wine/multiplayer modes.\n",
                qPrintable(arg));
            return 2;
        }
        if (arg == QLatin1String("--software-rendering")) {
            qputenv("LIBGL_ALWAYS_SOFTWARE", "1");
            qputenv("__GLX_VENDOR_LIBRARY_NAME", "mesa");
            const QString vendor = QStringLiteral("/usr/share/glvnd/egl_vendor.d/50_mesa.json");
            if (QFile::exists(vendor)) {
                qputenv("__EGL_VENDOR_LIBRARY_FILENAMES", vendor.toLocal8Bit());
            }
        }
    }

    installEarlySignalHandlers();

    QSurfaceFormat format;
    format.setVersion(3, 3);
    format.setProfile(QSurfaceFormat::CoreProfile);
    QSurfaceFormat::setDefaultFormat(format);

    QApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("mnm-native"));
    attachGracefulShutdownNotifier(app);
    if (gShutdownRequested.load(std::memory_order_relaxed))
        return 0;

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("Magic & Mayhem standalone pure-native player (zero Wine)"));
    parser.addHelpOption();
    parser.addOption({"native-campaign",
                      "Launch the pure-native campaign shell (Main Menu -> Realm Viewer -> Battle -> Results)."});
    parser.addOption({"native-tutorial",
                      "Launch the pure-native Celtic Region 9 interactive Tutorial with Hermes."});
    parser.addOption({"native-battle",
                      "Launch a pure-native playable battle (spellbook|realm|standard|power|veterancy|roster).",
                      "mode"});
    parser.addOption({{"native-replay", "replay"},
                      "Play back a saved MNMREP01 battle replay (.mnr).",
                      "file"});
    parser.addOption({{"battle-assets", "assets"},
                      "Installed game assets root.",
                      "directory"});
    parser.addOption({{"campaign-saves", "save-dir"},
                      "Directory for pure-native campaign JSON saves.",
                      "directory"});
    parser.addOption({"battle-realm",
                      "Installed realm/section for pure-native battle (e.g. Celtic/Forest/CFsec01).",
                      "realm"});
    parser.addOption({"battle-species",
                      "Summon species CSV for --battle-realm (all or IDs like 1,5,19,21).",
                      "species"});
    parser.addOption({"battle-seed",
                      "Random seed for --native-battle.",
                      "seed",
                      "17"});
    parser.addOption({"battle-save",
                      "Saved .mnw checkpoint to resume in --native-battle.",
                      "file"});
    parser.addOption({"battle-commander",
                      "Enable multi-unit commander controls in --native-battle."});
    parser.addOption({{"no-battle-audio", "silent-audio"},
                      "Disable native WAV sound effects."});
    parser.addOption({"native-battle-report",
                      "Run bounded pure-native verification/benchmark and write JSON.",
                      "file"});
    parser.addOption({"native-battle-ticks",
                      "Tick count for --native-battle-report.",
                      "ticks",
                      "120"});
    parser.addOption({"fullscreen",
                      "Start presentation fullscreen; F9 toggles."});
    parser.addOption({"scaling",
                      "Display scaling: sharp, smooth, or integer.",
                      "mode",
                      "sharp"});
    parser.addOption({"software-rendering",
                      "Use Mesa software rendering."});
    parser.addOption({"repo",
                      "Repository directory for default working/ paths.",
                      "directory",
                      QDir::currentPath()});
    parser.addOption({"smoke-test",
                      "Open the selected pure-native mode briefly and exit."});

    if (!parser.parse(QCoreApplication::arguments())) {
        std::fprintf(stderr, "%s\n", qPrintable(parser.errorText()));
        return 2;
    }

    GlViewport::Scaling scaling = GlViewport::Scaling::Sharp;
    const QString scalingArg = parser.value(QStringLiteral("scaling"));
    if (scalingArg == QLatin1String("smooth")) {
        scaling = GlViewport::Scaling::Smooth;
    } else if (scalingArg == QLatin1String("integer")) {
        scaling = GlViewport::Scaling::Integer;
    } else if (scalingArg != QLatin1String("sharp")) {
        std::fputs("--scaling must be sharp, smooth or integer\n", stderr);
        return 2;
    }

    const bool fullscreen = parser.isSet(QStringLiteral("fullscreen"));
    const bool fullscreenExplicit = fullscreen;
    const bool scalingExplicit = parser.isSet(QStringLiteral("scaling"));
    const bool smokeTest = parser.isSet(QStringLiteral("smoke-test"));
    const bool enableAudio = !parser.isSet(QStringLiteral("no-battle-audio"));
    const QString repoDir = parser.value(QStringLiteral("repo"));
    const QString assets = parser.isSet(QStringLiteral("battle-assets"))
        ? parser.value(QStringLiteral("battle-assets"))
        : resolveDefaultAssetsRoot(repoDir);

    QString replayPathArg;
    if (parser.isSet(QStringLiteral("native-replay"))) {
        replayPathArg = parser.value(QStringLiteral("native-replay"));
    }
    const QStringList positional = parser.positionalArguments();
    if (!positional.isEmpty()) {
        if (positional.size() == 1 && replayPathArg.isEmpty() &&
            positional.first().endsWith(QStringLiteral(".mnr"), Qt::CaseInsensitive)) {
            replayPathArg = positional.first();
        } else {
            std::fprintf(stderr, "Unexpected positional argument: %s\n",
                         qPrintable(positional.first()));
            return 2;
        }
    }

    const bool wantsBattle =
        parser.isSet(QStringLiteral("native-battle")) || parser.isSet(QStringLiteral("battle-realm"));
    const bool wantsReplay = !replayPathArg.isEmpty();
    const bool wantsTutorial = parser.isSet(QStringLiteral("native-tutorial"));
    const bool wantsCampaign =
        parser.isSet(QStringLiteral("native-campaign")) || wantsTutorial || (!wantsBattle && !wantsReplay);

    if (int(parser.isSet(QStringLiteral("native-campaign"))) + int(wantsTutorial) +
            int(wantsBattle) + int(wantsReplay) > 1) {
        std::fputs("Specify at most one mode: --native-campaign, --native-tutorial, --native-battle/--battle-realm, or --replay/--native-replay.\n",
                   stderr);
        return 2;
    }

    if (wantsReplay) {
        if (parser.isSet(QStringLiteral("campaign-saves")) || parser.isSet(QStringLiteral("battle-seed")) ||
            parser.isSet(QStringLiteral("battle-save")) || parser.isSet(QStringLiteral("battle-species")) ||
            parser.isSet(QStringLiteral("battle-commander")) ||
            parser.isSet(QStringLiteral("native-battle-report")) ||
            parser.isSet(QStringLiteral("native-battle-ticks"))) {
            std::fputs("--replay/--native-replay cannot be combined with campaign-saves or battle-only options.\n", stderr);
            return 2;
        }
        return runPureNativeReplay(
            app, replayPathArg, assets, fullscreen, scaling, smokeTest,
            enableAudio);
    }

    if (wantsBattle) {
        if (parser.isSet(QStringLiteral("campaign-saves"))) {
            std::fputs("--campaign-saves cannot be combined with --native-battle / --battle-realm.\n", stderr);
            return 2;
        }
        bool seedOk = false;
        const auto seed = parser.value(QStringLiteral("battle-seed")).toUInt(&seedOk);
        if (!seedOk) {
            std::fputs("--battle-seed must be an unsigned 32-bit integer\n", stderr);
            return 2;
        }
        bool ticksOk = false;
        const auto ticks = parser.value(QStringLiteral("native-battle-ticks")).toUInt(&ticksOk);
        if (!ticksOk || ticks == 0) {
            std::fputs("--native-battle-ticks must be a positive integer\n", stderr);
            return 2;
        }
        const QString modeArg = parser.isSet(QStringLiteral("native-battle"))
            ? parser.value(QStringLiteral("native-battle"))
            : QStringLiteral("realm");
        return runPureNativeBattle(
            app, modeArg, assets, seed,
            parser.isSet(QStringLiteral("battle-save")) ? parser.value(QStringLiteral("battle-save")) : QString{},
            parser.isSet(QStringLiteral("battle-commander")), fullscreen, scaling,
            parser.isSet(QStringLiteral("native-battle-report"))
                ? parser.value(QStringLiteral("native-battle-report"))
                : QString{},
            ticks, smokeTest,
            parser.isSet(QStringLiteral("battle-realm")) ? parser.value(QStringLiteral("battle-realm")) : QString{},
            parser.isSet(QStringLiteral("battle-species")) ? parser.value(QStringLiteral("battle-species")) : QString{},
            enableAudio);
    }

    if (wantsCampaign) {
        if (parser.isSet(QStringLiteral("battle-seed")) || parser.isSet(QStringLiteral("battle-save")) ||
            parser.isSet(QStringLiteral("battle-species")) || parser.isSet(QStringLiteral("battle-commander")) ||
            parser.isSet(QStringLiteral("native-battle-report")) ||
            parser.isSet(QStringLiteral("native-battle-ticks"))) {
            std::fputs("--native-campaign cannot be combined with single-battle options.\n", stderr);
            return 2;
        }
        const QString saves = parser.isSet(QStringLiteral("campaign-saves"))
            ? parser.value(QStringLiteral("campaign-saves"))
            : QDir(repoDir).filePath(QStringLiteral("working/pure-native-saves"));
        return runPureNativeCampaign(app, assets, saves, enableAudio, fullscreen, scaling, smokeTest,
                                     wantsTutorial, fullscreenExplicit, scalingExplicit);
    }

    return 0;
}
