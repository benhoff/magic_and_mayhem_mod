#include "../apps/scene-session/greenhenge_viewer.hpp"
#include "../apps/world-sandbox/greenhenge_planner.hpp"

#include <QApplication>
#include <QCryptographicHash>
#include <QFileDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QVariant>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTest>
#include <QTimer>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool ok, const char* error) {
    if (!ok)
        throw std::runtime_error(error);
}

QPushButton& button(QWidget& widget, const QString& text) {
    for (auto* found : widget.findChildren<QPushButton*>())
        if (found->text() == text)
            return *found;
    throw std::runtime_error("Missing viewer button");
}

void choose(QWidget& widget, const QString& action, const QString& path) {
    bool chosen = false;
    QTimer answer;
    QObject::connect(&answer, &QTimer::timeout, &widget, [&] {
        auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
        if (!dialog)
            return;
        auto* name = dialog->findChild<QLineEdit*>("fileNameEdit");
        require(name, "Missing checkpoint filename field");
        name->setText(path);
        chosen = true;
        answer.stop();
        QTest::keyClick(name, Qt::Key_Return);
    });
    answer.start(20);
    QTest::mouseClick(&button(widget, action), Qt::LeftButton);
    require(chosen, "Checkpoint file dialog did not open");
}

QJsonObject frame(QWidget& viewer) {
    auto* canvas = viewer.findChild<QLabel*>("greenhengeCanvas");
    auto* status = viewer.findChild<QLabel*>("greenhengeStatus");
    auto* cornelius = viewer.findChild<QLabel*>("greenhengeCornelius");
    require(canvas && status && cornelius, "Missing viewer frame or status");
    const auto image = canvas->pixmap().toImage().convertToFormat(QImage::Format_RGBA8888);
    require(!image.isNull(), "The viewer did not display a frame");
    const auto pixels = QByteArrayView(reinterpret_cast<const char*>(image.constBits()),
                                       image.sizeInBytes());
    const auto hash = QCryptographicHash::hash(pixels, QCryptographicHash::Sha256);
    return {{"status", status->text()}, {"cornelius", cornelius->text()},
            {"pixels_sha256", QString::fromLatin1(hash.toHex())}};
}

QJsonObject observe(QWidget& viewer, int tick, const QString& prefix = {}) {
    const auto current = frame(viewer);
    require(current["status"].toString().startsWith(prefix + QString("Tick %1 · ").arg(tick)),
            "The viewer displayed a different tick");
    return current;
}
QJsonArray boundedRouteControls(const char* installation, const char* terrain) {
    using mnm::reconstruction::combat::Cell;
    const auto lookup = mnm::sandbox::readGreenhengePlanner(installation, terrain).lookup;
    const auto point = [](Cell p) { return QJsonArray{p.x, p.y, p.z}; };
    const auto probe = [&](Cell from, Cell to) {
        return QJsonObject{{"from", point(from)}, {"to", point(to)},
                           {"accepted", lookup.boundedRoute(from, to)}};
    };
    return {probe({13, 29, 7}, {14, 29, 7}), probe({23, 29, 6}, {23, 30, 6}),
            probe({23, 29, 6}, {27, 27, 9}), probe({13, 29, 7}, {80, 29, 7})};
}
} // namespace

int main(int argc, char** argv) try {
    if (argc == 5 && std::string_view(argv[1]) == "crop") {
        const auto planner = mnm::sandbox::readGreenhengePlanner(argv[2], argv[3]);
        require(!planner.movementCrop.empty(), "The planner did not assemble a movement crop");
        std::ofstream output(argv[4], std::ios::binary);
        output.write(reinterpret_cast<const char*>(planner.movementCrop.data()), planner.movementCrop.size());
        output.close();
        require(bool(output), "Could not write generated crop for comparison");
        return 0;
    }

    QApplication application(argc, argv);
    require(argc == 5 || argc == 6, "Usage: greenhenge-viewer-test MODE INSTALL TERRAIN SAVE [INVALID_SAVE]");
    const QString mode = argv[1];
    auto viewer = mnm::scene::openGreenhengeViewer(argv[2], argv[3]);
    viewer->show();
    require(QTest::qWaitForWindowExposed(viewer.get()), "Viewer window was not exposed");
    auto& step = button(*viewer, "Step");
    const auto initial = observe(*viewer, 0);
    const auto moves = [&] { return viewer->property("campaignMovesIssued").toUInt(); };
    const auto cost = [&] { return viewer->property("campaignPlannerCost").toInt(); };
    const auto regionPath = [&] { return QJsonArray::fromVariantList(viewer->property("campaignRegionalPath").toList()); };
    const auto activated = [&] { return viewer->property("campaignActivationTick").toInt(); };
    const auto canSave = [&] { return button(*viewer, "Save").isEnabled(); };
    const auto click = [&](const QString& label) { QTest::mouseClick(&button(*viewer, label), Qt::LeftButton); };
    const auto assertOutside = [&](const QJsonObject& current, int tick, int x) {
        require(current["status"].toString() == QString("Tick %1 · Regus waits for Cornelius at (13, 29, 7)").arg(tick)
                && current["cornelius"].toString() == QString("Cornelius at (%1, 33, 6)").arg(x)
                && !canSave() && moves() == 0 && cost() == -1 && regionPath().isEmpty() && activated() == -1,
                "The event activated outside the named area");
    };
    assertOutside(initial, 0, 24);
    const bool legacy = mode == "legacy-load";
    const bool loading = mode.endsWith("load");
    const bool saving = mode.endsWith("save");
    const int delay = mode.startsWith("delayed-") ? 5 : 0;
    const int triggerTick = 2 + delay;
    const int saveTick = 33 + delay;
    const int arrivalTick = 74 + delay;
    require(loading || saving || mode == "control", "Unknown viewer test mode");

    QJsonObject installation;
    QJsonArray selectedPath;
    QJsonArray outsideFrames;
    QJsonArray preSaveFrames;
    QJsonArray frames;
    bool rejected = false;
    if (loading) {
        require(argc == 6, "Missing invalid checkpoint");
        choose(*viewer, "Load", argv[5]);
        const auto refused = frame(*viewer);
        rejected = refused["pixels_sha256"] == initial["pixels_sha256"] &&
                   refused["status"] != initial["status"] && step.isEnabled();
        require(rejected, "A rejected checkpoint displaced the current frame");
        choose(*viewer, "Load", argv[4]);
        const auto first = observe(*viewer, saveTick, "Loaded · ");
        require(first["cornelius"].toString() ==
                    (legacy ? "Cornelius at (27, 33, 6)" : "Cornelius at (25, 33, 6)") &&
                moves() == 0 && cost() == -1 && regionPath().isEmpty() && activated() == triggerTick,
                "Fresh Load did not restore both continuations without selection");
        frames.append(first);
    } else {
        click("Move east");
        for (int tick = 1; tick < triggerTick; ++tick) {
            if (tick > 1)
                click("Step");
            const auto current = observe(*viewer, tick);
            assertOutside(current, tick, 25);
            outsideFrames.append(current);
        }
        click("Move east");
        installation = observe(*viewer, triggerTick);
        selectedPath = regionPath();
        require(installation["status"].toString() ==
                    QString("Tick %1 · Planner ordered Regus to (23, 29, 6)").arg(triggerTick) &&
                installation["cornelius"].toString() == "Cornelius at (26, 33, 6)" &&
                installation["pixels_sha256"] != outsideFrames.last().toObject()["pixels_sha256"] &&
                moves() == 1 && cost() > 0 && activated() == triggerTick && !canSave(),
                "Crossing into the area did not install one Move before World advance");
        for (int tick = triggerTick + 1; tick <= saveTick; ++tick) {
            // Leave, re-enter, then park Cornelius outside before Save.
            if (tick == triggerTick + 1 || tick == triggerTick + 3)
                click("Move west");
            else if (tick == triggerTick + 2)
                click("Move east");
            else
                click("Step");
            const auto current = observe(*viewer, tick);
            require(moves() == 1 && activated() == triggerTick, "Regus was dispatched more than once");
            preSaveFrames.append(current);
            if (tick == saveTick)
                frames.append(current);
        }
    }
    if (saving) {
        choose(*viewer, "Save", argv[4]);
        require(frame(*viewer)["status"].toString() == QString("Saved tick %1").arg(saveTick),
                "Save was not committed");
        require(frame(*viewer)["pixels_sha256"] == frames[0].toObject()["pixels_sha256"],
                "Save displaced the displayed actors");
    } else {
        for (int tick = saveTick + 1; tick <= arrivalTick; ++tick) {
            click("Step");
            frames.append(observe(*viewer, tick));
        }
        require(!step.isEnabled() && !button(*viewer, "Play").isEnabled() &&
                frames.last().toObject()["status"].toString() ==
                    QString("Tick %1 · Regus arrived at (23, 29, 6)").arg(arrivalTick),
                "Regus did not complete the interaction once after the trigger");
        click("Step");
        require(frame(*viewer) == frames.last().toObject(), "Completed interaction advanced again");
    }
    const auto issued = moves();
    const auto searchCost = cost();
    const auto trigger = activated();
    require(regionPath() == selectedPath, "The regional path changed after installation");
    require(issued == (loading ? 0u : 1u), "Unexpected Move count after continuation");
    viewer->close();
    const auto boundedRoutes = mode == "control" ? boundedRouteControls(argv[2], argv[3]) : QJsonArray{};
    const QJsonObject report{{"mode", mode}, {"initial", initial}, {"frames", frames},
        {"installation", installation}, {"pre_save_frames", preSaveFrames}, {"outside", outsideFrames},
        {"moves_issued", int(issued)}, {"activation_tick", trigger}, {"regional_cost", searchCost},
        {"regional_path", selectedPath}, {"invalid_save_rejected", rejected},
        {"startup_graph", QJsonValue::fromVariant(viewer->property("campaignStartupGraph"))},
        {"installed_startup_terrain", viewer->property("campaignInstalledStartupTerrain").toBool()},
        {"installed_movement_crop", viewer->property("campaignInstalledMovementCrop").toBool()},
        {"installed_endpoint_lookup", viewer->property("campaignInstalledEndpointLookup").toBool()},
        {"endpoint_lookup", QJsonValue::fromVariant(viewer->property("campaignEndpointLookupTrace"))},
        {"bounded_route_controls", boundedRoutes},
        {"startup_terrain_sha256", viewer->property("campaignStartupTerrainSha256").toString()},
        {"renderer", QJsonValue::fromVariant(viewer->property("openGLRenderer"))}};
    std::cout << QJsonDocument(report).toJson(QJsonDocument::Compact).toStdString();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
