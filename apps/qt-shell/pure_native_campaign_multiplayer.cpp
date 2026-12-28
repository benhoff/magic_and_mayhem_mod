#include "pure_native_campaign.hpp"
#include "pure_native_campaign_internal.hpp"
#include "../lockstep-net/lan_discovery.hpp"
#include "../lockstep-net/lockstep_transport.hpp"
#include "../lockstep-net/nat_port_mapper.hpp"
#include "../lockstep-net/relay_server.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkInterface>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <filesystem>
#include <fstream>

using namespace mnm::shell::campaign_detail;

namespace {
constexpr std::uint16_t kDefaultMpTcpPort = 27960u;
constexpr int kMpLobbyProtocolVersion = 3;

QString detectLanIpv4Address() {
  for (const QHostAddress &addr : QNetworkInterface::allAddresses()) {
    if (addr.protocol() == QAbstractSocket::IPv4Protocol && !addr.isLoopback())
      return addr.toString();
  }
  return QStringLiteral("127.0.0.1");
}

std::uint64_t fnv1a64Update(std::uint64_t h, const void *data, std::size_t size) {
  const auto *bytes = static_cast<const std::uint8_t *>(data);
  for (std::size_t i = 0; i < size; ++i) {
    h ^= bytes[i];
    h *= 1099511628211ULL;
  }
  return h;
}

std::uint64_t fnv1a64File(std::uint64_t h, const std::filesystem::path &path) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return h;
  char buf[4096];
  while (in.good()) {
    in.read(buf, sizeof(buf));
    const auto n = in.gcount();
    if (n > 0)
      h = fnv1a64Update(h, buf, static_cast<std::size_t>(n));
  }
  return h;
}

QString computeMultiplayerMapChecksum(const QString &mapId,
                                      const std::vector<mnm::shell::QuickBattleMapEntry> &maps,
                                      const std::filesystem::path &assetsRoot, bool sp1Balance) {
  std::uint64_t h = 14695981039346656037ULL;
  const QByteArray idUtf8 = mapId.toUtf8();
  h = fnv1a64Update(h, idUtf8.constData(), static_cast<std::size_t>(idUtf8.size()));
  const std::uint8_t sp1Byte = sp1Balance ? 1u : 0u;
  h = fnv1a64Update(h, &sp1Byte, 1u);

  const mnm::shell::QuickBattleMapEntry *entry = nullptr;
  for (const auto &m : maps) {
    if (m.id == mapId) {
      entry = &m;
      break;
    }
  }
  if (entry) {
    const std::string tag =
        entry->realm.toStdString() + "|" + entry->section.toStdString() + "|" +
        (entry->multiplayerRegionId ? std::to_string(*entry->multiplayerRegionId) : std::string{});
    h = fnv1a64Update(h, tag.data(), tag.size());
    std::error_code ec;
    if (entry->isMultiplayerMap && entry->multiplayerRegionId) {
      const auto mpCfg = assetsRoot / "Realms" / "Multiplayer" / "Multiplayer.cfg";
      if (std::filesystem::is_regular_file(mpCfg, ec))
        h = fnv1a64File(h, mpCfg);
    } else if (!entry->realm.isEmpty() && !entry->section.isEmpty()) {
      const auto sectionDir =
          assetsRoot / "Realms" / entry->realm.toStdString() / entry->section.toStdString();
      if (std::filesystem::is_directory(sectionDir, ec)) {
        std::vector<std::filesystem::path> files;
        for (const auto &de : std::filesystem::directory_iterator(sectionDir, ec)) {
          if (!de.is_regular_file())
            continue;
          const auto ext = de.path().extension().string();
          if (ext == ".mps" || ext == ".MPS" || ext == ".cfg" || ext == ".CFG")
            files.push_back(de.path());
        }
        std::sort(files.begin(), files.end());
        for (const auto &f : files)
          h = fnv1a64File(h, f);
      }
    }
  }
  return QString::number(qulonglong(h), 16).rightJustified(16, QLatin1Char('0'));
}

QString defaultPortraitName(int idx) {
  static constexpr const char *kNames[12] = {
      "Cornelius", "Initiate", "Adept",   "Druid",   "Sorceress", "Archmage",
      "Necromancer", "Overlord", "Warlock", "Elementalist", "Seer", "Sage"};
  return QString::fromLatin1(kNames[std::clamp(idx, 0, 11)]);
}

QString defaultColourName(int idx) {
  static constexpr const char *kNames[8] = {
      "Green", "Red", "Blue", "Purple", "Teal", "Orange", "Gold", "Silver"};
  return QString::fromLatin1(kNames[std::clamp(idx, 0, 7)]);
}

int defaultPortraitForSlot(int slot) {
  static constexpr int kDefaults[8] = {0, 7, 4, 9, 2, 5, 6, 11};
  return kDefaults[std::clamp(slot, 0, 7)];
}

int defaultColourForSlot(int slot) {
  static constexpr int kDefaults[8] = {2, 1, 0, 3, 4, 5, 6, 7};
  return kDefaults[std::clamp(slot, 0, 7)];
}

MultiplayerLobbyWidget::Player makeLobbyPlayer(const QString &name, int portraitIdx, int colourIdx,
                                               int handicap) {
  MultiplayerLobbyWidget::Player p;
  p.active = true;
  p.name = name.trimmed().isEmpty() ? QStringLiteral("Wizard") : name.trimmed();
  p.portraitIndex = std::clamp(portraitIdx, 0, 11);
  p.portraitId = QStringLiteral("portrait-%1").arg(p.portraitIndex);
  p.portraitText = defaultPortraitName(p.portraitIndex);
  p.colourIndex = std::clamp(colourIdx, 0, 7);
  p.colourId = QStringLiteral("colour-%1").arg(p.colourIndex);
  p.colourText = defaultColourName(p.colourIndex);
  p.handicap = std::clamp(handicap, 0, 50);
  return p;
}

QJsonArray encodeLoadoutCompact(const std::optional<std::array<int, 63>> &loadout) {
  QJsonArray pairs;
  if (!loadout)
    return pairs;
  for (int idx = 0; idx < 63; ++idx) {
    const int ing = (*loadout)[std::size_t(idx)];
    if (ing >= 0 && ing < 21) {
      pairs.append(idx);
      pairs.append(ing);
    }
  }
  return pairs;
}

std::optional<std::array<int, 63>> decodeLoadoutCompact(const QJsonArray &pairs) {
  if (pairs.size() < 2)
    return std::nullopt;
  std::array<int, 63> talismanSlots{};
  talismanSlots.fill(-1);
  bool any = false;
  for (int i = 0; i + 1 < pairs.size(); i += 2) {
    const int idx = pairs[i].toInt(-1);
    const int ing = pairs[i + 1].toInt(-1);
    if (idx >= 0 && idx < 63 && ing >= 0 && ing < 21) {
      talismanSlots[std::size_t(idx)] = ing;
      any = true;
    }
  }
  return any ? std::optional<std::array<int, 63>>(talismanSlots) : std::nullopt;
}
} // namespace

void PureNativeCampaignWindow::ensureMultiplayerLobbyBar() {
  if (mpLobbyBar_)
    return;
  mpLobbyBar_ = new QWidget(this);
  mpLobbyBar_->setObjectName(QStringLiteral("mpLobbyStatusBar"));
  auto *lay = new QHBoxLayout(mpLobbyBar_);
  lay->setContentsMargins(0, 0, 4, 0);
  lay->setSpacing(6);

  mpLobbyAiLabel_ = new QLabel(QStringLiteral("AI:"), mpLobbyBar_);
  mpLobbyAiLabel_->setStyleSheet(QStringLiteral("color:#e6d5b2; font-size:11px;"));
  lay->addWidget(mpLobbyAiLabel_);

  mpLobbyAiSpin_ = new QSpinBox(mpLobbyBar_);
  mpLobbyAiSpin_->setObjectName(QStringLiteral("mpLobbyAiSpin"));
  mpLobbyAiSpin_->setRange(0, 7);
  mpLobbyAiSpin_->setValue(0);
  mpLobbyAiSpin_->setFocusPolicy(Qt::NoFocus);
  mpLobbyAiSpin_->setStyleSheet(QStringLiteral(
      "QSpinBox { background:#231b13; color:#fff2cc; border:1px solid #7d6236; padding:1px 4px; font-size:11px; }"));
  lay->addWidget(mpLobbyAiSpin_);
  connect(mpLobbyAiSpin_, qOverload<int>(&QSpinBox::valueChanged), this, [this](int count) {
    mpAiFillerCount_ = std::clamp(count, 0, 7);
    if (mpIsHost_ && mpHostLobby_) {
      syncMultiplayerAiSlots();
      broadcastMultiplayerLobbyState(QStringLiteral("sync"));
    }
  });

  mpLobbyTeamLabel_ = new QLabel(QStringLiteral("Teams:"), mpLobbyBar_);
  mpLobbyTeamLabel_->setStyleSheet(QStringLiteral("color:#e6d5b2; font-size:11px;"));
  lay->addWidget(mpLobbyTeamLabel_);

  mpLobbyTeamCombo_ = new QComboBox(mpLobbyBar_);
  mpLobbyTeamCombo_->setObjectName(QStringLiteral("mpLobbyTeamCombo"));
  mpLobbyTeamCombo_->addItem(QStringLiteral("Free-For-All"),
                             int(mnm::shell::QuickBattleTeamMode::FreeForAll));
  mpLobbyTeamCombo_->addItem(QStringLiteral("2 Teams (2v2 / 4v4)"),
                             int(mnm::shell::QuickBattleTeamMode::TwoTeams));
  mpLobbyTeamCombo_->setFocusPolicy(Qt::NoFocus);
  mpLobbyTeamCombo_->setStyleSheet(QStringLiteral(
      "QComboBox { background:#231b13; color:#fff2cc; border:1px solid #7d6236; padding:1px 6px; font-size:11px; }"));
  lay->addWidget(mpLobbyTeamCombo_);
  connect(mpLobbyTeamCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
    if (!mpLobbyTeamCombo_)
      return;
    mpTeamMode_ =
        static_cast<mnm::shell::QuickBattleTeamMode>(mpLobbyTeamCombo_->currentData().toInt());
    if (mpIsHost_ && mpHostLobby_) {
      refreshMultiplayerLobbyBadges();
      broadcastMultiplayerLobbyState(QStringLiteral("sync"));
    }
  });

  mpLobbyMuteSpecCheck_ = new QCheckBox(QStringLiteral("Mute Spec"), mpLobbyBar_);
  mpLobbyMuteSpecCheck_->setObjectName(QStringLiteral("mpLobbyMuteSpecCheck"));
  mpLobbyMuteSpecCheck_->setFocusPolicy(Qt::NoFocus);
  mpLobbyMuteSpecCheck_->setStyleSheet(QStringLiteral("color:#e6d5b2; font-size:11px;"));
  mpLobbyMuteSpecCheck_->setToolTip(
      QStringLiteral("Mute live spectator chat messages for all players in this session."));
  lay->addWidget(mpLobbyMuteSpecCheck_);
  connect(mpLobbyMuteSpecCheck_, &QCheckBox::toggled, this, [this](bool muted) {
    if (mpIsHost_ && mpHostServer_) {
      mpHostServer_->setSpectatorChatMuted(muted);
      statusBar()->showMessage(muted ? QStringLiteral("Spectator chat muted.")
                                     : QStringLiteral("Spectator chat unmuted."));
    }
  });

  mpLobbySpellboxButton_ = new QPushButton(QStringLiteral("Spellbox..."), mpLobbyBar_);
  mpLobbySpellboxButton_->setObjectName(QStringLiteral("mpLobbySpellboxButton"));
  mpLobbySpellboxButton_->setFocusPolicy(Qt::NoFocus);
  mpLobbySpellboxButton_->setToolTip(
      QStringLiteral("Draft your talisman loadout for this multiplayer match."));
  lay->addWidget(mpLobbySpellboxButton_);
  connect(mpLobbySpellboxButton_, &QPushButton::clicked, this, [this] {
    playUiSfx(UiSfx::Click);
    QString err;
    if (!openMultiplayerSpellbox(&err))
      statusBar()->showMessage(QStringLiteral("Multiplayer Spellbox failed: %1").arg(err));
  });

  mpLobbyBar_->setVisible(false);
  statusBar()->addPermanentWidget(mpLobbyBar_);
}

void PureNativeCampaignWindow::refreshMultiplayerLobbyBadges() {
  if (!mpIsHost_ || !mpHostLobby_)
    return;
  auto lobby = mpHostLobby_->lobby();
  for (int s = 0; s < MultiplayerLobbyWidget::kMaxPlayers; ++s) {
    auto &pl = lobby.players[s];
    if (!pl.active) {
      pl.isAi = false;
      pl.isReady = false;
      pl.team = -1;
      continue;
    }
    const bool human = mpHumanSlots_[std::size_t(s)] || (s == 0);
    pl.isAi = !human;
    pl.isReady = human && (s > 0) && (mpReadyPeers_.count(static_cast<std::uint8_t>(s + 1)) != 0u);
    pl.team = (mpTeamMode_ == mnm::shell::QuickBattleTeamMode::TwoTeams)
                  ? (mpSlotTeams_[std::size_t(s)] % 2)
                  : -1;
  }
  mpHostLobby_->setLobby(lobby);
  mpStartLobby_ = lobby;
}

void PureNativeCampaignWindow::scheduleMultiplayerLobbySync() {
  if (!mpIsHost_ || !mpHostServer_ || !mpHostLobby_ || screen_ != Screen::MultiplayerLobby)
    return;
  if (!mpSyncDebounceTimer_) {
    mpSyncDebounceTimer_ = new QTimer(this);
    mpSyncDebounceTimer_->setSingleShot(true);
    connect(mpSyncDebounceTimer_, &QTimer::timeout, this, [this] {
      if (mpIsHost_ && mpHostServer_ && mpHostLobby_ && screen_ == Screen::MultiplayerLobby) {
        mpStartLobby_ = mpHostLobby_->lobby();
        broadcastMultiplayerLobbyState(QStringLiteral("sync"));
      }
    });
  }
  mpSyncDebounceTimer_->start(120);
}

void PureNativeCampaignWindow::syncMultiplayerAiSlots() {
  if (!mpIsHost_ || !mpHostLobby_)
    return;
  auto lobby = mpHostLobby_->lobby();
  int aiPlaced = 0;
  int aiOrdinal = 1;
  for (int s = 1; s < MultiplayerLobbyWidget::kMaxPlayers; ++s) {
    if (mpHumanSlots_[std::size_t(s)])
      continue;
    if (aiPlaced < mpAiFillerCount_) {
      const QString aiName = QStringLiteral("AI Wizard %1").arg(aiOrdinal++);
      const int prevPortrait =
          lobby.players[s].active ? lobby.players[s].portraitIndex : defaultPortraitForSlot(s);
      const int prevColour =
          lobby.players[s].active ? lobby.players[s].colourIndex : defaultColourForSlot(s);
      const int prevHandicap = lobby.players[s].active ? lobby.players[s].handicap : 0;
      lobby.players[s] = makeLobbyPlayer(aiName, prevPortrait, prevColour, prevHandicap);
      ++aiPlaced;
    } else {
      lobby.players[s] = MultiplayerLobbyWidget::Player{};
    }
  }
  mpHostLobby_->setLobby(lobby);
  refreshMultiplayerLobbyBadges();
}

bool PureNativeCampaignWindow::openQuickBattleMenu(QString *error) {
  stopActiveCutscene();
  teardownActiveBattle();
  teardownMultiplayerSession();
  if (!quickBattleMenu_) {
    quickBattleMenu_ = new QuickBattleMenuWidget(stack_);
    stack_->addWidget(quickBattleMenu_);
    connect(quickBattleMenu_, &QuickBattleMenuWidget::actionRequested, this,
            [this](QuickBattleMenuWidget::Action action) {
              playUiSfx(UiSfx::Click);
              QString err;
              switch (action) {
              case QuickBattleMenuWidget::Action::CreateMultiplayer:
                if (!openMultiplayerCreate(&err))
                  statusBar()->showMessage(
                      QStringLiteral("Create Multiplayer failed: %1").arg(err));
                break;
              case QuickBattleMenuWidget::Action::JoinMultiplayer:
                if (!openMultiplayerJoin(&err))
                  statusBar()->showMessage(QStringLiteral("Join Multiplayer failed: %1").arg(err));
                break;
              case QuickBattleMenuWidget::Action::CreateSinglePlayer:
                if (!openQuickBattleSetup(&err))
                  statusBar()->showMessage(
                      QStringLiteral("Quick Battle setup failed: %1").arg(err));
                break;
              case QuickBattleMenuWidget::Action::Cancel:
                showMainMenu();
                break;
              }
            });
  }
  if (!quickBattleMenu_->loadAssets(assetsRootQt_, error))
    return false;
  setActiveScreen(Screen::QuickBattleMenu, quickBattleMenu_,
                  QStringLiteral("Magic & Mayhem • Quick Battle"));
  quickBattleMenu_->focusFirstAction();
  statusBar()->showMessage(
      QStringLiteral("Choose Create Multiplayer Game, Join Multiplayer Game, or Single Player Battle."));
  return true;
}

void PureNativeCampaignWindow::teardownMultiplayerSession() {
  mpSelectingMap_ = false;
  multiplayerActive_ = false;
  mpSpectatorMode_ = false;
  mpGuestReady_ = false;
  spellboxMultiplayerMode_ = false;
  mpRelayRoomCode_.clear();
  if (mpSpellboxCountdownTimer_)
    mpSpellboxCountdownTimer_->stop();
  if (mpSyncDebounceTimer_)
    mpSyncDebounceTimer_->stop();
  if (mpGuestPrefDebounceTimer_)
    mpGuestPrefDebounceTimer_->stop();
  if (mpRelayGuestBridge_) {
    mpRelayGuestBridge_->disconnect(this);
    mpRelayGuestBridge_->stop();
    mpRelayGuestBridge_.reset();
  }
  if (mpRelayHostBridge_) {
    mpRelayHostBridge_->disconnect(this);
    mpRelayHostBridge_->stop();
    mpRelayHostBridge_.reset();
  }
  if (mpNatMapper_) {
    mpNatMapper_->disconnect(this);
    mpNatMapper_->unmapAll();
    mpNatMapper_.reset();
  }
  if (mpLanBroadcaster_) {
    mpLanBroadcaster_->stop();
    mpLanBroadcaster_.reset();
  }
  if (mpLanBrowser_) {
    mpLanBrowser_->stop();
    mpLanBrowser_.reset();
  }
  mpDiscoveredGames_.clear();
  mpLocalSlot_ = 0;
  mpHumanSlots_.fill(false);
  mpReadyPeers_.clear();
  mpAiFillerCount_ = 0;
  mpTeamMode_ = mnm::shell::QuickBattleTeamMode::FreeForAll;
  mpSlotTeams_ = {0, 1, 0, 1, 0, 1, 0, 1};
  for (auto &lo : mpWizardLoadouts_)
    lo.reset();
  mpDelayFrames_ = mnm::game::kPe32DefaultLanDelayFrames;
  mpHandshakeMismatchReason_.clear();
  if (mpLobbyAiSpin_) {
    mpLobbyAiSpin_->blockSignals(true);
    mpLobbyAiSpin_->setValue(0);
    mpLobbyAiSpin_->blockSignals(false);
  }
  if (mpLobbyTeamCombo_) {
    mpLobbyTeamCombo_->blockSignals(true);
    mpLobbyTeamCombo_->setCurrentIndex(0);
    mpLobbyTeamCombo_->blockSignals(false);
  }
  if (mpLobbyMuteSpecCheck_) {
    mpLobbyMuteSpecCheck_->blockSignals(true);
    mpLobbyMuteSpecCheck_->setChecked(false);
    mpLobbyMuteSpecCheck_->blockSignals(false);
  }
  if (mpPeerClient_) {
    if (mpPeerClient_->isConnected())
      mpPeerClient_->sendDisconnect(0u);
    mpPeerClient_->disconnect(this);
    mpPeerClient_->disconnectFromHost();
    mpPeerClient_.reset();
  }
  if (mpHostServer_) {
    mpHostServer_->disconnect(this);
    mpHostServer_->stop();
    mpHostServer_.reset();
  }
}

std::uint16_t PureNativeCampaignWindow::multiplayerHostPort() const {
  return mpHostServer_ ? mpHostServer_->listenPort() : 0u;
}

void PureNativeCampaignWindow::refreshMultiplayerLanBeacon() {
  if (!mpIsHost_ || !mpHostServer_ || !mpHostServer_->isListening() || !mpHostLobby_)
    return;
  const bool inBattle = (screen_ == Screen::Battle) || mpHostServer_->host().sessionStarted();
  const int rejoinable = static_cast<int>(mpHostServer_->host().droppedMatchPeerCount());
  const bool spectatable = inBattle && mpHostServer_->host().activePeerCount() > 0u;
  if (inBattle && !spectatable && rejoinable <= 0) {
    if (mpLanBroadcaster_)
      mpLanBroadcaster_->stop();
    return;
  }
  if (!mpLanBroadcaster_)
    mpLanBroadcaster_ = std::make_unique<mnm::net::QtLanDiscoveryBroadcaster>(this);
  if (!mpLanBroadcaster_->isActive())
    (void)mpLanBroadcaster_->start(mpLanDiscoveryPort_);
  const auto lobby = inBattle ? mpStartLobby_ : mpHostLobby_->lobby();
  int humans = 0;
  for (bool h : mpHumanSlots_) {
    if (h)
      ++humans;
  }
  mnm::net::LanDiscoveredGame info;
  info.id = QStringLiteral("host-%1-%2").arg(mpHostServer_->listenPort()).arg(lobby.gameName);
  info.port = mpHostServer_->listenPort();
  info.gameName = lobby.gameName;
  info.mapName = lobby.mapName;
  info.currentPlayers = std::max(1, humans);
  info.maxPlayers = MultiplayerLobbyWidget::kMaxPlayers;
  info.protocolVersion = kMpLobbyProtocolVersion;
  info.sp1Balance = nativeOptions_.sp1Balance;
  info.dedicated = false;
  info.passwordRequired = mpHostServer_->isPasswordRequired();
  info.inProgress = inBattle;
  info.rejoinableSlots = inBattle ? rejoinable : 0;
  info.spectatable = spectatable;
  mpLanBroadcaster_->setBeaconInfo(std::move(info));
}

bool PureNativeCampaignWindow::openMultiplayerLanBrowser(QString *error) {
  if (!mpGameBrowser_) {
    mpGameBrowser_ = new MultiplayerGameSelectionWidget(stack_);
    stack_->addWidget(mpGameBrowser_);
    connect(mpGameBrowser_, &MultiplayerGameSelectionWidget::cancelled, this, [this] {
      playUiSfx(UiSfx::Click);
      if (mpLanBrowser_)
        mpLanBrowser_->stop();
      if (mpJoinContainer_) {
        setActiveScreen(Screen::MultiplayerSetup, mpJoinContainer_,
                        QStringLiteral("Magic & Mayhem • Join Multiplayer Game"));
        if (mpJoinSetup_)
          mpJoinSetup_->focusFirstField();
      } else {
        QString err;
        if (!openQuickBattleMenu(&err))
          showMainMenu();
      }
    });
    connect(mpGameBrowser_, &MultiplayerGameSelectionWidget::sessionSelected, this,
            [this](const QString &id) {
              playUiSfx(UiSfx::RegionSelect);
              if (mpLanBrowser_)
                mpLanBrowser_->stop();
              for (const auto &g : mpDiscoveredGames_) {
                if (g.id == id) {
                  if (mpJoinHostEdit_)
                    mpJoinHostEdit_->setText(g.hostAddress.toString());
                  if (mpJoinPortSpin_)
                    mpJoinPortSpin_->setValue(int(g.port));
                  statusBar()->showMessage(
                      (g.inProgress && g.rejoinableSlots > 0 && g.spectatable)
                          ? QStringLiteral("Selected in-progress game '%1' at %2:%3 — click OK to rejoin or Spectate to watch live.")
                                .arg(g.gameName, g.hostAddress.toString())
                                .arg(g.port)
                          : (g.inProgress && g.spectatable)
                                ? QStringLiteral("Selected live game '%1' at %2:%3 — click Spectate to watch live!")
                                      .arg(g.gameName, g.hostAddress.toString())
                                      .arg(g.port)
                                : (g.inProgress && g.rejoinableSlots > 0)
                                      ? QStringLiteral("Selected in-progress game '%1' at %2:%3 — enter your original wizard name and click OK to rejoin!")
                                            .arg(g.gameName, g.hostAddress.toString())
                                            .arg(g.port)
                                      : QStringLiteral("Selected LAN game '%1' at %2:%3 — click OK to join.")
                                            .arg(g.gameName, g.hostAddress.toString())
                                            .arg(g.port));
                  break;
                }
              }
              if (mpJoinContainer_) {
                setActiveScreen(Screen::MultiplayerSetup, mpJoinContainer_,
                                QStringLiteral("Magic & Mayhem • Join Multiplayer Game"));
                if (mpJoinSetup_)
                  mpJoinSetup_->focusFirstField();
              }
            });
  }
  if (!mpGameBrowser_->loadAssets(assetsRootQt_, error))
    return false;
  mpDiscoveredGames_.clear();
  (void)mpGameBrowser_->setSessions({});

  if (!mpLanBrowser_) {
    mpLanBrowser_ = std::make_unique<mnm::net::QtLanDiscoveryBrowser>(this);
    connect(mpLanBrowser_.get(), &mnm::net::QtLanDiscoveryBrowser::gamesChanged, this,
            [this](const QVector<mnm::net::LanDiscoveredGame> &games) {
              mpDiscoveredGames_ = games;
              if (!mpGameBrowser_)
                return;
              QVector<MultiplayerGameSelectionWidget::Session> rows;
              rows.reserve(games.size());
              for (const auto &g : games) {
                rows.push_back({g.id, g.displayLabel()});
              }
              (void)mpGameBrowser_->setSessions(rows, mpGameBrowser_->selectedSessionId());
              statusBar()->showMessage(
                  games.isEmpty()
                      ? QStringLiteral("Scanning LAN (UDP %1) — no games found yet...")
                            .arg(mnm::net::kDefaultLanDiscoveryPort)
                      : QStringLiteral("Found %1 LAN game(s). Select one and click OK.")
                            .arg(games.size()));
            });
  }
  (void)mpLanBrowser_->start(mpLanDiscoveryPort_);

  setActiveScreen(Screen::MultiplayerSetup, mpGameBrowser_,
                  QStringLiteral("Magic & Mayhem • Browse LAN Games"));
  mpGameBrowser_->focusSelection();
  statusBar()->showMessage(
      QStringLiteral("Scanning local network for hosted & dedicated lobbies (UDP %1)...")
          .arg(mpLanDiscoveryPort_));
  return true;
}

bool PureNativeCampaignWindow::openMultiplayerCreate(QString *error) {
  stopActiveCutscene();
  teardownActiveBattle();
  teardownMultiplayerSession();
  ensureMultiplayerLobbyBar();

  if (!mpCreateContainer_) {
    mpCreateContainer_ = new QWidget(stack_);
    auto *root = new QVBoxLayout(mpCreateContainer_);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *bar = new QWidget(mpCreateContainer_);
    bar->setObjectName(QStringLiteral("mpCreateNetBar"));
    bar->setStyleSheet(QStringLiteral(
        "QWidget#mpCreateNetBar { background: #18130d; border-bottom: 1px solid #6b5638; }"
        "QLabel, QCheckBox { color: #f1e3c4; font-size: 12px; }"
        "QSpinBox, QComboBox, QLineEdit { background: #261d14; color: #fff5d6; border: 1px solid #8f7449; padding: 2px 6px; }"));
    auto *barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(10, 5, 10, 5);
    barLayout->setSpacing(8);
    barLayout->addWidget(new QLabel(QStringLiteral("Port:"), bar));
    mpCreatePortSpin_ = new QSpinBox(bar);
    mpCreatePortSpin_->setObjectName(QStringLiteral("mpCreatePortSpin"));
    mpCreatePortSpin_->setRange(0, 65535);
    mpCreatePortSpin_->setValue(int(kDefaultMpTcpPort));
    barLayout->addWidget(mpCreatePortSpin_);
    barLayout->addWidget(new QLabel(QStringLiteral("Bind:"), bar));
    mpCreateBindCombo_ = new QComboBox(bar);
    mpCreateBindCombo_->setObjectName(QStringLiteral("mpCreateBindCombo"));
    mpCreateBindCombo_->addItem(QStringLiteral("0.0.0.0 (LAN / All)"), QStringLiteral("0.0.0.0"));
    mpCreateBindCombo_->addItem(QStringLiteral("127.0.0.1 (Localhost)"),
                                QStringLiteral("127.0.0.1"));
    barLayout->addWidget(mpCreateBindCombo_);
    mpCreateUpnpCheck_ = new QCheckBox(QStringLiteral("Auto UPnP"), bar);
    mpCreateUpnpCheck_->setObjectName(QStringLiteral("mpCreateUpnpCheck"));
    mpCreateUpnpCheck_->setChecked(true);
    mpCreateUpnpCheck_->setToolTip(
        QStringLiteral("Automatically map TCP+UDP ports via UPnP IGD or NAT-PMP when hosting on 0.0.0.0."));
    barLayout->addWidget(mpCreateUpnpCheck_);
    connect(mpCreateBindCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
      if (!mpCreateBindCombo_ || !mpCreateUpnpCheck_)
        return;
      const bool isLocal = (mpCreateBindCombo_->currentData().toString() == QStringLiteral("127.0.0.1"));
      mpCreateUpnpCheck_->setChecked(!isLocal);
    });
    barLayout->addWidget(new QLabel(QStringLiteral("Relay:"), bar));
    mpCreateRelayEdit_ = new QLineEdit(bar);
    mpCreateRelayEdit_->setObjectName(QStringLiteral("mpCreateRelayEdit"));
    mpCreateRelayEdit_->setPlaceholderText(QStringLiteral("host:port (optional)"));
    mpCreateRelayEdit_->setMaximumWidth(145);
    mpCreateRelayEdit_->setToolTip(
        QStringLiteral("Optional mnm-relay-server address to generate a room code for players behind strict NAT."));
    barLayout->addWidget(mpCreateRelayEdit_);
    barLayout->addWidget(new QLabel(QStringLiteral("Password:"), bar));
    mpCreatePasswordEdit_ = new QLineEdit(bar);
    mpCreatePasswordEdit_->setObjectName(QStringLiteral("mpCreatePasswordEdit"));
    mpCreatePasswordEdit_->setEchoMode(QLineEdit::Password);
    mpCreatePasswordEdit_->setPlaceholderText(QStringLiteral("optional"));
    mpCreatePasswordEdit_->setMaximumWidth(100);
    mpCreatePasswordEdit_->setToolTip(
        QStringLiteral("Optional room password required for guests and spectators to join."));
    barLayout->addWidget(mpCreatePasswordEdit_);
    barLayout->addWidget(
        new QLabel(QStringLiteral("LAN: %1").arg(detectLanIpv4Address()), bar));
    barLayout->addStretch(1);
    root->addWidget(bar);

    mpCreateSetup_ = new MultiplayerSetupWidget(MultiplayerSetupWidget::Mode::Create,
                                                mpCreateContainer_);
    root->addWidget(mpCreateSetup_, 1);
    stack_->addWidget(mpCreateContainer_);

    connect(mpCreateSetup_, &MultiplayerSetupWidget::cancelled, this, [this] {
      playUiSfx(UiSfx::Click);
      QString err;
      if (!openQuickBattleMenu(&err))
        showMainMenu();
    });

    connect(mpCreateSetup_, &MultiplayerSetupWidget::requestSubmitted, this,
            [this](const MultiplayerSetupWidget::Request &req) {
              playUiSfx(UiSfx::RegionSelect);
              teardownMultiplayerSession();
              mpIsHost_ = true;
              mpLocalSlot_ = 0;
              mpHumanSlots_[0] = true;
              const auto port = std::uint16_t(mpCreatePortSpin_ ? mpCreatePortSpin_->value()
                                                                : kDefaultMpTcpPort);
              const QString bindChoice = mpCreateBindCombo_
                                             ? mpCreateBindCombo_->currentData().toString()
                                             : QStringLiteral("0.0.0.0");
              const QHostAddress bindAddr =
                  (bindChoice == QStringLiteral("127.0.0.1")) ? QHostAddress::LocalHost
                                                              : QHostAddress::AnyIPv4;

              mpHostServer_ = std::make_unique<mnm::net::QtLockstepHostServer>(
                  mnm::net::LockstepNetMode::Hybrid, nullptr);
              const QString hostName =
                  req.userName.trimmed().isEmpty() ? QStringLiteral("Host") : req.userName.trimmed();
              const QString gameName = req.gameName.trimmed().isEmpty()
                                           ? QStringLiteral("Native Arena")
                                           : req.gameName.trimmed();
              mpHostServer_->expectPeerSlot(1u, hostName.toStdString());
              mpHostServer_->setDynamicSlotRange(2u, 8u);
              const QString hostPassword =
                  mpCreatePasswordEdit_ ? mpCreatePasswordEdit_->text().trimmed() : QString{};
              mpHostServer_->setRoomPassword(hostPassword);

              std::string netErr;
              if (!mpHostServer_->startListening(bindAddr, port, &netErr)) {
                statusBar()->showMessage(
                    QStringLiteral("Failed to host TCP lockstep on %1:%2: %3")
                        .arg(bindChoice)
                        .arg(port)
                        .arg(QString::fromStdString(netErr)));
                teardownMultiplayerSession();
                return;
              }
              const std::uint16_t boundPort = mpHostServer_->listenPort();

              if (!mpHostLobby_) {
                mpHostLobby_ = new MultiplayerLobbyWidget(MultiplayerLobbyWidget::Mode::Host, stack_);
                stack_->addWidget(mpHostLobby_);
                connect(mpHostLobby_, &MultiplayerLobbyWidget::cancelled, this, [this] {
                  playUiSfx(UiSfx::Click);
                  teardownMultiplayerSession();
                  QString err;
                  if (!openQuickBattleMenu(&err))
                    showMainMenu();
                });
                connect(mpHostLobby_, &MultiplayerLobbyWidget::mapRequested, this, [this] {
                  playUiSfx(UiSfx::Click);
                  mpSelectingMap_ = true;
                  QString err;
                  if (!openQuickBattleMapSelection(&err)) {
                    mpSelectingMap_ = false;
                    statusBar()->showMessage(QStringLiteral("Map Selection failed: %1").arg(err));
                  }
                });
                connect(mpHostLobby_, &MultiplayerLobbyWidget::chatRequested, this,
                        [this](const QString &text) {
                          if (!mpPeerClient_ || !mpPeerClient_->isConnected())
                            return;
                          const QString trimmed = text.trimmed();
                          if (trimmed.startsWith(QStringLiteral("/team "), Qt::CaseInsensitive)) {
                            mpPeerClient_->sendTeamChatMessage(trimmed.mid(6).trimmed().toStdString());
                          } else if (trimmed.startsWith(QStringLiteral("/t "), Qt::CaseInsensitive)) {
                            mpPeerClient_->sendTeamChatMessage(trimmed.mid(3).trimmed().toStdString());
                          } else {
                            mpPeerClient_->sendChatMessage(trimmed.toStdString());
                          }
                        });
                connect(mpHostLobby_, &MultiplayerLobbyWidget::playerChangeRequested, this,
                        [this](int slot) {
                          if (!mpHostLobby_ || slot < 0 ||
                              slot >= MultiplayerLobbyWidget::kMaxPlayers)
                            return;
                          auto lobby = mpHostLobby_->lobby();
                          if (!lobby.players[slot].active)
                            return;
                          if (slot != 0 && mpHumanSlots_[std::size_t(slot)])
                            return;
                          lobby.players[slot] = makeLobbyPlayer(
                              lobby.players[slot].name, (lobby.players[slot].portraitIndex + 1) % 12,
                              lobby.players[slot].colourIndex, lobby.players[slot].handicap);
                          mpHostLobby_->setLobby(lobby);
                          broadcastMultiplayerLobbyState(QStringLiteral("sync"));
                        });
                connect(mpHostLobby_, &MultiplayerLobbyWidget::colourChangeRequested, this,
                        [this](int slot) {
                          if (!mpHostLobby_ || slot < 0 ||
                              slot >= MultiplayerLobbyWidget::kMaxPlayers)
                            return;
                          auto lobby = mpHostLobby_->lobby();
                          if (!lobby.players[slot].active)
                            return;
                          if (slot != 0 && mpHumanSlots_[std::size_t(slot)])
                            return;
                          lobby.players[slot] = makeLobbyPlayer(
                              lobby.players[slot].name, lobby.players[slot].portraitIndex,
                              (lobby.players[slot].colourIndex + 1) % 8,
                              lobby.players[slot].handicap);
                          mpHostLobby_->setLobby(lobby);
                          broadcastMultiplayerLobbyState(QStringLiteral("sync"));
                        });
                connect(mpHostLobby_, &MultiplayerLobbyWidget::playerRemovalRequested, this,
                        [this](int slot) {
                          if (!mpHostLobby_ || !mpHostServer_ || slot <= 0 ||
                              slot >= MultiplayerLobbyWidget::kMaxPlayers)
                            return;
                          if (mpHumanSlots_[std::size_t(slot)]) {
                            (void)mpHostServer_->kickPeer(static_cast<std::uint8_t>(slot + 1),
                                                          "Removed by Host");
                            statusBar()->showMessage(
                                QStringLiteral("Removed player from slot %1.").arg(slot + 1));
                          } else if (mpAiFillerCount_ > 0) {
                            --mpAiFillerCount_;
                            if (mpLobbyAiSpin_) {
                              mpLobbyAiSpin_->blockSignals(true);
                              mpLobbyAiSpin_->setValue(mpAiFillerCount_);
                              mpLobbyAiSpin_->blockSignals(false);
                            }
                            syncMultiplayerAiSlots();
                            broadcastMultiplayerLobbyState(QStringLiteral("sync"));
                          }
                        });
                connect(mpHostLobby_, &MultiplayerLobbyWidget::teamChangeRequested, this,
                        [this](int slot) {
                          if (!mpIsHost_ || !mpHostLobby_ || slot < 0 ||
                              slot >= MultiplayerLobbyWidget::kMaxPlayers)
                            return;
                          mpSlotTeams_[std::size_t(slot)] =
                              1 - (mpSlotTeams_[std::size_t(slot)] % 2);
                          refreshMultiplayerLobbyBadges();
                          broadcastMultiplayerLobbyState(QStringLiteral("sync"));
                        });
                connect(mpHostLobby_, &MultiplayerLobbyWidget::ruleValueChanged, this,
                        [this](int, int) { scheduleMultiplayerLobbySync(); });
                connect(mpHostLobby_, &MultiplayerLobbyWidget::handicapChanged, this,
                        [this](int, int) { scheduleMultiplayerLobbySync(); });
                connect(mpHostLobby_, &MultiplayerLobbyWidget::startRequested, this,
                        [this](const MultiplayerLobbyWidget::Lobby &lobby) {
                          if (!mpHostServer_ || !mpPeerClient_ || !mpPeerClient_->isConnected())
                            return;
                          if (!mpHandshakeMismatchReason_.isEmpty()) {
                            statusBar()->showMessage(
                                QStringLiteral("Cannot start: %1").arg(mpHandshakeMismatchReason_));
                            return;
                          }
                          int activeCount = 0;
                          for (const auto &p : lobby.players) {
                            if (p.active)
                              ++activeCount;
                          }
                          if (activeCount < 2) {
                            statusBar()->showMessage(
                                QStringLiteral("Need at least 2 players (wait for a Guest or add an AI filler)."));
                            return;
                          }
                          mpDelayFrames_ = mnm::net::recommendedLockstepDelayFramesForRttMs(
                              mpHostServer_->maxPeerRttMs());
                          mpStartLobby_ = lobby;
                          broadcastMultiplayerLobbyState(QStringLiteral("start"));
                          for (int s = 0; s < MultiplayerLobbyWidget::kMaxPlayers; ++s) {
                            if (mpWizardLoadouts_[std::size_t(s)].has_value())
                              broadcastMultiplayerLoadout(s);
                          }
                          int waitingHumans = 0;
                          for (int s = 1; s < MultiplayerLobbyWidget::kMaxPlayers; ++s) {
                            if (mpHumanSlots_[std::size_t(s)] &&
                                mpReadyPeers_.count(static_cast<std::uint8_t>(s + 1)) == 0u) {
                              ++waitingHumans;
                            }
                          }
                          if (waitingHumans > 0) {
                            statusBar()->showMessage(
                                QStringLiteral("Host ready (delay %1t) — waiting for %2 Guest(s) to click Ready...")
                                    .arg(mpDelayFrames_)
                                    .arg(waitingHumans));
                          }
                          (void)mpPeerClient_->sendLobbyReady();
                        });
              }

              QString loadErr;
              if (!mpHostLobby_->loadAssets(assetsRootQt_, &loadErr)) {
                statusBar()->showMessage(QStringLiteral("Host lobby assets failed: %1").arg(loadErr));
                teardownMultiplayerSession();
                return;
              }
              mpHostLobby_->clearChat();

              MultiplayerLobbyWidget::Lobby initLobby;
              initLobby.sessionId = QStringLiteral("tcp-%1").arg(boundPort);
              initLobby.gameName = gameName;
              initLobby.localSlot = 0;
              initLobby.mapId = quickBattleConfig_.mapId;
              initLobby.mapName = quickBattleConfig_.mapName;
              initLobby.players[0] =
                  makeLobbyPlayer(hostName, defaultPortraitForSlot(0), defaultColourForSlot(0), 0);
              mpHostLobby_->setLobby(initLobby);
              if (uiConfig_)
                mpHostLobby_->applyQuickBattleDefaults(uiConfig_->quickBattle.multiplayer);
              mpStartLobby_ = mpHostLobby_->lobby();

              connect(mpHostServer_.get(), &mnm::net::QtLockstepHostServer::peerSessionSetup, this,
                      [this](quint8 peerSlot, const QString &peerName) {
                        if (peerSlot < 2u || peerSlot > 8u || !mpHostLobby_)
                          return;
                        const int slotIdx = int(peerSlot - 1u);
                        mpHumanSlots_[std::size_t(slotIdx)] = true;
                        mpReadyPeers_.erase(peerSlot);
                        auto lobby = mpHostLobby_->lobby();
                        lobby.players[slotIdx] = makeLobbyPlayer(
                            peerName, defaultPortraitForSlot(slotIdx),
                            defaultColourForSlot(slotIdx), 0);
                        mpHostLobby_->setLobby(lobby);
                        syncMultiplayerAiSlots();
                        broadcastMultiplayerLobbyState(QStringLiteral("sync"));
                        for (int s = 0; s < MultiplayerLobbyWidget::kMaxPlayers; ++s) {
                          if (mpWizardLoadouts_[std::size_t(s)].has_value())
                            broadcastMultiplayerLoadout(s);
                        }
                        statusBar()->showMessage(
                            QStringLiteral("Guest '%1' joined slot %2 on port %3.")
                                .arg(mpHostLobby_->lobby().players[slotIdx].name)
                                .arg(slotIdx + 1)
                                .arg(mpHostServer_->listenPort()));
                      });
              connect(mpHostServer_.get(), &mnm::net::QtLockstepHostServer::peerSessionControl, this,
                      [this](quint8 peerSlot, const QString &jsonText) {
                        if (peerSlot < 2u || peerSlot > 8u || !mpHostLobby_)
                          return;
                        const int slotIdx = int(peerSlot - 1u);
                        const QJsonDocument doc = QJsonDocument::fromJson(jsonText.toUtf8());
                        if (!doc.isObject())
                          return;
                        const QJsonObject obj = doc.object();
                        const QString kind = obj.value(QStringLiteral("k")).toString();
                        if (kind == QStringLiteral("hello")) {
                          const int peerPv = obj.value(QStringLiteral("pv")).toInt(-1);
                          const bool peerSp1 = obj.value(QStringLiteral("sp1")).toBool(false);
                          QString mismatch;
                          if (peerPv != kMpLobbyProtocolVersion) {
                            mismatch =
                                QStringLiteral("Protocol version mismatch (Host v%1 vs Guest v%2)")
                                    .arg(kMpLobbyProtocolVersion)
                                    .arg(peerPv);
                          } else if (peerSp1 != nativeOptions_.sp1Balance) {
                            mismatch =
                                QStringLiteral("Rules mismatch: Host SP1 Balance is %1, Guest is %2")
                                    .arg(nativeOptions_.sp1Balance ? QStringLiteral("ON")
                                                                   : QStringLiteral("OFF"),
                                         peerSp1 ? QStringLiteral("ON") : QStringLiteral("OFF"));
                          }
                          if (!mismatch.isEmpty()) {
                            mpHandshakeMismatchReason_ = mismatch;
                            QJsonObject rej;
                            rej.insert(QStringLiteral("k"), QStringLiteral("reject"));
                            rej.insert(QStringLiteral("r"), mismatch);
                            const QByteArray bytes =
                                QJsonDocument(rej).toJson(QJsonDocument::Compact);
                            if (mpHostServer_) {
                              (void)mpHostServer_->sendSessionControlToPeer(
                                  peerSlot, std::string_view(bytes.constData(),
                                                             std::size_t(bytes.size())));
                            }
                            MultiplayerLobbyWidget::Message sysMsg;
                            sysMsg.sender = QStringLiteral("System");
                            sysMsg.text = mismatch;
                            mpHostLobby_->appendMessage(sysMsg);
                            statusBar()->showMessage(
                                QStringLiteral("Handshake mismatch: %1").arg(mismatch));
                          }
                        } else if (kind == QStringLiteral("pref")) {
                          auto lobby = mpHostLobby_->lobby();
                          if (lobby.players[slotIdx].active) {
                            const int pIdx =
                                obj.value(QStringLiteral("p")).toInt(lobby.players[slotIdx].portraitIndex);
                            const int cIdx =
                                obj.value(QStringLiteral("c")).toInt(lobby.players[slotIdx].colourIndex);
                            const int hc =
                                obj.value(QStringLiteral("h")).toInt(lobby.players[slotIdx].handicap);
                            if (mpTeamMode_ == mnm::shell::QuickBattleTeamMode::TwoTeams &&
                                obj.contains(QStringLiteral("t"))) {
                              mpSlotTeams_[std::size_t(slotIdx)] =
                                  std::abs(obj.value(QStringLiteral("t")).toInt(
                                      mpSlotTeams_[std::size_t(slotIdx)])) %
                                  2;
                            }
                            lobby.players[slotIdx] =
                                makeLobbyPlayer(lobby.players[slotIdx].name, pIdx, cIdx, hc);
                            mpHostLobby_->setLobby(lobby);
                            refreshMultiplayerLobbyBadges();
                            broadcastMultiplayerLobbyState(QStringLiteral("sync"));
                          }
                        } else if (kind == QStringLiteral("loadout")) {
                          mpWizardLoadouts_[std::size_t(slotIdx)] =
                              decodeLoadoutCompact(obj.value(QStringLiteral("lo")).toArray());
                          broadcastMultiplayerLoadout(slotIdx);
                        }
                      });
              connect(mpHostServer_.get(), &mnm::net::QtLockstepHostServer::peerRttUpdated, this,
                      [this](quint8 peerSlot, quint32 rttMs) {
                        if (peerSlot < 2u || screen_ != Screen::MultiplayerLobby || !mpHostServer_)
                          return;
                        mpDelayFrames_ = mnm::net::recommendedLockstepDelayFramesForRttMs(
                            mpHostServer_->maxPeerRttMs());
                        statusBar()->showMessage(
                            QStringLiteral("Peer %1 ping: %2 ms • Max RTT: %3 ms • Delay: %4t (%5 ms)")
                                .arg(peerSlot)
                                .arg(rttMs)
                                .arg(mpHostServer_->maxPeerRttMs())
                                .arg(mpDelayFrames_)
                                .arg(mpDelayFrames_ * mnm::game::kPe32LockstepTickMs));
                      });
              connect(mpHostServer_.get(), &mnm::net::QtLockstepHostServer::peerLobbyReady, this,
                      [this](quint8 peerSlot, const QString &peerName) {
                        if (peerSlot >= 2u && peerSlot <= 8u) {
                          mpReadyPeers_.insert(peerSlot);
                          mpGuestReady_ = !mpReadyPeers_.empty();
                          refreshMultiplayerLobbyBadges();
                          broadcastMultiplayerLobbyState(QStringLiteral("sync"));
                          statusBar()->showMessage(
                              QStringLiteral("'%1' (slot %2) is Ready — click Start when ready!")
                                  .arg(peerName)
                                  .arg(peerSlot));
                        }
                      });
              connect(mpHostServer_.get(), &mnm::net::QtLockstepHostServer::peerReconnecting, this,
                      [this](quint8 peerSlot, const QString &peerName) {
                        if (peerSlot >= 2u && peerSlot <= 8u) {
                          const int slotIdx = int(peerSlot - 1u);
                          mpHumanSlots_[std::size_t(slotIdx)] = true;
                          sendMultiplayerRejoinStateToPeer(peerSlot);
                          statusBar()->showMessage(
                              QStringLiteral("'%1' is reconnecting to slot %2 — sending match state...")
                                  .arg(peerName)
                                  .arg(peerSlot));
                        }
                      });
              connect(mpHostServer_.get(), &mnm::net::QtLockstepHostServer::peerRejoined, this,
                      [this](quint8 peerSlot, const QString &peerName, quint32) {
                        if (peerSlot >= 2u && peerSlot <= 8u) {
                          mpHumanSlots_[std::size_t(peerSlot - 1u)] = true;
                          refreshMultiplayerLanBeacon();
                          statusBar()->showMessage(
                              QStringLiteral("'%1' reclaimed slot %2.").arg(peerName).arg(peerSlot));
                        }
                      });
              connect(mpHostServer_.get(), &mnm::net::QtLockstepHostServer::peerDisconnected, this,
                      [this](quint8 peerSlot) {
                        if (peerSlot >= 2u && peerSlot <= 8u) {
                          const int slotIdx = int(peerSlot - 1u);
                          mpHumanSlots_[std::size_t(slotIdx)] = false;
                          mpReadyPeers_.erase(peerSlot);
                          mpGuestReady_ = !mpReadyPeers_.empty();
                          if (mpHostLobby_ && screen_ == Screen::MultiplayerLobby) {
                            mpWizardLoadouts_[std::size_t(slotIdx)].reset();
                            mpHandshakeMismatchReason_.clear();
                            auto lobby = mpHostLobby_->lobby();
                            lobby.players[slotIdx] = MultiplayerLobbyWidget::Player{};
                            mpHostLobby_->setLobby(lobby);
                            syncMultiplayerAiSlots();
                            broadcastMultiplayerLobbyState(QStringLiteral("sync"));
                            statusBar()->showMessage(
                                QStringLiteral("Player in slot %1 left the lobby.")
                                    .arg(slotIdx + 1));
                          } else {
                            // Mid-match drop: advertise [In Progress • Rejoin] on LAN browser.
                            refreshMultiplayerLanBeacon();
                          }
                        }
                      });

              connect(mpHostServer_.get(), &mnm::net::QtLockstepHostServer::spectatorJoining, this,
                      [this](quint8 spectatorId, const QString &specName) {
                        sendMultiplayerSpectateStateToSpectator(spectatorId);
                        statusBar()->showMessage(
                            QStringLiteral("Spectator '%1' (#%2) joining — streaming battle snapshot...")
                                .arg(specName)
                                .arg(spectatorId));
                      });
              connect(mpHostServer_.get(), &mnm::net::QtLockstepHostServer::spectatorConnected,
                      this, [this](quint8 spectatorId, const QString &specName) {
                        statusBar()->showMessage(
                            QStringLiteral("Spectator '%1' (#%2) is watching live (%3 watching).")
                                .arg(specName)
                                .arg(spectatorId)
                                .arg(mpHostServer_ ? mpHostServer_->spectatorCount() : 0));
                      });
              connect(mpHostServer_.get(), &mnm::net::QtLockstepHostServer::spectatorDisconnected,
                      this, [this](quint8 spectatorId) {
                        statusBar()->showMessage(
                            QStringLiteral("Spectator #%1 disconnected.").arg(spectatorId));
                      });

              mnm::game::Pe32NetworkConfig netCfg;
              netCfg.messageDelayFramesNet = 3;
              netCfg.messageDelayFramesLan = 3;
              mpPeerClient_ = std::make_unique<mnm::net::QtLockstepPeerClient>(
                  1u, mnm::net::LockstepNetMode::Hybrid, mnm::game::Pe32LockstepTransport::TcpIp,
                  netCfg, nullptr);
              connect(mpPeerClient_.get(), &mnm::net::QtLockstepPeerClient::connected, this,
                      [this, hostName] {
                        if (mpPeerClient_)
                          (void)mpPeerClient_->sendSessionSetup(hostName.toStdString());
                      });
              connect(mpPeerClient_.get(), &mnm::net::QtLockstepPeerClient::chatReceived, this,
                      [this](const QString &line) {
                        if (!mpHostLobby_)
                          return;
                        const int sep = line.indexOf(QStringLiteral(": "));
                        MultiplayerLobbyWidget::Message msg;
                        if (sep > 0) {
                          msg.sender = line.left(sep);
                          msg.text = line.mid(sep + 2);
                        } else {
                          msg.sender = QStringLiteral("Lobby");
                          msg.text = line;
                        }
                        mpHostLobby_->appendMessage(msg);
                      });
              connect(mpPeerClient_.get(), &mnm::net::QtLockstepPeerClient::sessionStarted, this,
                      [this] { launchMultiplayerBattleFromLobby(); });

              mpPeerClient_->setJoinPassword(hostPassword);
              std::string connErr;
              (void)mpPeerClient_->connectToHost(QHostAddress::LocalHost, boundPort, &connErr);

              if (mpCreateUpnpCheck_ && mpCreateUpnpCheck_->isChecked() &&
                  bindAddr != QHostAddress::LocalHost) {
                mpNatMapper_ = std::make_unique<mnm::net::QtNatPortMapper>(this);
                connect(mpNatMapper_.get(), &mnm::net::QtNatPortMapper::mappingSucceeded, this,
                        [this](const mnm::net::NatPortMapResult &res) {
                          const QString msg =
                              QStringLiteral("NAT mapped (%1) — Public %2:%3")
                                  .arg(res.detail,
                                       res.externalIp.isEmpty() ? QStringLiteral("?")
                                                                : res.externalIp)
                                  .arg(res.externalPort);
                          statusBar()->showMessage(msg);
                          if (mpHostLobby_)
                            mpHostLobby_->appendMessage({QStringLiteral("NAT"), msg});
                        });
                connect(mpNatMapper_.get(), &mnm::net::QtNatPortMapper::mappingFailed, this,
                        [this](const QString &reason) {
                          statusBar()->showMessage(
                              QStringLiteral("Hosting on port %1 (UPnP/NAT-PMP skipped: %2)")
                                  .arg(mpHostServer_ ? mpHostServer_->listenPort() : 0)
                                  .arg(reason));
                        });
                mpNatMapper_->mapTcpAndUdp(boundPort);
              }

              const QString relaySpec =
                  mpCreateRelayEdit_ ? mpCreateRelayEdit_->text().trimmed() : QString{};
              if (!relaySpec.isEmpty()) {
                QString rHost = relaySpec;
                std::uint16_t rPort = mnm::net::kDefaultRelayPort;
                const int colon = relaySpec.lastIndexOf(QLatin1Char(':'));
                if (colon > 0) {
                  rHost = relaySpec.left(colon).trimmed();
                  const std::uint16_t p =
                      static_cast<std::uint16_t>(relaySpec.mid(colon + 1).toUInt());
                  if (p != 0u)
                    rPort = p;
                }
                QHostAddress rAddr(rHost);
                if (rAddr.isNull())
                  rAddr = QHostAddress::LocalHost;
                mpRelayHostBridge_ = std::make_unique<mnm::net::QtRelayHostBridge>(this);
                connect(mpRelayHostBridge_.get(), &mnm::net::QtRelayHostBridge::roomCreated, this,
                        [this](const QString &code) {
                          mpRelayRoomCode_ = code;
                          const QString msg =
                              QStringLiteral("NAT Relay Room Code: %1 (share with Guests)")
                                  .arg(code);
                          statusBar()->showMessage(msg);
                          if (mpHostLobby_)
                            mpHostLobby_->appendMessage({QStringLiteral("Relay"), msg});
                        });
                connect(mpRelayHostBridge_.get(), &mnm::net::QtRelayHostBridge::errorOccurred, this,
                        [this](const QString &reason) {
                          statusBar()->showMessage(
                              QStringLiteral("NAT Relay error: %1").arg(reason));
                        });
                (void)mpRelayHostBridge_->start(rAddr, rPort, boundPort);
              }

              setActiveScreen(Screen::MultiplayerLobby, mpHostLobby_,
                              QStringLiteral("Magic & Mayhem • Multiplayer Lobby (Host)"));
              mpHostLobby_->focusFirstControl();
              refreshMultiplayerLanBeacon();
              const QString shownAddr =
                  (bindAddr == QHostAddress::AnyIPv4) ? detectLanIpv4Address() : bindChoice;
              statusBar()->showMessage(
                  QStringLiteral("Hosting '%1' on %2:%3 (bind %4) — waiting for Guests or add AI.")
                      .arg(gameName, shownAddr)
                      .arg(boundPort)
                      .arg(bindChoice));
            });
  }

  if (!mpCreateSetup_->loadAssets(assetsRootQt_, error))
    return false;
  MultiplayerSetupWidget::Form form;
  form.gameName = QStringLiteral("Celtic Duel");
  form.userName = QStringLiteral("HostWizard");
  form.transport = MultiplayerSetupWidget::Transport::TcpIp;
  mpCreateSetup_->setForm(form);
  setActiveScreen(Screen::MultiplayerSetup, mpCreateContainer_,
                  QStringLiteral("Magic & Mayhem • Create Multiplayer Game"));
  mpCreateSetup_->focusFirstField();
  statusBar()->showMessage(
      QStringLiteral("Configure game name, wizard name, bind interface, and TCP port, then click OK."));
  return true;
}

bool PureNativeCampaignWindow::openMultiplayerJoin(QString *error) {
  stopActiveCutscene();
  teardownActiveBattle();
  teardownMultiplayerSession();
  ensureMultiplayerLobbyBar();

  if (!mpJoinContainer_) {
    mpJoinContainer_ = new QWidget(stack_);
    auto *root = new QVBoxLayout(mpJoinContainer_);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *bar = new QWidget(mpJoinContainer_);
    bar->setObjectName(QStringLiteral("mpJoinNetBar"));
    bar->setStyleSheet(QStringLiteral(
        "QWidget#mpJoinNetBar { background: #18130d; border-bottom: 1px solid #6b5638; }"
        "QLabel { color: #f1e3c4; font-size: 12px; }"
        "QLineEdit, QSpinBox { background: #261d14; color: #fff5d6; border: 1px solid #8f7449; padding: 2px 6px; }"));
    auto *barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(10, 5, 10, 5);
    barLayout->setSpacing(8);
    barLayout->addWidget(new QLabel(QStringLiteral("Host/Relay:"), bar));
    mpJoinHostEdit_ = new QLineEdit(QStringLiteral("127.0.0.1"), bar);
    mpJoinHostEdit_->setObjectName(QStringLiteral("mpJoinHostEdit"));
    mpJoinHostEdit_->setMaximumWidth(135);
    barLayout->addWidget(mpJoinHostEdit_);
    barLayout->addWidget(new QLabel(QStringLiteral("Port:"), bar));
    mpJoinPortSpin_ = new QSpinBox(bar);
    mpJoinPortSpin_->setObjectName(QStringLiteral("mpJoinPortSpin"));
    mpJoinPortSpin_->setRange(1, 65535);
    mpJoinPortSpin_->setValue(int(kDefaultMpTcpPort));
    barLayout->addWidget(mpJoinPortSpin_);
    barLayout->addWidget(new QLabel(QStringLiteral("Room Code:"), bar));
    mpJoinRoomCodeEdit_ = new QLineEdit(bar);
    mpJoinRoomCodeEdit_->setObjectName(QStringLiteral("mpJoinRoomCodeEdit"));
    mpJoinRoomCodeEdit_->setPlaceholderText(QStringLiteral("optional"));
    mpJoinRoomCodeEdit_->setMaximumWidth(95);
    mpJoinRoomCodeEdit_->setToolTip(
        QStringLiteral("Enter a Host's NAT Relay room code (e.g. ABCD-1234) to connect without port forwarding."));
    barLayout->addWidget(mpJoinRoomCodeEdit_);
    barLayout->addWidget(new QLabel(QStringLiteral("Password:"), bar));
    mpJoinPasswordEdit_ = new QLineEdit(bar);
    mpJoinPasswordEdit_->setObjectName(QStringLiteral("mpJoinPasswordEdit"));
    mpJoinPasswordEdit_->setEchoMode(QLineEdit::Password);
    mpJoinPasswordEdit_->setPlaceholderText(QStringLiteral("if locked"));
    mpJoinPasswordEdit_->setMaximumWidth(95);
    mpJoinPasswordEdit_->setToolTip(
        QStringLiteral("Room password if the host or dedicated server is password-protected."));
    barLayout->addWidget(mpJoinPasswordEdit_);
    auto *browseLanBtn = new QPushButton(QStringLiteral("Browse LAN..."), bar);
    browseLanBtn->setObjectName(QStringLiteral("mpJoinBrowseLanButton"));
    browseLanBtn->setStyleSheet(QStringLiteral(
        "QPushButton { background: #2d2115; color: #f7e6bf; border: 1px solid #9f804c; "
        "border-radius: 3px; padding: 2px 10px; font-size: 11px; font-weight: 600; }"
        "QPushButton:hover { background: #3e2e1d; border-color: #d6b267; }"));
    barLayout->addWidget(browseLanBtn);
    connect(browseLanBtn, &QPushButton::clicked, this, [this] {
      playUiSfx(UiSfx::Click);
      QString err;
      if (!openMultiplayerLanBrowser(&err))
        statusBar()->showMessage(QStringLiteral("LAN browser failed: %1").arg(err));
    });
    mpJoinSpectateButton_ = new QPushButton(QStringLiteral("Spectate"), bar);
    mpJoinSpectateButton_->setObjectName(QStringLiteral("mpJoinSpectateButton"));
    mpJoinSpectateButton_->setToolTip(
        QStringLiteral("Drop into an active match as a read-only Live Spectator."));
    mpJoinSpectateButton_->setStyleSheet(QStringLiteral(
        "QPushButton { background: #1d2c28; color: #d6f5ec; border: 1px solid #4e8c7c; "
        "border-radius: 3px; padding: 2px 10px; font-size: 11px; font-weight: 600; }"
        "QPushButton:hover { background: #273e38; border-color: #77c2ad; }"));
    barLayout->addWidget(mpJoinSpectateButton_);
    connect(mpJoinSpectateButton_, &QPushButton::clicked, this, [this] {
      playUiSfx(UiSfx::RegionSelect);
      const QString rawName =
          mpJoinSetup_ ? mpJoinSetup_->form().userName.trimmed() : QString{};
      startMultiplayerJoinConnection(rawName.isEmpty() ? QStringLiteral("Spectator") : rawName,
                                     /*spectate=*/true);
    });
    barLayout->addStretch(1);
    root->addWidget(bar);

    mpJoinSetup_ =
        new MultiplayerSetupWidget(MultiplayerSetupWidget::Mode::Join, mpJoinContainer_);
    root->addWidget(mpJoinSetup_, 1);
    stack_->addWidget(mpJoinContainer_);

    connect(mpJoinSetup_, &MultiplayerSetupWidget::cancelled, this, [this] {
      playUiSfx(UiSfx::Click);
      QString err;
      if (!openQuickBattleMenu(&err))
        showMainMenu();
    });

    connect(mpJoinSetup_, &MultiplayerSetupWidget::requestSubmitted, this,
            [this](const MultiplayerSetupWidget::Request &req) {
              playUiSfx(UiSfx::RegionSelect);
              const QString guestName =
                  req.userName.trimmed().isEmpty() ? QStringLiteral("Guest") : req.userName.trimmed();
              startMultiplayerJoinConnection(guestName, /*spectate=*/false);
            });
  }

  if (!mpJoinSetup_->loadAssets(assetsRootQt_, error))
    return false;
  MultiplayerSetupWidget::Form form;
  form.userName = QStringLiteral("GuestWizard");
  form.transport = MultiplayerSetupWidget::Transport::TcpIp;
  mpJoinSetup_->setForm(form);
  setActiveScreen(Screen::MultiplayerSetup, mpJoinContainer_,
                  QStringLiteral("Magic & Mayhem • Join Multiplayer Game"));
  mpJoinSetup_->focusFirstField();
  statusBar()->showMessage(
      QStringLiteral("Enter Host IP & Port (or Relay + Room Code) and click OK to join or Spectate to watch."));
  return true;
}

void PureNativeCampaignWindow::startMultiplayerJoinConnection(const QString &guestName,
                                                              bool spectate) {
  teardownMultiplayerSession();
  mpIsHost_ = false;
  mpSpectatorMode_ = spectate;
  mpLocalSlot_ = spectate ? 0 : 1;

  QString hostStr =
      mpJoinHostEdit_ ? mpJoinHostEdit_->text().trimmed() : QStringLiteral("127.0.0.1");
  std::uint16_t port =
      std::uint16_t(mpJoinPortSpin_ ? mpJoinPortSpin_->value() : kDefaultMpTcpPort);
  const int colon = hostStr.lastIndexOf(QLatin1Char(':'));
  if (colon > 0) {
    const std::uint16_t parsedPort =
        static_cast<std::uint16_t>(hostStr.mid(colon + 1).toUInt());
    if (parsedPort != 0u)
      port = parsedPort;
    hostStr = hostStr.left(colon).trimmed();
  }
  QHostAddress addr(hostStr);
  if (addr.isNull())
    addr = QHostAddress::LocalHost;

  const QString roomCode =
      mpJoinRoomCodeEdit_ ? mnm::net::normalizeRoomCode(mpJoinRoomCodeEdit_->text()) : QString{};

  if (!mpJoinLobby_) {
    mpJoinLobby_ = new MultiplayerLobbyWidget(MultiplayerLobbyWidget::Mode::Join, stack_);
    stack_->addWidget(mpJoinLobby_);
    connect(mpJoinLobby_, &MultiplayerLobbyWidget::cancelled, this, [this] {
      playUiSfx(UiSfx::Click);
      teardownMultiplayerSession();
      QString err;
      if (!openQuickBattleMenu(&err))
        showMainMenu();
    });
    connect(mpJoinLobby_, &MultiplayerLobbyWidget::chatRequested, this,
            [this](const QString &text) {
              if (!mpPeerClient_ || !mpPeerClient_->isConnected())
                return;
              const QString trimmed = text.trimmed();
              if (trimmed.startsWith(QStringLiteral("/team "), Qt::CaseInsensitive)) {
                mpPeerClient_->sendTeamChatMessage(trimmed.mid(6).trimmed().toStdString());
              } else if (trimmed.startsWith(QStringLiteral("/t "), Qt::CaseInsensitive)) {
                mpPeerClient_->sendTeamChatMessage(trimmed.mid(3).trimmed().toStdString());
              } else {
                mpPeerClient_->sendChatMessage(trimmed.toStdString());
              }
            });
    connect(mpJoinLobby_, &MultiplayerLobbyWidget::playerChangeRequested, this,
            [this](int slot) {
              if (mpSpectatorMode_ || !mpJoinLobby_ || !mpPeerClient_ ||
                  !mpPeerClient_->isConnected() || slot != mpLocalSlot_) {
                return;
              }
              const auto lobby = mpJoinLobby_->lobby();
              const auto &me = lobby.players[std::size_t(slot)];
              QJsonObject pref;
              pref.insert(QStringLiteral("k"), QStringLiteral("pref"));
              pref.insert(QStringLiteral("p"), (me.portraitIndex + 1) % 12);
              pref.insert(QStringLiteral("c"), std::max(0, me.colourIndex));
              pref.insert(QStringLiteral("h"), me.handicap);
              const QByteArray bytes = QJsonDocument(pref).toJson(QJsonDocument::Compact);
              (void)mpPeerClient_->sendSessionControl(
                  std::string_view(bytes.constData(), std::size_t(bytes.size())));
            });
    connect(mpJoinLobby_, &MultiplayerLobbyWidget::colourChangeRequested, this,
            [this](int slot) {
              if (mpSpectatorMode_ || !mpJoinLobby_ || !mpPeerClient_ ||
                  !mpPeerClient_->isConnected() || slot != mpLocalSlot_) {
                return;
              }
              const auto lobby = mpJoinLobby_->lobby();
              const auto &me = lobby.players[std::size_t(slot)];
              QJsonObject pref;
              pref.insert(QStringLiteral("k"), QStringLiteral("pref"));
              pref.insert(QStringLiteral("p"), std::max(0, me.portraitIndex));
              pref.insert(QStringLiteral("c"), (me.colourIndex + 1) % 8);
              pref.insert(QStringLiteral("h"), me.handicap);
              const QByteArray bytes = QJsonDocument(pref).toJson(QJsonDocument::Compact);
              (void)mpPeerClient_->sendSessionControl(
                  std::string_view(bytes.constData(), std::size_t(bytes.size())));
            });
    connect(mpJoinLobby_, &MultiplayerLobbyWidget::teamChangeRequested, this,
            [this](int slot) {
              if (mpSpectatorMode_ || !mpJoinLobby_ || !mpPeerClient_ ||
                  !mpPeerClient_->isConnected() || slot != mpLocalSlot_ ||
                  mpTeamMode_ != mnm::shell::QuickBattleTeamMode::TwoTeams) {
                return;
              }
              const auto lobby = mpJoinLobby_->lobby();
              const auto &me = lobby.players[std::size_t(slot)];
              const int nextTeam = 1 - (std::max(0, me.team) % 2);
              QJsonObject pref;
              pref.insert(QStringLiteral("k"), QStringLiteral("pref"));
              pref.insert(QStringLiteral("p"), std::max(0, me.portraitIndex));
              pref.insert(QStringLiteral("c"), std::max(0, me.colourIndex));
              pref.insert(QStringLiteral("h"), me.handicap);
              pref.insert(QStringLiteral("t"), nextTeam);
              const QByteArray bytes = QJsonDocument(pref).toJson(QJsonDocument::Compact);
              (void)mpPeerClient_->sendSessionControl(
                  std::string_view(bytes.constData(), std::size_t(bytes.size())));
            });
    connect(mpJoinLobby_, &MultiplayerLobbyWidget::handicapChanged, this,
            [this](int slot, int) {
              if (mpIsHost_ || mpSpectatorMode_ || !mpJoinLobby_ || !mpPeerClient_ ||
                  !mpPeerClient_->isConnected() || slot != mpLocalSlot_) {
                return;
              }
              if (!mpGuestPrefDebounceTimer_) {
                mpGuestPrefDebounceTimer_ = new QTimer(this);
                mpGuestPrefDebounceTimer_->setSingleShot(true);
                connect(mpGuestPrefDebounceTimer_, &QTimer::timeout, this, [this] {
                  if (mpIsHost_ || mpSpectatorMode_ || !mpJoinLobby_ || !mpPeerClient_ ||
                      !mpPeerClient_->isConnected())
                    return;
                  const int s =
                      std::clamp(mpLocalSlot_, 0, MultiplayerLobbyWidget::kMaxPlayers - 1);
                  const auto lobby = mpJoinLobby_->lobby();
                  const auto &me = lobby.players[std::size_t(s)];
                  QJsonObject pref;
                  pref.insert(QStringLiteral("k"), QStringLiteral("pref"));
                  pref.insert(QStringLiteral("p"), std::max(0, me.portraitIndex));
                  pref.insert(QStringLiteral("c"), std::max(0, me.colourIndex));
                  pref.insert(QStringLiteral("h"), me.handicap);
                  const QByteArray bytes = QJsonDocument(pref).toJson(QJsonDocument::Compact);
                  (void)mpPeerClient_->sendSessionControl(
                      std::string_view(bytes.constData(), std::size_t(bytes.size())));
                });
              }
              mpGuestPrefDebounceTimer_->start(120);
            });
    connect(mpJoinLobby_, &MultiplayerLobbyWidget::readyRequested, this, [this](bool ready) {
      if (mpSpectatorMode_ || !ready || !mpPeerClient_ || !mpPeerClient_->isConnected())
        return;
      if (!mpHandshakeMismatchReason_.isEmpty()) {
        statusBar()->showMessage(
            QStringLiteral("Cannot ready: %1").arg(mpHandshakeMismatchReason_));
        return;
      }
      if (mpPeerClient_->peerSlot() == 0u) {
        statusBar()->showMessage(QStringLiteral("Waiting for Host slot assignment..."));
        return;
      }
      (void)mpPeerClient_->sendLobbyReady();
      statusBar()->showMessage(
          QStringLiteral("Ready sent to Host — waiting for battle start..."));
    });
  }

  QString loadErr;
  if (!mpJoinLobby_->loadAssets(assetsRootQt_, &loadErr)) {
    statusBar()->showMessage(QStringLiteral("Guest lobby assets failed: %1").arg(loadErr));
    teardownMultiplayerSession();
    return;
  }
  mpJoinLobby_->clearChat();

  MultiplayerLobbyWidget::Lobby initLobby;
  initLobby.sessionId = QStringLiteral("tcp-%1").arg(port);
  initLobby.gameName = spectate ? QStringLiteral("Connecting as Spectator...")
                                : QStringLiteral("Connecting...");
  initLobby.localSlot = mpLocalSlot_;
  initLobby.mapId = quickBattleConfig_.mapId;
  initLobby.mapName = quickBattleConfig_.mapName;
  if (!spectate) {
    initLobby.players[1] =
        makeLobbyPlayer(guestName, defaultPortraitForSlot(1), defaultColourForSlot(1), 0);
  }
  mpJoinLobby_->setLobby(initLobby);
  mpStartLobby_ = initLobby;

  const QString joinPassword =
      mpJoinPasswordEdit_ ? mpJoinPasswordEdit_->text().trimmed() : QString{};

  auto startPeerClient = [this, guestName, spectate, joinPassword](const QHostAddress &targetAddr,
                                                                   std::uint16_t targetPort,
                                                                   mnm::net::LockstepNetMode mode) {
    mnm::game::Pe32NetworkConfig netCfg;
    netCfg.messageDelayFramesNet = 3;
    netCfg.messageDelayFramesLan = 3;
    mpPeerClient_ = std::make_unique<mnm::net::QtLockstepPeerClient>(
        0u, mode, mnm::game::Pe32LockstepTransport::TcpIp, netCfg, nullptr);
    mpPeerClient_->setJoinPassword(joinPassword);
    connect(mpPeerClient_.get(), &mnm::net::QtLockstepPeerClient::connected, this,
            [this, guestName, spectate, targetAddr, targetPort] {
              if (!mpPeerClient_)
                return;
              if (spectate) {
                (void)mpPeerClient_->sendSpectateSetup(guestName.toStdString());
                statusBar()->showMessage(
                    QStringLiteral("Connected to %1:%2 — requesting live spectator snapshot...")
                        .arg(targetAddr.toString())
                        .arg(targetPort));
              } else {
                (void)mpPeerClient_->sendSessionSetup(guestName.toStdString());
                statusBar()->showMessage(
                    QStringLiteral("Connected to host %1:%2 as '%3' — requesting slot...")
                        .arg(targetAddr.toString())
                        .arg(targetPort)
                        .arg(guestName));
              }
            });
    connect(mpPeerClient_.get(), &mnm::net::QtLockstepPeerClient::slotAssigned, this,
            [this](quint8 assignedSlot) {
              mpLocalSlot_ = std::clamp(int(assignedSlot) - 1, 0,
                                        MultiplayerLobbyWidget::kMaxPlayers - 1);
              if (mpJoinLobby_) {
                auto lobby = mpJoinLobby_->lobby();
                lobby.localSlot = mpLocalSlot_;
                mpJoinLobby_->setLobby(lobby);
              }
              if (mpPeerClient_) {
                QJsonObject hello;
                hello.insert(QStringLiteral("k"), QStringLiteral("hello"));
                hello.insert(QStringLiteral("pv"), kMpLobbyProtocolVersion);
                hello.insert(QStringLiteral("sp1"), nativeOptions_.sp1Balance);
                const QByteArray bytes = QJsonDocument(hello).toJson(QJsonDocument::Compact);
                (void)mpPeerClient_->sendSessionControl(
                    std::string_view(bytes.constData(), std::size_t(bytes.size())));
              }
              statusBar()->showMessage(
                  QStringLiteral("Assigned slot %1 in Multiplayer Lobby.").arg(mpLocalSlot_ + 1));
            });
    connect(mpPeerClient_.get(), &mnm::net::QtLockstepPeerClient::spectateAccepted, this,
            [this](quint8 specId) {
              statusBar()->showMessage(
                  QStringLiteral("Spectator #%1 accepted — downloading live battle snapshot...")
                      .arg(specId));
            });
    connect(mpPeerClient_.get(), &mnm::net::QtLockstepPeerClient::spectateLive, this,
            [this](quint32 liveFrame) {
              statusBar()->showMessage(
                  QStringLiteral("Live Spectator synchronized at frame %1.").arg(liveFrame));
            });
    connect(mpPeerClient_.get(), &mnm::net::QtLockstepPeerClient::rttUpdated, this,
            [this](quint32 rttMs) {
              if (screen_ == Screen::MultiplayerLobby && mpHandshakeMismatchReason_.isEmpty() &&
                  mpPeerClient_ && !mpSpectatorMode_) {
                const QString tx =
                    mpPeerClient_->activeDataMode() == mnm::net::LockstepNetMode::Udp
                        ? QStringLiteral("UDP")
                        : QStringLiteral("TCP");
                statusBar()->showMessage(
                    QStringLiteral("Slot %1 • %2 • Ping: %3 ms • Lockstep delay: %4 ticks (%5 ms)")
                        .arg(mpLocalSlot_ + 1)
                        .arg(tx)
                        .arg(rttMs)
                        .arg(mpDelayFrames_)
                        .arg(mpDelayFrames_ * mnm::game::kPe32LockstepTickMs));
              }
            });
    connect(mpPeerClient_.get(), &mnm::net::QtLockstepPeerClient::sessionControlReceived, this,
            [this](const QString &jsonText) { applyMultiplayerLobbyControl(jsonText); });
    connect(mpPeerClient_.get(), &mnm::net::QtLockstepPeerClient::chatReceived, this,
            [this](const QString &line) {
              if (!mpJoinLobby_)
                return;
              const int sep = line.indexOf(QStringLiteral(": "));
              MultiplayerLobbyWidget::Message msg;
              if (sep > 0) {
                msg.sender = line.left(sep);
                msg.text = line.mid(sep + 2);
              } else {
                msg.sender = QStringLiteral("Lobby");
                msg.text = line;
              }
              mpJoinLobby_->appendMessage(msg);
            });
    connect(mpPeerClient_.get(), &mnm::net::QtLockstepPeerClient::sessionStarted, this,
            [this] { launchMultiplayerBattleFromLobby(); });
    connect(mpPeerClient_.get(), &mnm::net::QtLockstepPeerClient::errorOccurred, this,
            [this](const QString &reason) {
              statusBar()->showMessage(
                  QStringLiteral("Multiplayer connection error: %1").arg(reason));
            });

    std::string connErr;
    (void)mpPeerClient_->connectToHost(targetAddr, targetPort, &connErr);
  };

  setActiveScreen(Screen::MultiplayerLobby, mpJoinLobby_,
                  spectate ? QStringLiteral("Magic & Mayhem • Joining as Live Spectator")
                           : QStringLiteral("Magic & Mayhem • Multiplayer Lobby (Guest)"));
  mpJoinLobby_->focusFirstControl();

  if (!roomCode.isEmpty()) {
    const std::uint16_t relayPort =
        (colon <= 0 && port == kDefaultMpTcpPort) ? mnm::net::kDefaultRelayPort : port;
    mpRelayGuestBridge_ = std::make_unique<mnm::net::QtRelayGuestBridge>(this);
    connect(mpRelayGuestBridge_.get(), &mnm::net::QtRelayGuestBridge::readyToConnectLocally, this,
            [startPeerClient](quint16 localBridgePort) {
              startPeerClient(QHostAddress::LocalHost, localBridgePort,
                              mnm::net::LockstepNetMode::Hybrid);
            });
    connect(mpRelayGuestBridge_.get(), &mnm::net::QtRelayGuestBridge::errorOccurred, this,
            [this](const QString &reason) {
              statusBar()->showMessage(QStringLiteral("NAT Relay error: %1").arg(reason));
              if (mpJoinLobby_)
                mpJoinLobby_->appendMessage({QStringLiteral("Relay"), reason});
            });
    (void)mpRelayGuestBridge_->start(addr, relayPort, roomCode);
    statusBar()->showMessage(
        QStringLiteral("Joining NAT Relay %1:%2 with room code %3...")
            .arg(hostStr)
            .arg(relayPort)
            .arg(roomCode));
  } else {
    startPeerClient(addr, port, mnm::net::LockstepNetMode::Hybrid);
    statusBar()->showMessage(
        spectate ? QStringLiteral("Connecting to %1:%2 as Live Spectator '%3'...")
                       .arg(hostStr)
                       .arg(port)
                       .arg(guestName)
                 : QStringLiteral("Connecting to %1:%2 as '%3'...")
                       .arg(hostStr)
                       .arg(port)
                       .arg(guestName));
  }
}

bool PureNativeCampaignWindow::openMultiplayerSpellbox(QString *error) {
  const auto lobby =
      (mpIsHost_ && mpHostLobby_) ? mpHostLobby_->lobby()
                                  : (mpJoinLobby_ ? mpJoinLobby_->lobby() : mpStartLobby_);
  quickBattleConfig_.magicItems = unsigned(std::clamp(lobby.values[2], 0, 21));
  quickBattleConfig_.talismans = {unsigned(std::clamp(lobby.values[4], 0, 21)),
                                  unsigned(std::clamp(lobby.values[5], 0, 21)),
                                  unsigned(std::clamp(lobby.values[6], 0, 21))};
  const int localSlot = std::clamp(mpLocalSlot_, 0, MultiplayerLobbyWidget::kMaxPlayers - 1);
  quickBattleConfig_.talismanAssignments = mpWizardLoadouts_[std::size_t(localSlot)];

  ensureSpellboxWidget();
  if (!spellbox_->loadAssets(assetsRootQt_, error))
    return false;
  spellboxQuickBattleMode_ = false;
  spellboxMultiplayerMode_ = true;
  spellbox_->setActionLabels(QStringLiteral("Save Loadout"), QStringLiteral("Back to Lobby"));
  const auto model = buildQuickBattleSpellboxModel();
  if (!spellbox_->setInventory(model, error)) {
    spellboxMultiplayerMode_ = false;
    return false;
  }
  setActiveScreen(Screen::QuickBattleSpellbox, spellbox_,
                  QStringLiteral("Magic & Mayhem • Multiplayer Spell Box — Slot %1")
                      .arg(localSlot + 1));
  spellbox_->focusFirstControl();

  const int selTime = std::clamp(lobby.values[3], 0, 3000);
  if (selTime > 0) {
    if (!mpSpellboxCountdownTimer_) {
      mpSpellboxCountdownTimer_ = new QTimer(this);
      connect(mpSpellboxCountdownTimer_, &QTimer::timeout, this, [this] {
        if (!spellboxMultiplayerMode_) {
          mpSpellboxCountdownTimer_->stop();
          return;
        }
        --mpSpellboxRemainingSec_;
        if (mpSpellboxRemainingSec_ <= 0) {
          mpSpellboxCountdownTimer_->stop();
          spellboxMultiplayerMode_ = false;
          if (mpIsHost_ && mpHostLobby_) {
            setActiveScreen(Screen::MultiplayerLobby, mpHostLobby_,
                            QStringLiteral("Magic & Mayhem • Multiplayer Lobby (Host)"));
          } else if (mpJoinLobby_) {
            setActiveScreen(Screen::MultiplayerLobby, mpJoinLobby_,
                            QStringLiteral("Magic & Mayhem • Multiplayer Lobby (Guest)"));
          }
          statusBar()->showMessage(
              QStringLiteral("Selection time expired — returned to Multiplayer Lobby."));
          return;
        }
        statusBar()->showMessage(
            QStringLiteral("Multiplayer Spellbox — %1s remaining (SelectionTime). Assign talismans and click Save Loadout.")
                .arg(mpSpellboxRemainingSec_));
      });
    }
    mpSpellboxRemainingSec_ = selTime;
    mpSpellboxCountdownTimer_->start(1000);
    statusBar()->showMessage(
        QStringLiteral("Multiplayer Spellbox — %1s remaining. Assign talismans and click Save Loadout.")
            .arg(mpSpellboxRemainingSec_));
  } else {
    statusBar()->showMessage(
        QStringLiteral("Multiplayer Spellbox — %1 sampled ingredient(s), %2 talisman slot(s).")
            .arg(model.items.size())
            .arg(model.talismans.size()));
  }
  return true;
}

void PureNativeCampaignWindow::broadcastMultiplayerLoadout(int slot) {
  if (slot < 0 || slot >= MultiplayerLobbyWidget::kMaxPlayers)
    return;
  QJsonObject obj;
  obj.insert(QStringLiteral("k"), QStringLiteral("loadout"));
  obj.insert(QStringLiteral("sl"), slot);
  obj.insert(QStringLiteral("lo"), encodeLoadoutCompact(mpWizardLoadouts_[std::size_t(slot)]));
  const QByteArray bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact);
  if (mpIsHost_ && mpHostServer_) {
    (void)mpHostServer_->broadcastSessionControl(
        std::string_view(bytes.constData(), std::size_t(bytes.size())));
  } else if (mpPeerClient_ && mpPeerClient_->isConnected()) {
    (void)mpPeerClient_->sendSessionControl(
        std::string_view(bytes.constData(), std::size_t(bytes.size())));
  }
}

void PureNativeCampaignWindow::returnToMultiplayerLobby() {
  if (mpSpectatorMode_) {
    teardownActiveBattle();
    teardownMultiplayerSession();
    quickBattleActive_ = false;
    QString err;
    if (!openQuickBattleMenu(&err))
      showMainMenu();
    return;
  }
  teardownActiveBattle();
  quickBattleActive_ = false;
  mpGuestReady_ = false;
  mpReadyPeers_.clear();
  ++mpBattleSeed_;
  if (mpPeerClient_)
    mpPeerClient_->resetForNewMatch();
  if (mpIsHost_ && mpHostServer_ && mpHostLobby_) {
    mpHostServer_->resetForNewMatch();
    syncMultiplayerAiSlots();
    broadcastMultiplayerLobbyState(QStringLiteral("rematch"));
    refreshMultiplayerLanBeacon();
    setActiveScreen(Screen::MultiplayerLobby, mpHostLobby_,
                    QStringLiteral("Magic & Mayhem • Multiplayer Lobby (Host)"));
    mpHostLobby_->focusFirstControl();
    statusBar()->showMessage(
        QStringLiteral("Returned to Host Lobby — ready for rematch (seed %1).").arg(mpBattleSeed_));
  } else if (mpJoinLobby_) {
    if (mpPeerClient_ && mpPeerClient_->isConnected()) {
      (void)mpPeerClient_->sendSessionControl("{\"k\":\"rematch\"}");
    }
    setActiveScreen(Screen::MultiplayerLobby, mpJoinLobby_,
                    QStringLiteral("Magic & Mayhem • Multiplayer Lobby (Guest)"));
    mpJoinLobby_->focusFirstControl();
    statusBar()->showMessage(
        QStringLiteral("Returned to Multiplayer Lobby — click Ready for rematch."));
  } else {
    QString err;
    if (!openQuickBattleMenu(&err))
      showMainMenu();
  }
}

void PureNativeCampaignWindow::broadcastMultiplayerLobbyState(const QString &kind) {
  if (!mpHostServer_ || !mpHostLobby_)
    return;
  const auto lobby = mpHostLobby_->lobby();
  for (int i = 0; i < MultiplayerLobbyWidget::kMaxPlayers; ++i) {
    const std::int8_t team =
        (mpTeamMode_ == mnm::shell::QuickBattleTeamMode::TwoTeams && lobby.players[i].active)
            ? static_cast<std::int8_t>(mpSlotTeams_[std::size_t(i)] % 2)
            : static_cast<std::int8_t>(-1);
    mpHostServer_->setPeerTeam(static_cast<std::uint8_t>(i + 1), team);
  }
  mpDelayFrames_ = mnm::net::recommendedLockstepDelayFramesForRttMs(mpHostServer_->maxPeerRttMs());
  const QString mapChecksum = computeMultiplayerMapChecksum(
      lobby.mapId, quickBattleMaps_, options_.assetsRoot, nativeOptions_.sp1Balance);
  int humanMask = 0;
  for (int i = 0; i < MultiplayerLobbyWidget::kMaxPlayers; ++i) {
    if (mpHumanSlots_[std::size_t(i)])
      humanMask |= (1 << i);
  }
  QJsonObject obj;
  obj.insert(QStringLiteral("k"), kind);
  obj.insert(QStringLiteral("pv"), kMpLobbyProtocolVersion);
  obj.insert(QStringLiteral("sp1"), nativeOptions_.sp1Balance);
  obj.insert(QStringLiteral("mc"), mapChecksum);
  obj.insert(QStringLiteral("df"), int(mpDelayFrames_));
  obj.insert(QStringLiteral("ai"), mpAiFillerCount_);
  obj.insert(QStringLiteral("tm"), int(mpTeamMode_));
  obj.insert(QStringLiteral("hs"), humanMask);
  obj.insert(QStringLiteral("g"), lobby.gameName.left(32));
  obj.insert(QStringLiteral("mi"), lobby.mapId);
  obj.insert(QStringLiteral("mn"), lobby.mapName.left(32));
  obj.insert(QStringLiteral("s"), int(mpBattleSeed_));
  QJsonArray vals;
  for (int v : lobby.values)
    vals.append(v);
  obj.insert(QStringLiteral("v"), vals);
  QJsonArray players;
  for (int i = 0; i < MultiplayerLobbyWidget::kMaxPlayers; ++i) {
    const auto &p = lobby.players[i];
    QJsonObject po;
    if (p.active) {
      const bool human = mpHumanSlots_[std::size_t(i)] || (i == 0);
      po.insert(QStringLiteral("a"), true);
      po.insert(QStringLiteral("n"), p.name.left(20));
      po.insert(QStringLiteral("p"), p.portraitIndex);
      po.insert(QStringLiteral("c"), p.colourIndex);
      po.insert(QStringLiteral("h"), p.handicap);
      if (!human) {
        po.insert(QStringLiteral("ai"), true);
      } else if (i > 0 && mpReadyPeers_.count(static_cast<std::uint8_t>(i + 1)) != 0u) {
        po.insert(QStringLiteral("r"), true);
      }
      if (mpTeamMode_ == mnm::shell::QuickBattleTeamMode::TwoTeams) {
        po.insert(QStringLiteral("t"), mpSlotTeams_[std::size_t(i)] % 2);
      }
    } else {
      po.insert(QStringLiteral("a"), false);
    }
    players.append(po);
  }
  obj.insert(QStringLiteral("pl"), players);
  const QByteArray compact = QJsonDocument(obj).toJson(QJsonDocument::Compact);
  (void)mpHostServer_->broadcastSessionControl(
      std::string_view(compact.constData(), std::size_t(compact.size())));
  if (kind == QStringLiteral("sync"))
    refreshMultiplayerLanBeacon();
}

void PureNativeCampaignWindow::sendMultiplayerRejoinStateToPeer(std::uint8_t peerSlot) {
  if (!mpHostServer_)
    return;
  for (int s = 0; s < MultiplayerLobbyWidget::kMaxPlayers; ++s) {
    if (!mpWizardLoadouts_[std::size_t(s)].has_value())
      continue;
    QJsonObject lo;
    lo.insert(QStringLiteral("k"), QStringLiteral("loadout"));
    lo.insert(QStringLiteral("sl"), s);
    lo.insert(QStringLiteral("lo"), encodeLoadoutCompact(mpWizardLoadouts_[std::size_t(s)]));
    const QByteArray lb = QJsonDocument(lo).toJson(QJsonDocument::Compact);
    (void)mpHostServer_->sendSessionControlToPeer(
        peerSlot, std::string_view(lb.constData(), std::size_t(lb.size())));
  }
  const auto &lobby = mpStartLobby_;
  const QString mapChecksum = computeMultiplayerMapChecksum(
      lobby.mapId, quickBattleMaps_, options_.assetsRoot, nativeOptions_.sp1Balance);
  int humanMask = 0;
  for (int i = 0; i < MultiplayerLobbyWidget::kMaxPlayers; ++i) {
    if (mpHumanSlots_[std::size_t(i)])
      humanMask |= (1 << i);
  }
  QJsonObject obj;
  obj.insert(QStringLiteral("k"), QStringLiteral("start"));
  obj.insert(QStringLiteral("rejoin"), true);
  obj.insert(QStringLiteral("pv"), kMpLobbyProtocolVersion);
  obj.insert(QStringLiteral("sp1"), nativeOptions_.sp1Balance);
  obj.insert(QStringLiteral("mc"), mapChecksum);
  obj.insert(QStringLiteral("df"), int(mpDelayFrames_));
  obj.insert(QStringLiteral("ai"), mpAiFillerCount_);
  obj.insert(QStringLiteral("tm"), int(mpTeamMode_));
  obj.insert(QStringLiteral("hs"), humanMask);
  obj.insert(QStringLiteral("g"), lobby.gameName.left(32));
  obj.insert(QStringLiteral("mi"), lobby.mapId);
  obj.insert(QStringLiteral("mn"), lobby.mapName.left(32));
  obj.insert(QStringLiteral("s"), int(mpBattleSeed_));
  QJsonArray vals;
  for (int v : lobby.values)
    vals.append(v);
  obj.insert(QStringLiteral("v"), vals);
  QJsonArray players;
  for (int i = 0; i < MultiplayerLobbyWidget::kMaxPlayers; ++i) {
    const auto &p = lobby.players[i];
    QJsonObject po;
    if (p.active) {
      po.insert(QStringLiteral("a"), true);
      po.insert(QStringLiteral("n"), p.name.left(20));
      po.insert(QStringLiteral("p"), p.portraitIndex);
      po.insert(QStringLiteral("c"), p.colourIndex);
      po.insert(QStringLiteral("h"), p.handicap);
      if (mpTeamMode_ == mnm::shell::QuickBattleTeamMode::TwoTeams) {
        po.insert(QStringLiteral("t"), mpSlotTeams_[std::size_t(i)] % 2);
      }
    } else {
      po.insert(QStringLiteral("a"), false);
    }
    players.append(po);
  }
  obj.insert(QStringLiteral("pl"), players);
  const QByteArray compact = QJsonDocument(obj).toJson(QJsonDocument::Compact);
  (void)mpHostServer_->sendSessionControlToPeer(
      peerSlot, std::string_view(compact.constData(), std::size_t(compact.size())));
}

void PureNativeCampaignWindow::sendMultiplayerSpectateStateToSpectator(
    std::uint8_t spectatorId) {
  if (!mpHostServer_)
    return;
  for (int s = 0; s < MultiplayerLobbyWidget::kMaxPlayers; ++s) {
    if (!mpWizardLoadouts_[std::size_t(s)].has_value())
      continue;
    QJsonObject lo;
    lo.insert(QStringLiteral("k"), QStringLiteral("loadout"));
    lo.insert(QStringLiteral("sl"), s);
    lo.insert(QStringLiteral("lo"), encodeLoadoutCompact(mpWizardLoadouts_[std::size_t(s)]));
    const QByteArray lb = QJsonDocument(lo).toJson(QJsonDocument::Compact);
    (void)mpHostServer_->sendSessionControlToSpectator(
        spectatorId, std::string_view(lb.constData(), std::size_t(lb.size())));
  }
  const auto &lobby = mpStartLobby_;
  const QString mapChecksum = computeMultiplayerMapChecksum(
      lobby.mapId, quickBattleMaps_, options_.assetsRoot, nativeOptions_.sp1Balance);
  int humanMask = 0;
  for (int i = 0; i < MultiplayerLobbyWidget::kMaxPlayers; ++i) {
    if (mpHumanSlots_[std::size_t(i)])
      humanMask |= (1 << i);
  }
  QJsonObject obj;
  obj.insert(QStringLiteral("k"), QStringLiteral("start"));
  obj.insert(QStringLiteral("spectate"), true);
  obj.insert(QStringLiteral("pv"), kMpLobbyProtocolVersion);
  obj.insert(QStringLiteral("sp1"), nativeOptions_.sp1Balance);
  obj.insert(QStringLiteral("mc"), mapChecksum);
  obj.insert(QStringLiteral("df"), int(mpDelayFrames_));
  obj.insert(QStringLiteral("ai"), mpAiFillerCount_);
  obj.insert(QStringLiteral("tm"), int(mpTeamMode_));
  obj.insert(QStringLiteral("hs"), humanMask);
  obj.insert(QStringLiteral("g"), lobby.gameName.left(32));
  obj.insert(QStringLiteral("mi"), lobby.mapId);
  obj.insert(QStringLiteral("mn"), lobby.mapName.left(32));
  obj.insert(QStringLiteral("s"), int(mpBattleSeed_));
  QJsonArray vals;
  for (int v : lobby.values)
    vals.append(v);
  obj.insert(QStringLiteral("v"), vals);
  QJsonArray players;
  for (int i = 0; i < MultiplayerLobbyWidget::kMaxPlayers; ++i) {
    const auto &p = lobby.players[i];
    QJsonObject po;
    if (p.active) {
      po.insert(QStringLiteral("a"), true);
      po.insert(QStringLiteral("n"), p.name.left(20));
      po.insert(QStringLiteral("p"), p.portraitIndex);
      po.insert(QStringLiteral("c"), p.colourIndex);
      po.insert(QStringLiteral("h"), p.handicap);
      if (mpTeamMode_ == mnm::shell::QuickBattleTeamMode::TwoTeams) {
        po.insert(QStringLiteral("t"), mpSlotTeams_[std::size_t(i)] % 2);
      }
    } else {
      po.insert(QStringLiteral("a"), false);
    }
    players.append(po);
  }
  obj.insert(QStringLiteral("pl"), players);
  const QByteArray compact = QJsonDocument(obj).toJson(QJsonDocument::Compact);
  (void)mpHostServer_->sendSessionControlToSpectator(
      spectatorId, std::string_view(compact.constData(), std::size_t(compact.size())));
}

void PureNativeCampaignWindow::applyMultiplayerLobbyControl(const QString &jsonText) {
  if (mpIsHost_ || !mpJoinLobby_)
    return;
  const QJsonDocument doc = QJsonDocument::fromJson(jsonText.toUtf8());
  if (!doc.isObject())
    return;
  const QJsonObject obj = doc.object();
  const QString kind = obj.value(QStringLiteral("k")).toString();
  if (kind == QStringLiteral("reject")) {
    const QString reason = obj.value(QStringLiteral("r")).toString(QStringLiteral("Lobby mismatch"));
    mpHandshakeMismatchReason_ = reason;
    MultiplayerLobbyWidget::Message sysMsg;
    sysMsg.sender = QStringLiteral("System");
    sysMsg.text = QStringLiteral("Rejected by Host: %1").arg(reason);
    mpJoinLobby_->appendMessage(sysMsg);
    statusBar()->showMessage(QStringLiteral("Multiplayer rejected: %1").arg(reason));
    return;
  }
  if (kind == QStringLiteral("loadout")) {
    const int sl = obj.value(QStringLiteral("sl")).toInt(-1);
    if (sl >= 0 && sl < MultiplayerLobbyWidget::kMaxPlayers) {
      mpWizardLoadouts_[std::size_t(sl)] =
          decodeLoadoutCompact(obj.value(QStringLiteral("lo")).toArray());
    }
    return;
  }
  if (kind == QStringLiteral("rematch") && screen_ == Screen::QuickBattleResult) {
    returnToMultiplayerLobby();
  }

  auto lobby = mpJoinLobby_->lobby();
  lobby.gameName = obj.value(QStringLiteral("g")).toString(lobby.gameName);
  lobby.mapId = obj.value(QStringLiteral("mi")).toString(lobby.mapId);
  lobby.mapName = obj.value(QStringLiteral("mn")).toString(lobby.mapName);
  mpBattleSeed_ = std::uint32_t(std::max(1, obj.value(QStringLiteral("s")).toInt(int(mpBattleSeed_))));
  if (obj.contains(QStringLiteral("df"))) {
    mpDelayFrames_ = mnm::game::pe32ClampMessageDelayFrames(obj.value(QStringLiteral("df")).toInt(3));
  }
  if (obj.contains(QStringLiteral("ai")))
    mpAiFillerCount_ = std::clamp(obj.value(QStringLiteral("ai")).toInt(0), 0, 7);
  if (obj.contains(QStringLiteral("tm"))) {
    mpTeamMode_ = static_cast<mnm::shell::QuickBattleTeamMode>(
        std::clamp(obj.value(QStringLiteral("tm")).toInt(0), 0, 2));
  }
  if (obj.contains(QStringLiteral("hs"))) {
    const int mask = obj.value(QStringLiteral("hs")).toInt(3);
    for (int i = 0; i < MultiplayerLobbyWidget::kMaxPlayers; ++i)
      mpHumanSlots_[std::size_t(i)] = ((mask & (1 << i)) != 0);
  }
  const QJsonArray vals = obj.value(QStringLiteral("v")).toArray();
  for (int i = 0; i < 13 && i < vals.size(); ++i)
    lobby.values[i] = vals[i].toInt(lobby.values[i]);
  const QJsonArray players = obj.value(QStringLiteral("pl")).toArray();
  for (int i = 0; i < MultiplayerLobbyWidget::kMaxPlayers && i < players.size(); ++i) {
    const QJsonObject po = players[i].toObject();
    if (po.value(QStringLiteral("a")).toBool(false)) {
      auto pl = makeLobbyPlayer(
          po.value(QStringLiteral("n")).toString(),
          po.value(QStringLiteral("p")).toInt(defaultPortraitForSlot(i)),
          po.value(QStringLiteral("c")).toInt(defaultColourForSlot(i)),
          po.value(QStringLiteral("h")).toInt(0));
      pl.isAi = po.value(QStringLiteral("ai")).toBool(!mpHumanSlots_[std::size_t(i)]);
      pl.isReady = po.value(QStringLiteral("r")).toBool(false);
      const int teamVal = po.value(QStringLiteral("t")).toInt(i % 2) % 2;
      mpSlotTeams_[std::size_t(i)] = teamVal;
      pl.team = (mpTeamMode_ == mnm::shell::QuickBattleTeamMode::TwoTeams) ? teamVal : -1;
      lobby.players[i] = std::move(pl);
    } else {
      lobby.players[i] = MultiplayerLobbyWidget::Player{};
    }
  }
  lobby.localSlot = std::clamp(mpLocalSlot_, 0, MultiplayerLobbyWidget::kMaxPlayers - 1);
  mpJoinLobby_->setLobby(lobby);
  mpStartLobby_ = lobby;

  // Validate lobby handshake (protocol version, SP1 rules toggle, and map asset checksum).
  QString mismatch;
  if (obj.contains(QStringLiteral("pv"))) {
    const int hostPv = obj.value(QStringLiteral("pv")).toInt(-1);
    if (hostPv != kMpLobbyProtocolVersion) {
      mismatch = QStringLiteral("Protocol version mismatch (Host v%1 vs Local v%2)")
                     .arg(hostPv)
                     .arg(kMpLobbyProtocolVersion);
    }
  }
  if (mismatch.isEmpty() && obj.contains(QStringLiteral("sp1"))) {
    const bool hostSp1 = obj.value(QStringLiteral("sp1")).toBool(false);
    if (hostSp1 != nativeOptions_.sp1Balance) {
      mismatch = QStringLiteral("Rules mismatch: Host SP1 Balance is %1, Local is %2")
                     .arg(hostSp1 ? QStringLiteral("ON") : QStringLiteral("OFF"),
                          nativeOptions_.sp1Balance ? QStringLiteral("ON") : QStringLiteral("OFF"));
    }
  }
  if (mismatch.isEmpty() && obj.contains(QStringLiteral("mc"))) {
    const QString hostChecksum = obj.value(QStringLiteral("mc")).toString();
    const QString localChecksum = computeMultiplayerMapChecksum(
        lobby.mapId, quickBattleMaps_, options_.assetsRoot, nativeOptions_.sp1Balance);
    if (!hostChecksum.isEmpty() && hostChecksum != localChecksum) {
      mismatch = QStringLiteral("Map/asset checksum mismatch for '%1'").arg(lobby.mapName);
    }
  }
  if (mismatch != mpHandshakeMismatchReason_) {
    mpHandshakeMismatchReason_ = mismatch;
    if (!mismatch.isEmpty()) {
      MultiplayerLobbyWidget::Message sysMsg;
      sysMsg.sender = QStringLiteral("System");
      sysMsg.text = mismatch;
      mpJoinLobby_->appendMessage(sysMsg);
      statusBar()->showMessage(QStringLiteral("Lobby mismatch: %1").arg(mismatch));
    }
  }
  if (kind == QStringLiteral("start") && obj.value(QStringLiteral("spectate")).toBool(false) &&
      mpHandshakeMismatchReason_.isEmpty()) {
    mpSpectatorMode_ = true;
    launchMultiplayerBattleFromLobby(/*awaitingReconnectSnapshot=*/true, /*spectatorMode=*/true);
  } else if (kind == QStringLiteral("start") && obj.value(QStringLiteral("rejoin")).toBool(false) &&
             mpHandshakeMismatchReason_.isEmpty()) {
    launchMultiplayerBattleFromLobby(/*awaitingReconnectSnapshot=*/true, /*spectatorMode=*/false);
  }
}

void PureNativeCampaignWindow::launchMultiplayerBattleFromLobby(bool awaitingReconnectSnapshot,
                                                                bool spectatorMode) {
  if (!mpPeerClient_ || screen_ == Screen::Battle)
    return;
  if (!mpHandshakeMismatchReason_.isEmpty()) {
    statusBar()->showMessage(
        QStringLiteral("Aborted multiplayer launch: %1").arg(mpHandshakeMismatchReason_));
    return;
  }
  spellboxMultiplayerMode_ = false;
  if (mpSpellboxCountdownTimer_)
    mpSpellboxCountdownTimer_->stop();
  (void)mpPeerClient_->setDelayFrames(mpDelayFrames_);
  const auto &lobby = mpIsHost_ ? (mpHostLobby_ ? mpHostLobby_->lobby() : mpStartLobby_)
                                : mpStartLobby_;

  // Collect active wizard slots (2..8) preserving slot order so peerSlot-1 matches owner index.
  unsigned wizardCount = 0u;
  for (int i = 0; i < MultiplayerLobbyWidget::kMaxPlayers; ++i) {
    if (lobby.players[i].active)
      wizardCount = unsigned(i + 1);
  }
  wizardCount = std::clamp(wizardCount, 2u, unsigned(MultiplayerLobbyWidget::kMaxPlayers));

  mnm::shell::PureNativeQuickBattleConfig cfg = quickBattleConfig_;
  if (!lobby.mapId.isEmpty()) {
    cfg.mapId = lobby.mapId;
    cfg.mapName = lobby.mapName;
  }
  cfg.wizardCount = wizardCount;
  cfg.teamMode = mpTeamMode_;
  cfg.modMode = mnm::shell::QuickBattleModMode::FullSpellbook;
  cfg.seed = mpBattleSeed_;
  cfg.commander = true;
  cfg.startingMana = unsigned(std::clamp(lobby.values[0], 50, 10000));
  cfg.wizardHealth = unsigned(std::clamp(lobby.values[1], 100, 800));
  cfg.magicItems = unsigned(std::clamp(lobby.values[2], 0, 21));
  cfg.talismans = {unsigned(std::clamp(lobby.values[4], 0, 21)),
                   unsigned(std::clamp(lobby.values[5], 0, 21)),
                   unsigned(std::clamp(lobby.values[6], 0, 21))};
  cfg.gameTime = unsigned(std::clamp(lobby.values[7], 0, 240));
  cfg.lives = unsigned(std::clamp(lobby.values[8], 1, 20));
  cfg.placesOfPower = unsigned(std::clamp(lobby.values[9], 0, 15));
  cfg.manaSprites = unsigned(std::clamp(lobby.values[10], 0, 50));
  cfg.artefacts = unsigned(std::clamp(lobby.values[11], 0, 50));
  cfg.controlLimit = unsigned(std::clamp(lobby.values[12], 0, 40));
  for (unsigned i = 0u; i < wizardCount; ++i) {
    cfg.handicaps[i] = unsigned(std::clamp(lobby.players[i].handicap, 0, 50));
  }

  PureNativeEmbeddedBattleSpec spec;
  QString buildErr;
  if (!mnm::shell::buildQuickBattleEmbeddedSpec(cfg, quickBattleMaps_, options_.assetsRoot,
                                                options_.enableAudio, options_.silentAudio,
                                                options_.scaling, &spec, &buildErr,
                                                nativeOptions_.sp1Balance)) {
    statusBar()->showMessage(QStringLiteral("Multiplayer launch failed: %1").arg(buildErr));
    return;
  }

  spec.wizardDisplayNames.clear();
  spec.wizardPortraitIndices.clear();
  spec.wizardColourIndices.clear();
  spec.wizards.clear();
  for (unsigned i = 0u; i < wizardCount; ++i) {
    const bool isHuman = mpHumanSlots_[i] || (i == 0u);
    const QString fallbackName =
        isHuman ? (i == 0u ? QStringLiteral("HostWizard") : QStringLiteral("GuestWizard %1").arg(i))
                : QStringLiteral("AI Wizard %1").arg(i);
    const QString wName = lobby.players[i].name.isEmpty() ? fallbackName : lobby.players[i].name;
    spec.wizardDisplayNames.push_back(wName.toStdString());
    spec.wizardPortraitIndices.push_back(lobby.players[i].portraitIndex >= 0
                                             ? lobby.players[i].portraitIndex
                                             : defaultPortraitForSlot(int(i)));
    spec.wizardColourIndices.push_back(lobby.players[i].colourIndex >= 0
                                           ? lobby.players[i].colourIndex
                                           : defaultColourForSlot(int(i)));
    PureNativeWizardSlot ws;
    ws.team = (mpTeamMode_ == mnm::shell::QuickBattleTeamMode::TwoTeams)
                  ? unsigned(mpSlotTeams_[std::size_t(i)] % 2)
                  : i;
    ws.human = isHuman;
    ws.useAuthenticSpellbook = false;
    ws.talismanAssignments = mpWizardLoadouts_[i];
    spec.wizards.push_back(std::move(ws));
  }

  spec.localOwner = spectatorMode ? 0 : std::clamp(mpLocalSlot_, 0, int(wizardCount) - 1);
  spec.lockstepClient = mpPeerClient_.get();
  spec.awaitingReconnectSnapshot = awaitingReconnectSnapshot;
  spec.spectatorMode = spectatorMode;
  spec.exitButtonText =
      spectatorMode ? QStringLiteral("Stop Spectating") : QStringLiteral("Leave Match");
  spec.enableAudio = options_.enableAudio;
  spec.silentAudio = options_.silentAudio;
  spec.scaling = options_.scaling;
  spec.initialPreferences = preferences_;
  spec.initialNativeOptions = nativeOptions_;
  spec.creatureTitlesVisible = creatureTitlesVisible_;
  spec.checkpointDir = checkpointsDir();
  spec.autoSaveReplayDir = replaysDir();
  spec.onOutcomeContinued = [this](bool victory, std::uint32_t ticksElapsed) {
    finishActiveBattle(victory, ticksElapsed);
  };
  spec.onExitRequested = [this] {
    confirmLeaveActiveBattle(QStringLiteral("Disconnect and leave the multiplayer battle?"),
                             [this] {
                               teardownActiveBattle();
                               teardownMultiplayerSession();
                               QString err;
                               if (!openQuickBattleMenu(&err))
                                 showMainMenu();
                             });
  };
  spec.onMenuRequested = [this] {
    QString err;
    if (!openMiniMenu(&err))
      statusBar()->showMessage(QStringLiteral("Battle menu failed: %1").arg(err));
  };
  spec.onDialogueActiveChanged = [this](bool active) {
    if (music_)
      music_->setDucked(active);
  };
  spec.onAudioMuteToggled = [this](bool muted) { setCampaignMusicMuted(muted); };

  teardownActiveBattle();
  activeBattleRegion_.reset();
  quickBattleActive_ = true;
  multiplayerActive_ = true;

  try {
    battle_ = createEmbeddedPureNativeBattle(std::move(spec), stack_);
  } catch (const std::exception &e) {
    multiplayerActive_ = false;
    quickBattleActive_ = false;
    statusBar()->showMessage(
        QStringLiteral("Multiplayer battle failed: %1").arg(QString::fromUtf8(e.what())));
    return;
  }

  stack_->addWidget(battle_);
  playUiSfx(UiSfx::InterfaceEnter);
  const QString roleLabel =
      spectatorMode ? QStringLiteral("(Live Spectator)")
                    : (mpIsHost_ ? QStringLiteral("(Host)") : QStringLiteral("(Guest)"));
  setActiveScreen(Screen::Battle, battle_,
                  QStringLiteral("Magic & Mayhem • Multiplayer %1 — %2")
                      .arg(roleLabel, cfg.mapName));
  if (mpIsHost_)
    refreshMultiplayerLanBeacon();
}
