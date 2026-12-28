#include "pure_native_campaign.hpp"
#include "pure_native_campaign_internal.hpp"
#include "../lockstep-net/lockstep_transport.hpp"

#include <QHBoxLayout>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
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
constexpr int kMpLobbyProtocolVersion = 2;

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
} // namespace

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
  mpGuestReady_ = false;
  mpDelayFrames_ = mnm::game::kPe32DefaultLanDelayFrames;
  mpHandshakeMismatchReason_.clear();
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

bool PureNativeCampaignWindow::openMultiplayerCreate(QString *error) {
  stopActiveCutscene();
  teardownActiveBattle();
  teardownMultiplayerSession();

  if (!mpCreateContainer_) {
    mpCreateContainer_ = new QWidget(stack_);
    auto *root = new QVBoxLayout(mpCreateContainer_);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *bar = new QWidget(mpCreateContainer_);
    bar->setObjectName(QStringLiteral("mpCreateNetBar"));
    bar->setStyleSheet(QStringLiteral(
        "QWidget#mpCreateNetBar { background: #18130d; border-bottom: 1px solid #6b5638; }"
        "QLabel { color: #f1e3c4; font-size: 12px; }"
        "QSpinBox { background: #261d14; color: #fff5d6; border: 1px solid #8f7449; padding: 2px 6px; }"));
    auto *barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(10, 5, 10, 5);
    barLayout->setSpacing(8);
    barLayout->addWidget(new QLabel(QStringLiteral("TCP Host Port:"), bar));
    mpCreatePortSpin_ = new QSpinBox(bar);
    mpCreatePortSpin_->setObjectName(QStringLiteral("mpCreatePortSpin"));
    mpCreatePortSpin_->setRange(1024, 65535);
    mpCreatePortSpin_->setValue(int(kDefaultMpTcpPort));
    barLayout->addWidget(mpCreatePortSpin_);
    barLayout->addWidget(
        new QLabel(QStringLiteral("Bind: 127.0.0.1 (Pure-Native TCP Lockstep)"), bar));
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
              const auto port = std::uint16_t(mpCreatePortSpin_ ? mpCreatePortSpin_->value()
                                                                : kDefaultMpTcpPort);

              mpHostServer_ = std::make_unique<mnm::net::QtLockstepHostServer>(
                  mnm::net::LockstepNetMode::Tcp, nullptr);
              const QString hostName =
                  req.userName.trimmed().isEmpty() ? QStringLiteral("Host") : req.userName.trimmed();
              const QString gameName = req.gameName.trimmed().isEmpty()
                                           ? QStringLiteral("Native Arena")
                                           : req.gameName.trimmed();
              mpHostServer_->expectPeerSlot(1u, hostName.toStdString());

              std::string netErr;
              if (!mpHostServer_->startListening(QHostAddress::LocalHost, port, &netErr)) {
                statusBar()->showMessage(
                    QStringLiteral("Failed to host TCP lockstep on port %1: %2")
                        .arg(port)
                        .arg(QString::fromStdString(netErr)));
                teardownMultiplayerSession();
                return;
              }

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
                          if (mpPeerClient_ && mpPeerClient_->isConnected())
                            mpPeerClient_->sendChatMessage(text.toStdString());
                        });
                connect(mpHostLobby_, &MultiplayerLobbyWidget::playerChangeRequested, this,
                        [this](int slot) {
                          if (!mpHostLobby_ || slot != 0)
                            return;
                          auto lobby = mpHostLobby_->lobby();
                          lobby.players[0] = makeLobbyPlayer(
                              lobby.players[0].name, (lobby.players[0].portraitIndex + 1) % 12,
                              lobby.players[0].colourIndex, lobby.players[0].handicap);
                          mpHostLobby_->setLobby(lobby);
                          broadcastMultiplayerLobbyState(QStringLiteral("sync"));
                        });
                connect(mpHostLobby_, &MultiplayerLobbyWidget::colourChangeRequested, this,
                        [this](int slot) {
                          if (!mpHostLobby_ || slot != 0)
                            return;
                          auto lobby = mpHostLobby_->lobby();
                          lobby.players[0] = makeLobbyPlayer(
                              lobby.players[0].name, lobby.players[0].portraitIndex,
                              (lobby.players[0].colourIndex + 1) % 8, lobby.players[0].handicap);
                          mpHostLobby_->setLobby(lobby);
                          broadcastMultiplayerLobbyState(QStringLiteral("sync"));
                        });
                connect(mpHostLobby_, &MultiplayerLobbyWidget::startRequested, this,
                        [this](const MultiplayerLobbyWidget::Lobby &lobby) {
                          if (!mpHostServer_ || !mpPeerClient_ || !mpPeerClient_->isConnected())
                            return;
                          if (!mpHandshakeMismatchReason_.isEmpty()) {
                            statusBar()->showMessage(
                                QStringLiteral("Cannot start: %1").arg(mpHandshakeMismatchReason_));
                            return;
                          }
                          mpDelayFrames_ = mnm::net::recommendedLockstepDelayFramesForRttMs(
                              mpHostServer_->maxPeerRttMs());
                          mpStartLobby_ = lobby;
                          broadcastMultiplayerLobbyState(QStringLiteral("start"));
                          if (!mpGuestReady_) {
                            statusBar()->showMessage(
                                QStringLiteral("Host ready (delay %1t) — waiting for Guest to click Ready...")
                                    .arg(mpDelayFrames_));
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
              initLobby.sessionId = QStringLiteral("tcp-%1").arg(port);
              initLobby.gameName = gameName;
              initLobby.localSlot = 0;
              initLobby.mapId = quickBattleConfig_.mapId;
              initLobby.mapName = quickBattleConfig_.mapName;
              initLobby.players[0] = makeLobbyPlayer(hostName, 0, 2, 0);
              mpHostLobby_->setLobby(initLobby);
              if (uiConfig_)
                mpHostLobby_->applyQuickBattleDefaults(uiConfig_->quickBattle.multiplayer);
              mpStartLobby_ = mpHostLobby_->lobby();

              connect(mpHostServer_.get(), &mnm::net::QtLockstepHostServer::peerSessionSetup, this,
                      [this](quint8 peerSlot, const QString &peerName) {
                        if (peerSlot != 2u || !mpHostLobby_)
                          return;
                        auto lobby = mpHostLobby_->lobby();
                        lobby.players[1] = makeLobbyPlayer(peerName, 7, 1, 0);
                        mpHostLobby_->setLobby(lobby);
                        mpStartLobby_ = lobby;
                        broadcastMultiplayerLobbyState(QStringLiteral("sync"));
                        statusBar()->showMessage(
                            QStringLiteral("Guest '%1' joined TCP lobby on port %2.")
                                .arg(lobby.players[1].name)
                                .arg(mpHostServer_->listenPort()));
                      });
              connect(mpHostServer_.get(), &mnm::net::QtLockstepHostServer::peerSessionControl, this,
                      [this](quint8 peerSlot, const QString &jsonText) {
                        if (peerSlot != 2u || !mpHostLobby_)
                          return;
                        const QJsonDocument doc = QJsonDocument::fromJson(jsonText.toUtf8());
                        if (!doc.isObject())
                          return;
                        const QJsonObject obj = doc.object();
                        if (obj.value(QStringLiteral("k")).toString() != QStringLiteral("hello"))
                          return;
                        const int peerPv = obj.value(QStringLiteral("pv")).toInt(-1);
                        const bool peerSp1 = obj.value(QStringLiteral("sp1")).toBool(false);
                        QString mismatch;
                        if (peerPv != kMpLobbyProtocolVersion) {
                          mismatch =
                              QStringLiteral("Protocol version mismatch (Host v%1 vs Guest v%2)")
                                  .arg(kMpLobbyProtocolVersion)
                                  .arg(peerPv);
                        } else if (peerSp1 != nativeOptions_.sp1Balance) {
                          mismatch = QStringLiteral("Rules mismatch: Host SP1 Balance is %1, Guest is %2")
                                         .arg(nativeOptions_.sp1Balance ? QStringLiteral("ON")
                                                                        : QStringLiteral("OFF"),
                                              peerSp1 ? QStringLiteral("ON")
                                                      : QStringLiteral("OFF"));
                        }
                        mpHandshakeMismatchReason_ = mismatch;
                        if (!mismatch.isEmpty()) {
                          QJsonObject rej;
                          rej.insert(QStringLiteral("k"), QStringLiteral("reject"));
                          rej.insert(QStringLiteral("r"), mismatch);
                          const QByteArray bytes = QJsonDocument(rej).toJson(QJsonDocument::Compact);
                          if (mpHostServer_) {
                            (void)mpHostServer_->sendSessionControlToPeer(
                                peerSlot, std::string_view(bytes.constData(),
                                                           std::size_t(bytes.size())));
                          }
                          MultiplayerLobbyWidget::Message sysMsg;
                          sysMsg.sender = QStringLiteral("System");
                          sysMsg.text = mismatch;
                          mpHostLobby_->appendMessage(sysMsg);
                          statusBar()->showMessage(QStringLiteral("Handshake mismatch: %1").arg(mismatch));
                        }
                      });
              connect(mpHostServer_.get(), &mnm::net::QtLockstepHostServer::peerRttUpdated, this,
                      [this](quint8 peerSlot, quint32 rttMs) {
                        if (peerSlot != 2u || screen_ != Screen::MultiplayerLobby || !mpHostServer_)
                          return;
                        mpDelayFrames_ = mnm::net::recommendedLockstepDelayFramesForRttMs(
                            mpHostServer_->maxPeerRttMs());
                        statusBar()->showMessage(
                            QStringLiteral("Guest ping: %1 ms • Auto lockstep delay: %2 ticks (%3 ms)")
                                .arg(rttMs)
                                .arg(mpDelayFrames_)
                                .arg(mpDelayFrames_ * mnm::game::kPe32LockstepTickMs));
                      });
              connect(mpHostServer_.get(), &mnm::net::QtLockstepHostServer::peerLobbyReady, this,
                      [this](quint8 peerSlot, const QString &peerName) {
                        if (peerSlot == 2u) {
                          mpGuestReady_ = true;
                          statusBar()->showMessage(
                              QStringLiteral("Guest '%1' is Ready — click Start to begin battle!")
                                  .arg(peerName));
                        }
                      });
              connect(mpHostServer_.get(), &mnm::net::QtLockstepHostServer::peerDisconnected, this,
                      [this](quint8 peerSlot) {
                        if (peerSlot == 2u && mpHostLobby_ && screen_ == Screen::MultiplayerLobby) {
                          mpGuestReady_ = false;
                          mpHandshakeMismatchReason_.clear();
                          auto lobby = mpHostLobby_->lobby();
                          lobby.players[1] = MultiplayerLobbyWidget::Player{};
                          mpHostLobby_->setLobby(lobby);
                          statusBar()->showMessage(QStringLiteral("Guest disconnected from lobby."));
                        }
                      });

              mnm::game::Pe32NetworkConfig netCfg;
              netCfg.messageDelayFramesNet = 3;
              netCfg.messageDelayFramesLan = 3;
              mpPeerClient_ = std::make_unique<mnm::net::QtLockstepPeerClient>(
                  1u, mnm::net::LockstepNetMode::Tcp, mnm::game::Pe32LockstepTransport::TcpIp,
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

              std::string connErr;
              (void)mpPeerClient_->connectToHost(QHostAddress::LocalHost, port, &connErr);

              setActiveScreen(Screen::MultiplayerLobby, mpHostLobby_,
                              QStringLiteral("Magic & Mayhem • Multiplayer Lobby (Host)"));
              mpHostLobby_->focusFirstControl();
              statusBar()->showMessage(
                  QStringLiteral("Hosting TCP lockstep lobby '%1' on 127.0.0.1:%2 — waiting for Guest.")
                      .arg(gameName)
                      .arg(port));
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
      QStringLiteral("Configure game name, wizard name, and TCP port, then click OK to host."));
  return true;
}

bool PureNativeCampaignWindow::openMultiplayerJoin(QString *error) {
  stopActiveCutscene();
  teardownActiveBattle();
  teardownMultiplayerSession();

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
    barLayout->addWidget(new QLabel(QStringLiteral("Host IP:"), bar));
    mpJoinHostEdit_ = new QLineEdit(QStringLiteral("127.0.0.1"), bar);
    mpJoinHostEdit_->setObjectName(QStringLiteral("mpJoinHostEdit"));
    mpJoinHostEdit_->setMaximumWidth(160);
    barLayout->addWidget(mpJoinHostEdit_);
    barLayout->addWidget(new QLabel(QStringLiteral("Port:"), bar));
    mpJoinPortSpin_ = new QSpinBox(bar);
    mpJoinPortSpin_->setObjectName(QStringLiteral("mpJoinPortSpin"));
    mpJoinPortSpin_->setRange(1024, 65535);
    mpJoinPortSpin_->setValue(int(kDefaultMpTcpPort));
    barLayout->addWidget(mpJoinPortSpin_);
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
              teardownMultiplayerSession();
              mpIsHost_ = false;
              const QString hostStr = mpJoinHostEdit_ ? mpJoinHostEdit_->text().trimmed()
                                                      : QStringLiteral("127.0.0.1");
              const auto port = std::uint16_t(mpJoinPortSpin_ ? mpJoinPortSpin_->value()
                                                              : kDefaultMpTcpPort);
              QHostAddress addr(hostStr);
              if (addr.isNull())
                addr = QHostAddress::LocalHost;
              const QString guestName =
                  req.userName.trimmed().isEmpty() ? QStringLiteral("Guest") : req.userName.trimmed();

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
                          if (mpPeerClient_ && mpPeerClient_->isConnected())
                            mpPeerClient_->sendChatMessage(text.toStdString());
                        });
                connect(mpJoinLobby_, &MultiplayerLobbyWidget::readyRequested, this,
                        [this](bool ready) {
                          if (!ready || !mpPeerClient_ || !mpPeerClient_->isConnected())
                            return;
                          if (!mpHandshakeMismatchReason_.isEmpty()) {
                            statusBar()->showMessage(
                                QStringLiteral("Cannot ready: %1").arg(mpHandshakeMismatchReason_));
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
              initLobby.gameName = QStringLiteral("Connecting...");
              initLobby.localSlot = 1;
              initLobby.mapId = quickBattleConfig_.mapId;
              initLobby.mapName = quickBattleConfig_.mapName;
              initLobby.players[1] = makeLobbyPlayer(guestName, 7, 1, 0);
              mpJoinLobby_->setLobby(initLobby);
              mpStartLobby_ = initLobby;

              mnm::game::Pe32NetworkConfig netCfg;
              netCfg.messageDelayFramesNet = 3;
              netCfg.messageDelayFramesLan = 3;
              mpPeerClient_ = std::make_unique<mnm::net::QtLockstepPeerClient>(
                  2u, mnm::net::LockstepNetMode::Tcp, mnm::game::Pe32LockstepTransport::TcpIp,
                  netCfg, nullptr);
              connect(mpPeerClient_.get(), &mnm::net::QtLockstepPeerClient::connected, this,
                      [this, guestName, hostStr, port] {
                        if (mpPeerClient_) {
                          (void)mpPeerClient_->sendSessionSetup(guestName.toStdString());
                          QJsonObject hello;
                          hello.insert(QStringLiteral("k"), QStringLiteral("hello"));
                          hello.insert(QStringLiteral("pv"), kMpLobbyProtocolVersion);
                          hello.insert(QStringLiteral("sp1"), nativeOptions_.sp1Balance);
                          const QByteArray bytes =
                              QJsonDocument(hello).toJson(QJsonDocument::Compact);
                          (void)mpPeerClient_->sendSessionControl(
                              std::string_view(bytes.constData(), std::size_t(bytes.size())));
                        }
                        statusBar()->showMessage(
                            QStringLiteral("Connected to TCP host %1:%2 as '%3'.")
                                .arg(hostStr)
                                .arg(port)
                                .arg(guestName));
                      });
              connect(mpPeerClient_.get(), &mnm::net::QtLockstepPeerClient::rttUpdated, this,
                      [this](quint32 rttMs) {
                        if (screen_ == Screen::MultiplayerLobby && mpHandshakeMismatchReason_.isEmpty()) {
                          statusBar()->showMessage(
                              QStringLiteral("Connected • Ping: %1 ms • Lockstep delay: %2 ticks (%3 ms)")
                                  .arg(rttMs)
                                  .arg(mpDelayFrames_)
                                  .arg(mpDelayFrames_ * mnm::game::kPe32LockstepTickMs));
                        }
                      });
              connect(mpPeerClient_.get(), &mnm::net::QtLockstepPeerClient::sessionControlReceived,
                      this, [this](const QString &jsonText) {
                        applyMultiplayerLobbyControl(jsonText);
                      });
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
              (void)mpPeerClient_->connectToHost(addr, port, &connErr);

              setActiveScreen(Screen::MultiplayerLobby, mpJoinLobby_,
                              QStringLiteral("Magic & Mayhem • Multiplayer Lobby (Guest)"));
              mpJoinLobby_->focusFirstControl();
              statusBar()->showMessage(
                  QStringLiteral("Connecting to %1:%2 as '%3'...").arg(hostStr).arg(port).arg(guestName));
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
      QStringLiteral("Enter Host IP, TCP port, and your wizard name, then click OK to join."));
  return true;
}

void PureNativeCampaignWindow::broadcastMultiplayerLobbyState(const QString &kind) {
  if (!mpHostServer_ || !mpHostLobby_)
    return;
  const auto lobby = mpHostLobby_->lobby();
  mpDelayFrames_ = mnm::net::recommendedLockstepDelayFramesForRttMs(mpHostServer_->maxPeerRttMs());
  const QString mapChecksum = computeMultiplayerMapChecksum(
      lobby.mapId, quickBattleMaps_, options_.assetsRoot, nativeOptions_.sp1Balance);
  QJsonObject obj;
  obj.insert(QStringLiteral("k"), kind);
  obj.insert(QStringLiteral("pv"), kMpLobbyProtocolVersion);
  obj.insert(QStringLiteral("sp1"), nativeOptions_.sp1Balance);
  obj.insert(QStringLiteral("mc"), mapChecksum);
  obj.insert(QStringLiteral("df"), int(mpDelayFrames_));
  obj.insert(QStringLiteral("g"), lobby.gameName);
  obj.insert(QStringLiteral("mi"), lobby.mapId);
  obj.insert(QStringLiteral("mn"), lobby.mapName);
  obj.insert(QStringLiteral("s"), int(mpBattleSeed_));
  QJsonArray vals;
  for (int v : lobby.values)
    vals.append(v);
  obj.insert(QStringLiteral("v"), vals);
  QJsonArray players;
  for (const auto &p : lobby.players) {
    QJsonObject po;
    po.insert(QStringLiteral("a"), p.active);
    po.insert(QStringLiteral("n"), p.name);
    po.insert(QStringLiteral("p"), p.portraitIndex);
    po.insert(QStringLiteral("c"), p.colourIndex);
    po.insert(QStringLiteral("h"), p.handicap);
    players.append(po);
  }
  obj.insert(QStringLiteral("pl"), players);
  const QByteArray compact = QJsonDocument(obj).toJson(QJsonDocument::Compact);
  (void)mpHostServer_->broadcastSessionControl(
      std::string_view(compact.constData(), std::size_t(compact.size())));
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

  auto lobby = mpJoinLobby_->lobby();
  lobby.gameName = obj.value(QStringLiteral("g")).toString(lobby.gameName);
  lobby.mapId = obj.value(QStringLiteral("mi")).toString(lobby.mapId);
  lobby.mapName = obj.value(QStringLiteral("mn")).toString(lobby.mapName);
  mpBattleSeed_ = std::uint32_t(std::max(1, obj.value(QStringLiteral("s")).toInt(int(mpBattleSeed_))));
  if (obj.contains(QStringLiteral("df"))) {
    mpDelayFrames_ = mnm::game::pe32ClampMessageDelayFrames(obj.value(QStringLiteral("df")).toInt(3));
  }
  const QJsonArray vals = obj.value(QStringLiteral("v")).toArray();
  for (int i = 0; i < 13 && i < vals.size(); ++i)
    lobby.values[i] = vals[i].toInt(lobby.values[i]);
  const QJsonArray players = obj.value(QStringLiteral("pl")).toArray();
  for (int i = 0; i < 4 && i < players.size(); ++i) {
    const QJsonObject po = players[i].toObject();
    if (po.value(QStringLiteral("a")).toBool(false)) {
      lobby.players[i] = makeLobbyPlayer(
          po.value(QStringLiteral("n")).toString(),
          po.value(QStringLiteral("p")).toInt(i == 0 ? 0 : 7),
          po.value(QStringLiteral("c")).toInt(i == 0 ? 2 : 1),
          po.value(QStringLiteral("h")).toInt(0));
    } else {
      lobby.players[i] = MultiplayerLobbyWidget::Player{};
    }
  }
  lobby.localSlot = 1;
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
}

void PureNativeCampaignWindow::launchMultiplayerBattleFromLobby() {
  if (!mpPeerClient_ || screen_ == Screen::Battle)
    return;
  if (!mpHandshakeMismatchReason_.isEmpty()) {
    statusBar()->showMessage(
        QStringLiteral("Aborted multiplayer launch: %1").arg(mpHandshakeMismatchReason_));
    return;
  }
  (void)mpPeerClient_->setDelayFrames(mpDelayFrames_);
  const auto &lobby = mpIsHost_ ? (mpHostLobby_ ? mpHostLobby_->lobby() : mpStartLobby_)
                                : mpStartLobby_;
  mnm::shell::PureNativeQuickBattleConfig cfg = quickBattleConfig_;
  if (!lobby.mapId.isEmpty()) {
    cfg.mapId = lobby.mapId;
    cfg.mapName = lobby.mapName;
  }
  cfg.wizardCount = 2;
  cfg.teamMode = mnm::shell::QuickBattleTeamMode::FreeForAll;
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
  for (int i = 0; i < 2; ++i) {
    cfg.handicaps[std::size_t(i)] = unsigned(std::clamp(lobby.players[i].handicap, 0, 50));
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
  for (int i = 0; i < 2; ++i) {
    const QString wName = lobby.players[i].name.isEmpty()
                              ? (i == 0 ? QStringLiteral("HostWizard")
                                        : QStringLiteral("GuestWizard"))
                              : lobby.players[i].name;
    spec.wizardDisplayNames.push_back(wName.toStdString());
    spec.wizardPortraitIndices.push_back(lobby.players[i].portraitIndex >= 0
                                             ? lobby.players[i].portraitIndex
                                             : (i == 0 ? 0 : 7));
    spec.wizardColourIndices.push_back(lobby.players[i].colourIndex >= 0
                                           ? lobby.players[i].colourIndex
                                           : (i == 0 ? 2 : 1));
  }

  // Both Host (slot 0) and Guest (slot 1) are human-controlled via TCP lockstep.
  // Explicitly populate 2 human wizard slots (buildQuickBattleEmbeddedSpec only fills
  // spec.wizards automatically for >2 wizards).
  spec.wizards.clear();
  for (unsigned i = 0u; i < 2u; ++i) {
    PureNativeWizardSlot ws;
    ws.team = i;
    ws.human = true;
    ws.useAuthenticSpellbook = false;
    spec.wizards.push_back(std::move(ws));
  }
  spec.localOwner = mpIsHost_ ? 0 : 1;
  spec.lockstepClient = mpPeerClient_.get();
  spec.exitButtonText = QStringLiteral("Leave Match");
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
  setActiveScreen(
      Screen::Battle, battle_,
      QStringLiteral("Magic & Mayhem • Multiplayer %1 — %2")
          .arg(mpIsHost_ ? QStringLiteral("(Host)") : QStringLiteral("(Guest)"), cfg.mapName));
}
