#include "../apps/scene-session/greenhenge_viewer.hpp"

#include <QApplication>
#include <QCryptographicHash>
#include <QFileDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTest>
#include <QTimer>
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
    require(canvas && status, "Missing viewer frame or status");
    const auto image = canvas->pixmap().toImage().convertToFormat(QImage::Format_RGBA8888);
    require(!image.isNull(), "The viewer did not display a frame");
    const auto pixels = QByteArrayView(reinterpret_cast<const char*>(image.constBits()),
                                       image.sizeInBytes());
    const auto hash = QCryptographicHash::hash(pixels, QCryptographicHash::Sha256);
    return {{"status", status->text()}, {"pixels_sha256", QString::fromLatin1(hash.toHex())}};
}

QJsonObject observe(QWidget& viewer, int tick, const QString& prefix = {}) {
    const auto current = frame(viewer);
    require(current["status"].toString().startsWith(prefix + QString("Tick %1 · ").arg(tick)),
            "The viewer displayed a different tick");
    return current;
}
} // namespace

int main(int argc, char** argv) try {
    QApplication application(argc, argv);
    require(argc == 5 || argc == 6, "Usage: greenhenge-viewer-test MODE INSTALL TERRAIN SAVE [INVALID_SAVE]");
    const QString mode = argv[1];
    auto viewer = mnm::scene::openGreenhengeViewer(argv[2], argv[3]);
    viewer->show();
    require(QTest::qWaitForWindowExposed(viewer.get()), "Viewer window was not exposed");
    auto& step = button(*viewer, "Step");
    const auto initial = observe(*viewer, 2);
    const auto moves = [&] { return viewer->property("campaignMovesIssued").toUInt(); };
    const auto cost = [&] { return viewer->property("campaignPlannerCost").toInt(); };
    require(initial["status"].toString() == "Tick 2 · Regus awaits planner at (13, 29, 7)" &&
            !button(*viewer, "Save").isEnabled() && moves() == 0 && cost() == -1,
            "The fresh viewer ran the planner before Step");
    QJsonObject installation;
    QJsonArray preSaveFrames;
    QJsonArray frames;
    bool rejected = false;
    if (mode == "load") {
        require(argc == 6, "Missing invalid checkpoint");
        choose(*viewer, "Load", argv[5]);
        const auto refused = frame(*viewer);
        rejected = refused["pixels_sha256"] == initial["pixels_sha256"] &&
                   refused["status"] != initial["status"] && step.isEnabled();
        require(rejected, "A rejected checkpoint displaced the current frame");
        choose(*viewer, "Load", argv[4]);
        frames.append(observe(*viewer, 33, "Loaded · "));
        require(moves() == 0 && cost() == -1, "Fresh Load ran selection or issued a Move");
    } else {
        require(mode == "save" || mode == "control", "Unknown viewer test mode");
        QTest::mouseClick(&step, Qt::LeftButton);
        installation = observe(*viewer, 2);
        require(installation["status"].toString() == "Tick 2 · Planner ordered Regus to (23, 29, 6)" &&
                installation["pixels_sha256"] == initial["pixels_sha256"] && moves() == 1 && cost() > 0 &&
                !button(*viewer, "Save").isEnabled(), "The planner did not install one Move before World advance");
        for (int tick = 3; tick <= 33; ++tick) {
            QTest::mouseClick(&step, Qt::LeftButton);
            const auto current = observe(*viewer, tick);
            preSaveFrames.append(current);
            if (tick == 33)
                frames.append(current);
        }
    }
    if (mode == "save") {
        choose(*viewer, "Save", argv[4]);
        require(frame(*viewer)["status"].toString() == "Saved tick 33", "Save was not committed");
        require(frame(*viewer)["pixels_sha256"] == frames[0].toObject()["pixels_sha256"],
                "Save displaced the displayed actor");
    } else {
        for (int tick = 34; tick <= 74; ++tick) {
            QTest::mouseClick(&step, Qt::LeftButton);
            frames.append(observe(*viewer, tick));
        }
        require(!step.isEnabled() && !button(*viewer, "Play").isEnabled() &&
                frames.last().toObject()["status"].toString() == "Tick 74 · Regus arrived at (23, 29, 6)",
                "Regus did not complete the interaction once at tick 74");
        QTest::mouseClick(&step, Qt::LeftButton);
        require(frame(*viewer) == frames.last().toObject(), "Completed interaction advanced again");
    }
    const auto issued = moves();
    const auto searchCost = cost();
    require(issued == (mode == "load" ? 0u : 1u), "Unexpected Move count after continuation");
    viewer->close();
    const QJsonObject report{{"mode", mode}, {"initial", initial}, {"frames", frames},
        {"installation", installation}, {"pre_save_frames", preSaveFrames},
        {"moves_issued", int(issued)}, {"regional_cost", searchCost}, {"invalid_save_rejected", rejected},
        {"renderer", QJsonValue::fromVariant(viewer->property("openGLRenderer"))}};
    std::cout << QJsonDocument(report).toJson(QJsonDocument::Compact).toStdString();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
