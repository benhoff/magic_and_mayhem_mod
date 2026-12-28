#include "../apps/lockstep-net/relay_server.hpp"
#include "pure_native_battle_entry.hpp"
#include "pure_native_campaign.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QTemporaryDir>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error("pure-native-mp-gui-e2e-test FAIL: " + msg);
}

bool waitUntil(const std::function<bool()> &pred, int timeoutMs = 10000) {
  QElapsedTimer timer;
  timer.start();
  while (timer.elapsed() < timeoutMs) {
    if (pred())
      return true;
    QApplication::processEvents(QEventLoop::AllEvents, 10);
  }
  return pred();
}

template <typename WidgetT>
WidgetT *mustFind(QWidget *root, const char *objectName) {
  require(root != nullptr, std::string("null root when finding ") + objectName);
  auto *w = root->findChild<WidgetT *>(QString::fromLatin1(objectName));
  require(w != nullptr, std::string("missing child widget: ") + objectName);
  return w;
}

} // namespace

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  if (argc < 2) {
    std::cerr << "Usage: pure-native-mp-gui-e2e-test <assets-root>\n";
    return 2;
  }
  const std::filesystem::path assetsRoot(argv[1]);
  if (!std::filesystem::is_directory(assetsRoot)) {
    std::cerr << "Assets root not found: " << assetsRoot << "\n";
    return 2;
  }

  try {
    constexpr std::uint16_t kTestLanDiscPort = 27973u;

    // Spin up a local NAT Relay server to verify Create -> Relay room code generation in GUI.
    mnm::net::QtNatRelayServer relay;
    QString relayErr;
    require(relay.startListening(QHostAddress::LocalHost, 0, &relayErr),
            "relay listen failed: " + relayErr.toStdString());

    QTemporaryDir hostSaveDir, guestSaveDir, specSaveDir;
    require(hostSaveDir.isValid() && guestSaveDir.isValid() && specSaveDir.isValid(),
            "temp dirs valid");

    auto makeOptions = [&](const QTemporaryDir &dir) {
      PureNativeCampaignOptions opt;
      opt.assetsRoot = assetsRoot;
      opt.saveDir = dir.path().toStdString();
      opt.enableAudio = false;
      opt.silentAudio = true;
      opt.smokeTest = false;
      return opt;
    };

    PureNativeCampaignWindow host(makeOptions(hostSaveDir));
    PureNativeCampaignWindow guest(makeOptions(guestSaveDir));
    PureNativeCampaignWindow spectator(makeOptions(specSaveDir));
    host.setMultiplayerLanDiscoveryPortForTests(kTestLanDiscPort);
    guest.setMultiplayerLanDiscoveryPortForTests(kTestLanDiscPort);
    spectator.setMultiplayerLanDiscoveryPortForTests(kTestLanDiscPort);

    QString err;
    require(host.loadAssets(&err), "host loadAssets: " + err.toStdString());
    require(guest.loadAssets(&err), "guest loadAssets: " + err.toStdString());
    require(spectator.loadAssets(&err), "spectator loadAssets: " + err.toStdString());

    // 1. Host opens Create Multiplayer Game, configures 127.0.0.1 + ephemeral port + Relay, and submits.
    require(host.openMultiplayerCreate(&err), "host openMultiplayerCreate: " + err.toStdString());
    auto *bindCombo = mustFind<QComboBox>(&host, "mpCreateBindCombo");
    bindCombo->setCurrentIndex(1); // 127.0.0.1 (Localhost)
    auto *upnpCheck = mustFind<QCheckBox>(&host, "mpCreateUpnpCheck");
    require(!upnpCheck->isChecked(), "Auto UPnP auto-unchecked for 127.0.0.1 bind");
    auto *createPort = mustFind<QSpinBox>(&host, "mpCreatePortSpin");
    createPort->setValue(0); // ephemeral port
    auto *createRelay = mustFind<QLineEdit>(&host, "mpCreateRelayEdit");
    createRelay->setText(QStringLiteral("127.0.0.1:%1").arg(relay.listenPort()));

    MultiplayerSetupWidget::Form hostForm;
    hostForm.gameName = QStringLiteral("GUI E2E Arena");
    hostForm.userName = QStringLiteral("AliceHost");
    hostForm.transport = MultiplayerSetupWidget::Transport::TcpIp;
    require(host.multiplayerCreateSetupWidget()->setForm(hostForm), "host setForm");
    mustFind<QPushButton>(host.multiplayerCreateSetupWidget(), "multiplayerOk")->click();

    require(host.currentScreen() == PureNativeCampaignWindow::Screen::MultiplayerLobby,
            "host entered MultiplayerLobby");
    const std::uint16_t hostPort = host.multiplayerHostPort();
    require(hostPort != 0u, "host listening on ephemeral port");
    require(waitUntil([&]() { return !host.multiplayerRelayRoomCode().isEmpty(); }, 4000),
            "host received NAT relay room code in GUI");
    std::cout << "  [1/9] Host lobby open on port " << hostPort
              << " with relay room code " << host.multiplayerRelayRoomCode().toStdString() << "\n";

    // 2. Guest opens Join -> Browse LAN -> discovers Host's game -> selects it -> submits Join.
    require(guest.openMultiplayerJoin(&err), "guest openMultiplayerJoin: " + err.toStdString());
    mustFind<QPushButton>(&guest, "mpJoinBrowseLanButton")->click();
    require(guest.multiplayerGameBrowserWidget() != nullptr, "LAN browser opened");
    auto *lanList =
        mustFind<QListWidget>(guest.multiplayerGameBrowserWidget(), "multiplayerGameSelectionList");
    require(waitUntil([&]() {
                for (int r = 0; r < lanList->count(); ++r) {
                  if (lanList->item(r)->text().contains(QStringLiteral("GUI E2E Arena")))
                    return true;
                }
                return false;
              },
              5000),
            "Guest LAN browser discovered Host's game");
    for (int r = 0; r < lanList->count(); ++r) {
      if (lanList->item(r)->text().contains(QStringLiteral("GUI E2E Arena"))) {
        lanList->setCurrentRow(r);
        break;
      }
    }
    mustFind<QPushButton>(guest.multiplayerGameBrowserWidget(), "multiplayerGameSelectionOk")
        ->click();

    auto *joinPort = mustFind<QSpinBox>(&guest, "mpJoinPortSpin");
    require(std::uint16_t(joinPort->value()) == hostPort,
            "LAN browser populated Guest join port with Host port");

    MultiplayerSetupWidget::Form guestForm;
    guestForm.userName = QStringLiteral("BobGuest");
    guestForm.transport = MultiplayerSetupWidget::Transport::TcpIp;
    require(guest.multiplayerJoinSetupWidget()->setForm(guestForm), "guest setForm");
    mustFind<QPushButton>(guest.multiplayerJoinSetupWidget(), "multiplayerOk")->click();

    require(guest.currentScreen() == PureNativeCampaignWindow::Screen::MultiplayerLobby,
            "guest entered MultiplayerLobby");
    require(waitUntil([&]() {
                const auto hl = host.multiplayerHostLobbyWidget()->lobby();
                const auto gl = guest.multiplayerJoinLobbyWidget()->lobby();
                return hl.players[0].active && hl.players[1].active &&
                       hl.players[1].name == QStringLiteral("BobGuest") &&
                       gl.localSlot == 1 && gl.players[0].name == QStringLiteral("AliceHost") &&
                       gl.players[1].name == QStringLiteral("BobGuest");
              },
              5000),
            "Host & Guest lobbies synced both players");
    std::cout << "  [2/9] Guest discovered Host via LAN browser and joined Slot 2\n";

    // 3. Live debounced rule slider + team mode + team toggle + chat sync.
    auto *manaSlider =
        mustFind<QSlider>(host.multiplayerHostLobbyWidget(), "multiplayerLobbySlider1");
    manaSlider->setValue(180);
    auto *teamCombo = mustFind<QComboBox>(&host, "mpLobbyTeamCombo");
    teamCombo->setCurrentIndex(1); // Two Teams
    mustFind<QPushButton>(host.multiplayerHostLobbyWidget(), "multiplayerLobbyTeam1")->click();

    require(waitUntil([&]() {
                const auto hl = host.multiplayerHostLobbyWidget()->lobby();
                const auto gl = guest.multiplayerJoinLobbyWidget()->lobby();
                return gl.values[0] == 180 && gl.players[1].team == hl.players[1].team &&
                       gl.players[1].team >= 0;
              },
              5000),
            "Live Mana slider (180) and Team badge synced to Guest");

    // Guest clicks their own Team badge (multiplayerLobbyTeam1) to flip back to Team 2 so Alice (T1) and Bob (T2) are opponents!
    auto *guestTeamBtn =
        mustFind<QPushButton>(guest.multiplayerJoinLobbyWidget(), "multiplayerLobbyTeam1");
    require(guestTeamBtn->isEnabled(), "Guest can click their own Team badge in Two Teams mode");
    guestTeamBtn->click();
    require(waitUntil([&]() {
                const auto hl = host.multiplayerHostLobbyWidget()->lobby();
                const auto gl = guest.multiplayerJoinLobbyWidget()->lobby();
                return hl.players[0].team == 0 && hl.players[1].team == 1 &&
                       gl.players[0].team == 0 && gl.players[1].team == 1;
              },
              5000),
            "Guest self-toggled Team badge synced to Host & Guest (T1 vs T2)");

    auto *hostComposer =
        mustFind<QLineEdit>(host.multiplayerHostLobbyWidget(), "multiplayerLobbyComposer");
    hostComposer->setText(QStringLiteral("Welcome Bob"));
    QKeyEvent enterEv(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(hostComposer, &enterEv);
    auto *guestChat =
        mustFind<QPlainTextEdit>(guest.multiplayerJoinLobbyWidget(), "multiplayerLobbyChat");
    require(waitUntil([&]() {
                return guestChat->toPlainText().contains(QStringLiteral("Welcome Bob"));
              },
              4000),
            "Lobby chat synced from Host to Guest");
    std::cout << "  [3/9] Live lobby sliders, Team badges, and chat synced\n";

    // 4. Multiplayer Spellbox round-trip on Host and Guest.
    require(host.openMultiplayerSpellbox(&err), "host openMultiplayerSpellbox");
    mustFind<QPushButton>(host.spellboxWidget(), "spellboxOK")->click();
    require(host.currentScreen() == PureNativeCampaignWindow::Screen::MultiplayerLobby,
            "host returned from Spellbox to Lobby");
    require(guest.openMultiplayerSpellbox(&err), "guest openMultiplayerSpellbox");
    mustFind<QPushButton>(guest.spellboxWidget(), "spellboxOK")->click();
    require(guest.currentScreen() == PureNativeCampaignWindow::Screen::MultiplayerLobby,
            "guest returned from Spellbox to Lobby");
    std::cout << "  [4/9] Host & Guest Spellbox loadout round-trip complete\n";

    // 5. Guest Ready badge -> Host Start -> Both enter Battle and step lockstep ticks!
    mustFind<QPushButton>(guest.multiplayerJoinLobbyWidget(), "multiplayerLobbyStart")->click();
    require(waitUntil([&]() {
                return host.multiplayerHostLobbyWidget()->lobby().players[1].isReady;
              },
              4000),
            "Host lobby shows Guest [Ready] badge");

    mustFind<QPushButton>(host.multiplayerHostLobbyWidget(), "multiplayerLobbyStart")->click();
    require(waitUntil([&]() {
                return host.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
                       guest.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
                       host.battleWindow() != nullptr && guest.battleWindow() != nullptr;
              },
              8000),
            "Host & Guest launched into live Battle");

    initializeEmbeddedPureNativeBattleForTests(host.battleWindow());
    initializeEmbeddedPureNativeBattleForTests(guest.battleWindow());
    require(isEmbeddedPureNativeBattleReady(host.battleWindow()) &&
                isEmbeddedPureNativeBattleReady(guest.battleWindow()),
            "Host & Guest EncounterScenes initialized");

    const auto hostSum = inspectEmbeddedPureNativeBattleForTests(host.battleWindow());
    const auto guestSum = inspectEmbeddedPureNativeBattleForTests(guest.battleWindow());
    require(hostSum.wizardCount == 2u && guestSum.wizardCount == 2u,
            "Both battles spawned 2 wizards");
    require(hostSum.mana == 180u && guestSum.mana == 180u,
            "Synced 180 starting mana applied identically in both battles");

    auto pumpLockstepUntil = [&](const std::function<bool()> &done, int timeoutMs = 10000) {
      QElapsedTimer t;
      t.start();
      while (t.elapsed() < timeoutMs) {
        if (done())
          return true;
        if (host.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
            host.battleWindow() && isEmbeddedPureNativeBattleReady(host.battleWindow())) {
          (void)stepEmbeddedPureNativeBattleLockstepTickForTests(host.battleWindow());
        }
        if (guest.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
            guest.battleWindow() && isEmbeddedPureNativeBattleReady(guest.battleWindow())) {
          (void)stepEmbeddedPureNativeBattleLockstepTickForTests(guest.battleWindow());
        }
        if (spectator.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
            spectator.battleWindow() && isEmbeddedPureNativeBattleReady(spectator.battleWindow())) {
          (void)stepEmbeddedPureNativeBattleLockstepTickForTests(spectator.battleWindow());
        }
        QApplication::processEvents(QEventLoop::AllEvents, 5);
      }
      return done();
    };

    require(pumpLockstepUntil([&]() {
              return embeddedPureNativeBattleTick(host.battleWindow()) >= 12u &&
                     embeddedPureNativeBattleTick(guest.battleWindow()) >= 12u;
            }),
            "Host & Guest advanced 12 synchronized lockstep battle ticks");
    std::cout << "  [5/9] Real 2P GUI battle synced to tick "
              << embeddedPureNativeBattleTick(host.battleWindow()) << " (mana=180)\n";

    // 6. Window C drops in mid-battle as Live Spectator via Join bar's Spectate button!
    require(spectator.openMultiplayerJoin(&err), "spectator openMultiplayerJoin");
    mustFind<QLineEdit>(&spectator, "mpJoinHostEdit")->setText(QStringLiteral("127.0.0.1"));
    mustFind<QSpinBox>(&spectator, "mpJoinPortSpin")->setValue(int(hostPort));
    MultiplayerSetupWidget::Form specForm;
    specForm.userName = QStringLiteral("CarolObs");
    specForm.transport = MultiplayerSetupWidget::Transport::TcpIp;
    require(spectator.multiplayerJoinSetupWidget()->setForm(specForm), "spectator setForm");
    mustFind<QPushButton>(&spectator, "mpJoinSpectateButton")->click();

    require(pumpLockstepUntil([&]() {
              return spectator.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
                     spectator.battleWindow() != nullptr;
            }),
            "Spectator entered Battle screen on drop-in");
    initializeEmbeddedPureNativeBattleForTests(spectator.battleWindow());
    require(isEmbeddedPureNativeBattleSpectatorMode(spectator.battleWindow()),
            "Spectator battle window is in read-only spectator mode");

    require(pumpLockstepUntil([&]() {
              return embeddedPureNativeBattleTick(host.battleWindow()) >= 22u &&
                     embeddedPureNativeBattleTick(guest.battleWindow()) >= 22u &&
                     embeddedPureNativeBattleTick(spectator.battleWindow()) >= 22u &&
                     embeddedPureNativeBattleNetworkHudText(spectator.battleWindow())
                         .contains(QStringLiteral("SPECTATING"));
            }),
            "Spectator downloaded live EncounterScene snapshot and synced to tick 22");
    // 6a. Live Observer Scoreboard HUD & POV switching (All -> P1 -> P2 -> All + toggle).
    const QString obsBoardAll =
        embeddedPureNativeBattleObserverScoreboardText(spectator.battleWindow());
    require(obsBoardAll.contains(QStringLiteral("AliceHost")) &&
                obsBoardAll.contains(QStringLiteral("BobGuest")) &&
                obsBoardAll.contains(QStringLiteral("HP ")),
            "Live Spectator Observer Scoreboard shows both wizards with live HP/MP stats");
    cycleEmbeddedPureNativeBattlePerspectiveForTests(spectator.battleWindow());
    require(embeddedPureNativeBattleObserverOwner(spectator.battleWindow()) == std::optional<int>(0) &&
                embeddedPureNativeBattleObserverScoreboardText(spectator.battleWindow())
                    .contains(QStringLiteral("[POV] P1")),
            "Spectator cycled POV to P1 and scoreboard highlighted [POV] P1");
    setEmbeddedPureNativeBattlePerspectiveForTests(spectator.battleWindow(), 1, true);
    require(embeddedPureNativeBattleObserverOwner(spectator.battleWindow()) == std::optional<int>(1) &&
                embeddedPureNativeBattleRevealAllFow(spectator.battleWindow()) &&
                embeddedPureNativeBattleObserverScoreboardText(spectator.battleWindow())
                    .contains(QStringLiteral("[POV] P2")),
            "Spectator switched POV directly to P2 with Reveal Map");
    setEmbeddedPureNativeBattleObserverScoreboardVisibleForTests(spectator.battleWindow(), false);
    require(embeddedPureNativeBattleObserverScoreboardText(spectator.battleWindow()).isEmpty(),
            "Spectator toggled Observer Scoreboard off");
    setEmbeddedPureNativeBattleObserverScoreboardVisibleForTests(spectator.battleWindow(), true);
    setEmbeddedPureNativeBattlePerspectiveForTests(spectator.battleWindow(), std::nullopt, true);

    // 6b. Team Chat isolation + Allied Minimap Ping (Host is Team 1, Guest is Team 2, Spectator watches all).
    require(sendEmbeddedPureNativeBattleChatForTests(
                host.battleWindow(), QStringLiteral("T1 secret rally"), /*teamOnly=*/true),
            "Host sent team chat");
    require(triggerEmbeddedPureNativeBattleAllyPingForTests(host.battleWindow(), 12, 18, 0),
            "Host triggered allied minimap ping");
    require(pumpLockstepUntil([&]() {
              return embeddedPureNativeBattleTick(host.battleWindow()) >= 27u &&
                     embeddedPureNativeBattleTick(guest.battleWindow()) >= 27u &&
                     embeddedPureNativeBattleTick(spectator.battleWindow()) >= 27u &&
                     embeddedPureNativeBattleChatLogText(host.battleWindow())
                         .contains(QStringLiteral("[Allies] [AliceHost]: T1 secret rally")) &&
                     embeddedPureNativeBattleChatLogText(host.battleWindow())
                         .contains(QStringLiteral("signaled (12, 18)")) &&
                     embeddedPureNativeBattleChatLogText(spectator.battleWindow())
                         .contains(QStringLiteral("[Team 1] [AliceHost]: T1 secret rally")) &&
                     embeddedPureNativeBattleChatLogText(spectator.battleWindow())
                         .contains(QStringLiteral("[Team Ping] AliceHost signaled (12, 18)"));
            }),
            "Host & Spectator received Team 1 chat and allied minimap ping");
    require(embeddedPureNativeBattleMinimapPingCount(host.battleWindow()) >= 1u &&
                embeddedPureNativeBattleMinimapPingCount(spectator.battleWindow()) >= 1u,
            "Host & Spectator minimaps display active ally ping beacon");
    require(!embeddedPureNativeBattleChatLogText(guest.battleWindow())
                 .contains(QStringLiteral("T1 secret rally")) &&
                !embeddedPureNativeBattleChatLogText(guest.battleWindow())
                     .contains(QStringLiteral("signaled (12, 18)")) &&
                embeddedPureNativeBattleMinimapPingCount(guest.battleWindow()) == 0u,
            "Enemy Team 2 (Guest) received neither Team 1 chat nor Team 1 minimap ping");

    // 6c. Spectator chat & local /mutespec toggle!
    require(sendEmbeddedPureNativeBattleChatForTests(
                spectator.battleWindow(), QStringLiteral("gg crowd"), /*teamOnly=*/false),
            "Spectator sent chat");
    require(pumpLockstepUntil([&]() {
              return embeddedPureNativeBattleChatLogText(host.battleWindow())
                         .contains(QStringLiteral("[Spectator] [CarolObs]: gg crowd")) &&
                     embeddedPureNativeBattleChatLogText(guest.battleWindow())
                         .contains(QStringLiteral("[Spectator] [CarolObs]: gg crowd"));
            }),
            "Host & Guest received unmuted Spectator chat");
    require(sendEmbeddedPureNativeBattleChatForTests(
                host.battleWindow(), QStringLiteral("/mutespec"), /*teamOnly=*/false),
            "Host toggled /mutespec");
    require(sendEmbeddedPureNativeBattleChatForTests(
                spectator.battleWindow(), QStringLiteral("hidden from host"), /*teamOnly=*/false),
            "Spectator sent second chat");
    require(pumpLockstepUntil([&]() {
              return embeddedPureNativeBattleChatLogText(guest.battleWindow())
                  .contains(QStringLiteral("[Spectator] [CarolObs]: hidden from host"));
            }),
            "Unmuted Guest received second Spectator chat");
    require(!embeddedPureNativeBattleChatLogText(host.battleWindow())
                 .contains(QStringLiteral("hidden from host")),
            "Host locally muted Spectator chat via /mutespec");
    std::cout << "  [6/9] Live Spectator + Team Chat + Allied Ping + /mutespec verified\n";

    // 7. Guest disconnects mid-battle -> Host AI takes over -> Guest reconnects & reclaims wizard!
    require(guest.openQuickBattleMenu(&err), "guest left battle (disconnect)");
    require(pumpLockstepUntil([&]() {
              return embeddedPureNativeBattleTick(host.battleWindow()) >= 34u &&
                     embeddedPureNativeBattleTick(spectator.battleWindow()) >= 34u &&
                     embeddedPureNativeBattleChatLogText(host.battleWindow())
                         .contains(QStringLiteral("AI has taken control"));
            }),
            "Host detected Guest drop, handed wizard to AI, and kept ticking with Spectator");

    // Guest rejoins with same wizard name ("BobGuest") -> snapshot catch-up -> reclaim!
    require(guest.openMultiplayerJoin(&err), "guest openMultiplayerJoin for reconnect");
    mustFind<QLineEdit>(&guest, "mpJoinHostEdit")->setText(QStringLiteral("127.0.0.1"));
    mustFind<QSpinBox>(&guest, "mpJoinPortSpin")->setValue(int(hostPort));
    require(guest.multiplayerJoinSetupWidget()->setForm(guestForm), "guest reconnect setForm");
    mustFind<QPushButton>(guest.multiplayerJoinSetupWidget(), "multiplayerOk")->click();

    require(pumpLockstepUntil([&]() {
              return guest.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
                     guest.battleWindow() != nullptr;
            }),
            "Guest re-entered Battle screen on mid-game reconnect");
    initializeEmbeddedPureNativeBattleForTests(guest.battleWindow());

    require(pumpLockstepUntil([&]() {
              return embeddedPureNativeBattleTick(host.battleWindow()) >= 42u &&
                     embeddedPureNativeBattleTick(guest.battleWindow()) >= 42u &&
                     embeddedPureNativeBattleTick(spectator.battleWindow()) >= 42u &&
                     embeddedPureNativeBattleChatLogText(host.battleWindow())
                         .contains(QStringLiteral("reclaimed control from AI"));
            }),
            "Guest caught up via compressed snapshot, reclaimed wizard from AI, and synced to tick 42");
    std::cout << "  [7/9] Guest disconnected (AI takeover) and reconnected/reclaimed at tick "
              << embeddedPureNativeBattleTick(guest.battleWindow()) << "\n";

    // 8. Save recorded multiplayer replay -> Finish battle -> Scoreboard -> Rematch Lobby!
    std::filesystem::create_directories(host.replaysDir());
    const std::filesystem::path mpReplayPath = host.replaysDir() / "mp-e2e-match.mnr";
    const std::size_t recordedInputs =
        embeddedPureNativeBattleRecordedReplayInputCount(host.battleWindow());
    require(recordedInputs >= 2u,
            "Host multiplayer replay recorded AI takeover & reclaim lockstep commands");
    require(saveEmbeddedPureNativeBattleReplay(host.battleWindow(), mpReplayPath),
            "Host saved multiplayer replay file");

    const std::uint32_t endTick = embeddedPureNativeBattleTick(host.battleWindow());
    host.finishActiveBattle(true, endTick);
    guest.finishActiveBattle(false, endTick);
    require(host.currentScreen() == PureNativeCampaignWindow::Screen::QuickBattleResult &&
                guest.currentScreen() == PureNativeCampaignWindow::Screen::QuickBattleResult,
            "Host & Guest entered QuickBattleResult scoreboard");

    host.returnToMultiplayerLobby();
    require(host.currentScreen() == PureNativeCampaignWindow::Screen::MultiplayerLobby,
            "Host returned to MultiplayerLobby for rematch");
    require(waitUntil([&]() {
                return guest.currentScreen() == PureNativeCampaignWindow::Screen::MultiplayerLobby;
              },
              4000),
            "Guest automatically returned to MultiplayerLobby on Host rematch");
    std::cout << "  [8/9] Battle finished -> Scoreboard -> Rematch lobby verified!\n";

    // 9. In-Game Replay Browser (Multiplayer filter + Details) & Deterministic Playback!
    require(host.openReplayBrowser(&err),
            "Host opened in-game Replay Browser: " + err.toStdString());
    require(host.currentScreen() == PureNativeCampaignWindow::Screen::Replays,
            "Host transitioned to Replays browser screen");
    auto *typeCombo = mustFind<QComboBox>(&host, "replayBrowserTypeCombo");
    typeCombo->setCurrentIndex(2); // Multiplayer (2-8P)
    auto *replayList = host.replayBrowserListWidget();
    require(replayList != nullptr && replayList->count() >= 1,
            "Replay Browser lists saved multiplayer replay under Multiplayer filter");
    require(replayList->item(0)->text().contains(QStringLiteral("[2P MP]")),
            "Replay Browser row displays [2P MP] badge");
    const QString detail = host.replayBrowserDetailText();
    require(detail.contains(QStringLiteral("AliceHost")) &&
                detail.contains(QStringLiteral("BobGuest")) &&
                detail.contains(QStringLiteral("KiB")),
            "Replay Browser detail panel displays player roster & file metadata");

    require(host.watchReplay(mpReplayPath, &err),
            "Host opened saved multiplayer replay: " + err.toStdString());
    require(host.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
                host.battleWindow() != nullptr,
            "Host entered Battle Replay Viewer");
    initializeEmbeddedPureNativeBattleForTests(host.battleWindow());
    require(isEmbeddedPureNativeBattleReplayMode(host.battleWindow()),
            "Multiplayer replay opened in Replay Viewer mode");
    require(seekEmbeddedPureNativeBattleReplay(host.battleWindow(), endTick),
            "Multiplayer replay fast-forwarded to finalTick");
    require(isEmbeddedPureNativeBattleReplayFinalHashVerified(host.battleWindow()),
            "Multiplayer replay final state hash verified byte-identical!");
    std::cout << "  [9/9] Replay Browser + Multiplayer replay playback (" << recordedInputs
              << " recorded lockstep cmds, " << endTick
              << " ticks) verified byte-identical final hash!\n";
    std::cout << "pure-native-mp-gui-e2e-test: ALL 9 END-TO-END GUI STAGES PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << e.what() << "\n";
    return 1;
  }
}
