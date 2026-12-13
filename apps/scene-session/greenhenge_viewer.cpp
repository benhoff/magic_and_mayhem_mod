#include "greenhenge_viewer.hpp"
#include "session.hpp"
#include "../world-sandbox/frozen_navigation.hpp"
#include "../world-sandbox/greenhenge_session.hpp"
#include "../../reconstruction/pathfinding/route_world.hpp"

#include <QCryptographicHash>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTimer>
#include <QVariant>
#include <QVBoxLayout>
#include <algorithm>
#include <stdexcept>

namespace mnm::scene {
namespace {
const assets::ResourceId unicorn{assets::ResourceKind::creature, "unicorn"};
const assets::ResourceId cornelius{assets::ResourceKind::creature, "cornelius"};
constexpr auto unicornAnimation = "Creatures/unicorn.ani";
constexpr auto wizardAnimation = "Creatures/celticwizard.ani";
constexpr unsigned view = 3;

SceneLayerSource fixedBody(const assets::AssetStore& store, const assets::ResourceId& id,
                           const char* path, unsigned width) {
    auto input = store.open(path);
    if (const auto* error = std::get_if<assets::Error>(&input))
        throw std::runtime_error(error->detail);
    const auto decoded = assets::loadAnimation(*std::get<std::unique_ptr<assets::AssetFile>>(input));
    if (const auto* error = std::get_if<assets::AnimationError>(&decoded))
        throw std::runtime_error(error->detail);
    const auto& animation = std::get<assets::Animation>(decoded);
    // Greenhenge uses one installed display record at the committed fine
    // coordinates. The bounded World does not publish an ANI cursor.
    const auto first = animation.records.begin() + animation.starts.at(1);
    const auto end = animation.records.begin() + animation.starts.at(2);
    const auto record = std::find_if(first, end, [](const auto& item) {
        return item.opcode == 0 && item.argument >= 0;
    });
    if (record == end)
        throw std::runtime_error("Greenhenge display record is missing");
    SceneLayerSource body;
    body.animation.resource = id;
    body.animation.fixedFrame = unsigned(record->argument);
    body.animation.fixedFrameOffset = reconstruction::spriteOffset(*record, width, view);
    return body;
}

assets::MapAsset terrain(const std::vector<std::byte>& frozen) {
    const auto snapshot = reconstruction::decode_route_world(frozen);
    const auto& d = snapshot->dimensions;
    assets::MapAsset map;
    map.width = unsigned(d.x);
    map.height = unsigned(d.y);
    map.layers = unsigned(d.z);
    for (const auto& cell : snapshot->cells) {
        const auto word = [](std::byte low, std::byte high) {
            return std::uint16_t(std::to_integer<unsigned>(low) |
                                 (std::to_integer<unsigned>(high) << 8));
        };
        // The crop contains resolved terrain definitions. It has no live
        // controller for the captured linked-tile or occupant references.
        map.cells.push_back({word(cell.unknown_00[0], cell.unknown_00[1]),
                             {0xffff, 0xffff, 0xffff},
                             word(cell.unknown_06[2], cell.unknown_06[3]),
                             std::uint16_t(word(std::byte(cell.flags_0a), cell.unknown_0b) & ~8)});
    }
    return map;
}

// The observer projects the session's active graph in the same field order
// as the original startup capture, including unused connection slots.
QVariantMap graphObservation(const sandbox::GreenhengeSession& session) {
    QByteArray rows;
    const auto& graph = session.regions();
    rows.reserve(qsizetype(graph.size()) * 520);
    const auto word = [&](std::uint32_t value) {
        for (unsigned shift = 0; shift < 32; shift += 8)
            rows.append(char(std::uint8_t(value >> shift)));
    };
    int connections = 0;
    for (const auto& region : graph) {
        word(region.position.x);
        word(region.position.y);
        word(region.position.z);
        for (const auto& edge : region.connections) {
            connections += edge.cost != 0;
            word(edge.cost);
            word(edge.destination);
            for (auto byte : edge.clearance)
                rows.append(char(byte));
        }
        word(region.parameter);
    }
    return {{"assembled_at_startup", session.assembledAtStartup()}, {"regions", int(graph.size())},
            {"connections", connections}, {"active_bytes", int(rows.size())},
            {"sha256", QString::fromLatin1(QCryptographicHash::hash(rows, QCryptographicHash::Sha256).toHex())}};
}

QVariantMap endpointObservation(const sandbox::GreenhengeRegionalPlan& plan) {
    const auto point = [](reconstruction::combat::Cell p) { return QVariantList{p.x, p.y, p.z}; };
    QVariantList endpoints, probes;
    for (const auto& e : plan.endpoints)
        endpoints.push_back(QVariantMap{{"point", point(e.point)}, {"region", e.region}});
    for (const auto& p : plan.probes) {
        const auto* kind = p.kind == sandbox::GreenhengeLookupKind::legality ? "legality" :
            p.kind == sandbox::GreenhengeLookupKind::line ? "line" : "bounded_route";
        probes.push_back(QVariantMap{{"kind", QString::fromLatin1(kind)}, {"from", point(p.from)},
                                     {"to", point(p.to)}, {"accepted", p.accepted}});
    }
    return {{"endpoints", endpoints}, {"probes", probes}};
}

struct GreenhengeSceneInput {
    QString startupTerrainHash;
    sandbox::GreenhengePlannerInput planner;
    std::vector<std::byte> crop;
    bool installedCrop;
};

GreenhengeSceneInput readSceneInput(const std::filesystem::path& install,
                                   const std::optional<std::filesystem::path>& terrainFile) {
    QString terrainHash;
    const auto observeTerrain = [&](const auto& projection) {
        const QByteArrayView bytes(reinterpret_cast<const char*>(projection.data()), qsizetype(projection.size()));
        terrainHash = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    };
    auto planner = terrainFile ? sandbox::readGreenhengePlanner(install, *terrainFile, observeTerrain)
                               : sandbox::readInstalledGreenhengePlanner(install, observeTerrain);
    const bool installed = !planner.movementCrop.empty();
    auto crop = installed ? std::move(planner.movementCrop) : sandbox::readFrozenNavigationBytes(terrainFile.value().string());
    return {std::move(terrainHash), std::move(planner), std::move(crop), installed};
}

class GreenhengeScene {
    QString startupTerrainHash_;
    bool installedCrop_;
    sandbox::GreenhengeSession location_;
    render::GlBlitter gl_;
    std::unique_ptr<SceneSession> scene_;
    std::vector<SceneTypeProfile> profiles_;
    SceneLayerSource wizardBody_;
    std::uint64_t epoch_ = 1, revision_ = 0;

    GreenhengeScene(const std::filesystem::path& install, GreenhengeSceneInput input)
        : startupTerrainHash_(std::move(input.startupTerrainHash)),
          installedCrop_(input.installedCrop), location_(input.crop, std::move(input.planner), installedCrop_) {
        auto store = assets::AssetStore::create(install);
        if (const auto* error = std::get_if<assets::Error>(&store))
            throw std::runtime_error(error->detail);
        auto assets = std::get<mnm::assets::AssetStore>(std::move(store));
        profiles_.push_back({game::Family::creature, 7, {}, 2, false,
                             {fixedBody(assets, unicorn, unicornAnimation, 2)}});
        wizardBody_ = fixedBody(assets, cornelius, wizardAnimation, 1);
        auto map = terrain(input.crop);
        SceneManifest manifest;
        manifest.terrain = {assets::ResourceKind::terrain, "celtic/plains"};
        manifest.assets = {
            {manifest.terrain,
             {assets::ResourceImageFormat::sprite, "Realms/Celtic/Plains/Terrain.spr",
              {}, "Realms/Celtic/Plains/Terrain.ttd", {}}},
            {unicorn, {assets::ResourceImageFormat::sprite, "Creatures/Unicorn.spr",
                       unicornAnimation, {}, {}}},
            {cornelius, {assets::ResourceImageFormat::sprite, "Creatures/celticwizard.spr",
                         wizardAnimation, {}, {}}}};
        manifest.viewport = {0, 0, 768, 432};
        manifest.autoFocus = false;
        manifest.camera.view = view;
        manifest.lightPlayer = -1;
        manifest.admission.forceVisible = true;
        reconstruction::setTerrainCameraCellPosition(
            manifest.camera, map.width, map.height, map.layers, map.width / 2, map.height / 2, 6);
        scene_ = std::make_unique<SceneSession>(
            gl_, std::move(assets), std::move(manifest),
            SceneSessionLimits{}, std::move(map));
    }

    QImage render(const sandbox::GreenhengeSession& location, std::uint64_t epoch) {
        game::CombatState presence;
        game::Fighter regus;
        regus.actor = location.actor();
        presence.fighters.push_back(regus);
        auto snapshot = movementSceneSnapshot(location.movement(), presence, profiles_,
                                              epoch, ++revision_);
        const auto p = location.corneliusPosition();
        const auto origin = location.origin();
        SceneEntitySource wizard;
        wizard.identity = {game::Family::creature, 1, 1};
        wizard.health = 1;
        wizard.cell = {p.x - origin.x, p.y - origin.y, p.z};
        wizard.fine = {wizard.cell.x * 32, wizard.cell.y * 32, wizard.cell.z * 16};
        wizard.layers.push_back(wizardBody_);
        snapshot.entities.push_back(std::move(wizard));
        scene_->render(scene_->prepare(std::move(snapshot)));
        return scene_->present();
    }

public:
    GreenhengeScene(const std::filesystem::path& install, const std::optional<std::filesystem::path>& frozen)
        : GreenhengeScene(install, readSceneInput(install, frozen)) {}
    bool installedCrop() const { return installedCrop_; }
    const QString& startupTerrainHash() const { return startupTerrainHash_; }
    const sandbox::GreenhengeSession& location() const { return location_; }
    render::Driver driver() const { return gl_.driver(); }
    QImage frame() { return render(location_, epoch_); }
    QImage step(int direction = 0) {
        location_.step(direction);
        return frame();
    }
    QImage load(const std::filesystem::path& path) {
        auto restored = location_;
        restored.load(path);
        // Rebase scene revision ordering when loading an earlier World tick.
        auto image = render(restored, ++epoch_);
        location_ = std::move(restored);
        return image;
    }
};

std::filesystem::path checkpointPath(const QString& path) {
    return std::filesystem::u8path(path.toUtf8().toStdString());
}

class Viewer final : public QWidget {
    GreenhengeScene scene_;
    QTimer timer_;
    QLabel* canvas_ = new QLabel;
    QLabel* status_ = new QLabel;
    QPushButton* step_ = new QPushButton("Step");
    QPushButton* play_ = new QPushButton("Play");
    QPushButton* save_ = new QPushButton("Save");
    QPushButton* west_ = new QPushButton("Move west");
    QPushButton* east_ = new QPushButton("Move east");
    QLabel* cornelius_ = new QLabel;

    void updateControls() {
        const auto& location = scene_.location();
        play_->setText(timer_.isActive() ? "Pause" : "Play");
        play_->setEnabled(!location.finished());
        step_->setEnabled(!timer_.isActive() && !location.finished());
        save_->setEnabled(location.canSave());
        west_->setEnabled(!timer_.isActive() && !location.finished());
        east_->setEnabled(west_->isEnabled());
    }

    void pause() {
        timer_.stop();
        updateControls();
    }

    template<class Action> void perform(Action action) {
        try {
            action();
        } catch (const std::exception& error) {
            pause();
            status_->setText(QString::fromUtf8(error.what()));
        }
    }

    void display(const QImage& frame, const QString& action = {}) {
        const auto& location = scene_.location();
        canvas_->setFixedSize(frame.size());
        canvas_->setPixmap(QPixmap::fromImage(frame));
        if (location.finished())
            pause();
        const auto prefix = action.isEmpty() ? QString{} : action + " · ";
        const auto& actor = *location.movement().world().find(location.actor());
        const auto origin = location.origin();
        if (location.movesIssued() && !location.movement().world().state().tick) {
            const auto destination = location.movement().world().state().pending.front().destination.value();
            status_->setText(QString::fromUtf8("Tick %1 · Planner ordered Regus to (%2, %3, %4)")
                .arg(location.tick()).arg(destination.x + origin.x).arg(destination.y + origin.y).arg(destination.z));
        } else {
            const auto pose = !location.hasOrder() ? "Tick %1 · Regus waits for Cornelius at (%2, %3, %4)" :
                location.finished() ? "Tick %1 · Regus arrived at (%2, %3, %4)" :
                                      "Tick %1 · Regus at (%2, %3, %4)";
            status_->setText(prefix + QString::fromUtf8(pose)
                .arg(location.tick()).arg(actor.x + origin.x).arg(actor.y + origin.y).arg(actor.z));
        }
        const auto p = location.corneliusPosition();
        cornelius_->setText(QString("Cornelius at (%1, %2, %3)").arg(p.x).arg(p.y).arg(p.z));
        setProperty("campaignActivationTick", location.activationTick());
        setProperty("campaignMovesIssued", location.movesIssued());
        setProperty("campaignPlannerCost", location.plannerCost());
        QVariantList path;
        for (int region : location.regionalPath())
            path.append(region);
        if (property("campaignRegionalPath").toList() != path ||
            !property("campaignEndpointLookupTrace").isValid())
            setProperty("campaignEndpointLookupTrace", endpointObservation(location.regionalPlan()));
        setProperty("campaignRegionalPath", path);
        updateControls();
    }

    void save() {
        pause();
        QFileDialog dialog(this, "Save Greenhenge");
        dialog.setOption(QFileDialog::DontUseNativeDialog);
        dialog.setOption(QFileDialog::DontConfirmOverwrite);
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setNameFilter("Native campaign checkpoint (*.mnw)");
        dialog.setDefaultSuffix("mnw");
        if (dialog.exec() != QDialog::Accepted)
            return;
        const auto path = checkpointPath(dialog.selectedFiles().front());
        perform([&] {
            const bool overwrite = std::filesystem::exists(path);
            if (overwrite && QMessageBox::question(this, "Replace checkpoint?",
                    "Replace the selected Greenhenge checkpoint?",
                    QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
                return;
            const auto result = scene_.location().save(path, overwrite);
            status_->setText(result.durable ? QString("Saved tick %1").arg(scene_.location().tick())
                                            : QString::fromStdString(result.detail));
        });
    }

    void load() {
        pause();
        const auto path = QFileDialog::getOpenFileName(
            this, "Load Greenhenge", {}, "Native campaign checkpoint (*.mnw)", nullptr,
            QFileDialog::DontUseNativeDialog);
        if (!path.isEmpty())
            perform([&] { display(scene_.load(checkpointPath(path)), "Loaded"); });
    }

public:
    Viewer(const std::filesystem::path& install, const std::optional<std::filesystem::path>& frozen)
        : scene_(install, frozen) {
        setWindowTitle("Native Greenhenge · Regus");
        setProperty("openGLRenderer", QString::fromStdString(scene_.driver().renderer));
        setProperty("campaignStartupGraph", graphObservation(scene_.location()));
        setProperty("campaignInstalledStartupTerrain", scene_.location().installedStartupTerrain());
        setProperty("campaignInstalledEventBinding", !frozen.has_value());
        setProperty("campaignInstalledMovementCrop", scene_.installedCrop());
        setProperty("campaignInstalledEndpointLookup", scene_.location().installedEndpointLookup());
        setProperty("campaignStartupTerrainSha256", scene_.startupTerrainHash());
        auto* layout = new QVBoxLayout(this);
        auto* controls = new QHBoxLayout;
        auto* loadButton = new QPushButton("Load");
        canvas_->setObjectName("greenhengeCanvas");
        status_->setObjectName("greenhengeStatus");
        controls->addWidget(step_);
        controls->addWidget(play_);
        controls->addWidget(save_);
        controls->addWidget(loadButton);
        controls->addWidget(status_, 1);
        layout->addLayout(controls);
        auto* movement = new QHBoxLayout;
        cornelius_->setObjectName("greenhengeCornelius");
        movement->addWidget(west_);
        movement->addWidget(east_);
        movement->addWidget(cornelius_, 1);
        layout->addLayout(movement);
        layout->addWidget(canvas_, 0, Qt::AlignLeft);
        const auto advance = [this] { perform([&] { display(scene_.step()); }); };
        connect(step_, &QPushButton::clicked, this, advance);
        connect(west_, &QPushButton::clicked, this, [this] {
            perform([&] { display(scene_.step(-1)); });
        });
        connect(east_, &QPushButton::clicked, this, [this] {
            perform([&] { display(scene_.step(1)); });
        });
        connect(&timer_, &QTimer::timeout, this, advance);
        connect(play_, &QPushButton::clicked, this, [this] {
            if (timer_.isActive())
                pause();
            else {
                timer_.start(50);
                updateControls();
            }
        });
        connect(save_, &QPushButton::clicked, this, [this] { save(); });
        connect(loadButton, &QPushButton::clicked, this, [this] { load(); });
        display(scene_.frame());
    }
};
} // namespace

std::unique_ptr<QWidget> openGreenhengeViewer(const std::filesystem::path& install,
                                            const std::optional<std::filesystem::path>& terrain) {
    return std::make_unique<Viewer>(install, terrain);
}
} // namespace mnm::scene
