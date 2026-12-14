// Opt-in driver for a disposable Xwayland display. Uses the production widget
// and real XTest pointer input. Session access below is read-only.
#include "../apps/scene-session/battle_viewer.hpp"
#include "skirmish-policy.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../apps/command-session/native_owner_sources.hpp"
#include <QApplication>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QLabel>
#include <QLayout>
#include <QLibrary>
#include <QLineEdit>
#include <QPushButton>
#include <QThread>
#include <QTimer>
#include <algorithm>
#include <iostream>
#include <set>
#include <X11/Xlib.h>
#include <X11/keysym.h>

namespace {
using namespace mnm;
using namespace mnm::scene;
namespace fs = std::filesystem;

void check(bool condition, const std::string &reason) {
  if (!condition)
    throw std::runtime_error(reason);
}

void saveFrame(const EncounterScene &scene, const fs::path &dir, const char *name) {
  const auto base = (dir / name).string();
  check(scene.save(base + ".mnw").durable, "save failed");
  check(scene.present().save(QString::fromStdString(base + ".png")), "image failed");
}

void reference(const fs::path &install, const fs::path &save, const fs::path &out) {
  auto scene = EncounterScene::open(install, save);
  std::cout << scene.driver().renderer << std::endl;
  check(!scene.battle(), "AI fixture acquired player control");
  std::set<unsigned> bodies, spells, wizardFrames;
  const auto first = scene.tick();
  for (;;) {
    const auto &c = scene.committed();
    const auto &w = *c.native.wizards;
    for (const auto &entry : scene.frame().queue) {
      if (!entry.actor || !entry.draw.visible)
        continue;
      const auto id = *entry.actor;
      const bool creature = id.family == game::Family::creature;
      const auto pose = scene.scene().animationSnapshot(id, creature ? 0 : 3);
      check(pose.frame == entry.draw.frame, "ANI frame");
      if (creature) {
        const auto &a = c.world.creatures.at(id.slot).ai;
        const auto &body = c.native.animation.at(id.slot).body;
        const auto record = body.state.forward.displayedRecord;
        check(id.generation == c.generations.at(id.slot) && a.active &&
              entry.draw.resource.name == (a.type == 0 ? "greek-male" : "crocodile") &&
              pose.sequence == (record ? body.sequence : 288 + c.execution.at(id.slot).animationFacing) &&
              (!record || record == pose.state.forward.displayedRecord), "body identity or pose");
        bodies.insert(id.slot);
        if (a.type == 0)
          wizardFrames.insert(*pose.frame);
      } else {
        const auto &effect = w.effects.at(id.slot);
        check(effect.active && effect.generation == id.generation &&
              effect.animationSequence == pose.sequence &&
              effect.animation.forward.displayedRecord == pose.state.forward.displayedRecord &&
              entry.draw.resource.name == "effects" + std::to_string(effect.animationAsset - 2),
              "effect identity or pose");
        if (spells.insert(effect.spell).second)
          saveFrame(scene, out, "projectile");
      }
    }
    if (scene.tick() == 0 || scene.tick() == 128)
      saveFrame(scene, out, scene.tick() ? "mid" : "start");
    if (scene.tick() == 160) {
      check(first || (bodies.size() == 8 && wizardFrames.size() > 1 && spells.count(73) &&
                      w.summons == 2 && w.impacts), "missing mixed draws");
      saveFrame(scene, out, "end");
      std::cout << "mixed through " << scene.tick() << " wizard frames " << wizardFrames.size()
                << " impacts " << w.impacts << std::endl;
      return;
    }
    check(scene.tick() < 160, "unexpected start");
    scene.step();
  }
}

// Stop issuing spells at tick 175 and let the same battle run on. Verify
// generation-independent occupation, including a dead body still on the tile.
void turnover(const fs::path &checkpoint) {
  auto saved = game::readSnapshot(checkpoint);
  check(saved.tick == 175 && encounter::isManaBattle(saved.campaign), "turnover input");
  auto profile = encounter::decodeInputs(saved.campaign);
  if (encounter::battleMode(saved.campaign) == encounter::BattleMode::veterancy) {
    const auto rules = encounter::runtime(profile);
    rules->validate(saved);
    const auto c = command_session::decode(saved.systems);
    check(!encounter::veterancy(c, {0, c.generations.at(0)}), "wizard acquired a creature rank");
    // MNMECB02 has eight generation/XP records at the end of the backend.
    for (unsigned test = 0; test < 3; ++test) {
      auto bad = c;
      auto &data = bad.backend;
      if (test == 0)
        data.at(data.size() - 16) ^= 1; // slot 6, wrong generation
      else if (test == 1)
        data.at(data.size() - 60) = 1; // slot 0, wizard
      else
        data.pop_back();
      auto corrupt = saved;
      corrupt.systems = command_session::encode(bad);
      bool refused = false;
      try {
        rules->validate(corrupt);
      } catch (const std::invalid_argument &) {
        refused = true;
      }
      check(refused, "invalid veteran save accepted");
    }
    std::cout << "refused stale XP, wizard XP and truncated records" << std::endl;
  }
  game::World world(0);
  world.restore(std::move(saved));
  game::CreatureRuleSession session(std::move(world), encounter::runtime(profile));
  const auto at = [&](unsigned tick) {
    while (session.world().state().tick < tick)
      session.step();
    return command_session::decode(session.world().state().systems);
  };
  auto c = at(300);
  check(encounter::manaSite(c).player == 6 && c.native.wizards->admission.resource[0] == 145 * 256,
        "mana maximum");
  c = at(699);
  check(!c.world.creatures[6].ai.health && c.world.creatures[6].ai.position == encounter::ManaSite::center &&
        encounter::manaSite(c).control == encounter::ManaControl::neutral, "dead holder");
  const auto pulses = c.native.wizards->regeneration;
  c = at(754);
  check(encounter::manaSite(c).enemy == 5 && c.native.wizards->regeneration == pulses,
        "AI recapture or neutral income");
  c = at(760);
  check(c.native.wizards->regeneration == pulses + 2 && encounter::manaSite(c).enemy == 5,
        "income after recapture");
  const game::Handle original{6, c.generations.at(6)};
  if (encounter::battleMode(profile.bytes) == encounter::BattleMode::veterancy) {
    const auto retired = encounter::veterancy(c, original);
    check(retired && retired->xp == 319 && retired->rank == 3 && !retired->next,
          "lost elite record");
    unsigned tick = 760;
    while (!command_session::nativeWorldSummonAvailable(c, 6) && tick < 1100)
      c = at(++tick);
    check(command_session::nativeWorldSummonAvailable(c, 6), "summon slot still in use");
    game::CreatureIntent cast{{0, c.generations.at(0)}, game::CreatureOrderKind::cast, {}, {}};
    cast.spell = 17;
    session.command(cast);
    c = at(tick);
    const game::Handle replacement{6, c.generations.at(6)};
    auto recruit = encounter::veterancy(c, replacement);
    check(replacement.generation == original.generation + 1 && !encounter::veterancy(c, original) &&
          recruit && !recruit->xp && !recruit->rank && c.world.creatures.at(6).ai.active,
          "summon inherited experience");
    game::CreatureIntent stale{original, game::CreatureOrderKind::clear, {}, {}};
    const auto fresh = game::encodeSnapshot(session.world().state());
    bool rejected = false;
    try {
      session.command(stale);
    } catch (const std::invalid_argument &) {
      rejected = true;
    }
    check(rejected && game::encodeSnapshot(session.world().state()) == fresh, "retired order accepted");
    check(!encounter::targetGroup(session, {replacement, original}, {0, c.generations.at(0)}, false, true)
          && game::encodeSnapshot(session.world().state()) == fresh, "stale guard group accepted");
    std::cout << "slot 6 reused at " << tick << " retired XP " << retired->xp
              << " replacement XP 0" << std::endl;
  }
  std::cout << "cap 145, holder died at 699, AI recaptured at 754, two more pulses" << std::endl;
}

// Fork the actual post-summon state. Combat can block a patrol and send
// the queue back to a stand the actor still occupies (ticks 56 and 62).
void blockedPatrols(const game::State &initial) {
  const auto profile = encounter::decodeInputs(initial.campaign);
  const auto c = command_session::decode(initial.systems);
  const auto handle = [&](unsigned slot) { return game::Handle{slot, c.generations.at(slot)}; };
  for (unsigned slot : {1u, 6u}) {
    game::World world(0);
    world.restore(initial);
    game::CreatureRuleSession session(std::move(world), encounter::runtime(profile));
    const game::Point stand = slot == 1 ? game::Point{4, 2, 3} : game::Point{2, 3, 3};
    check(encounter::targetGroup(session, {handle(2)}, handle(0), false, true) &&
          encounter::moveGroup(session, profile.native, {handle(slot)}, stand,
                               encounter::Formation::line, false, true), "blocked branch orders");
    for (int tick = 0; tick < 80; ++tick)
      session.step();
    const auto after = command_session::decode(session.world().state().systems);
    check(after.execution.at(slot).queuedFlag && after.execution.at(slot).orders.size() == 2 &&
          after.execution.at(2).follow == 0 && after.world.creatures.at(2).ai.position.x < 7,
          "blocked loop or escort");
  }
  std::cout << "blocked patrols 1 and 6, escort 2 through tick 80" << std::endl;
}

enum class ManaPlan { capture, promotion, recovery };

class Player : public QObject {
  bool released = false;
  bool eventFilter(QObject *, QEvent *event) override {
    if (event->type() == QEvent::MouseButtonRelease)
      released = true;
    return false;
  }
  BattleViewer &viewer;
  fs::path out;
  QLabel *canvas;
  Display *display = XOpenDisplay(nullptr);
  QLibrary xtst{"Xtst", 6};
  using Motion = int (*)(Display *, int, int, int, unsigned long);
  using Input = int (*)(Display *, unsigned, int, unsigned long);
  Motion motion = reinterpret_cast<Motion>(xtst.resolve("XTestFakeMotionEvent"));
  Input button = reinterpret_cast<Input>(xtst.resolve("XTestFakeButtonEvent"));
  Input key = reinterpret_cast<Input>(xtst.resolve("XTestFakeKeyEvent"));
  unsigned clicks = 0;

  const EncounterScene &scene() const { return viewer.session(); }
  std::string feedback() const {
    return viewer.findChild<QLabel *>("feedback")->text().toStdString();
  }
  void pointAt(QPoint p) {
    motion(display, -1, p.x(), p.y(), 0);
    Window root, child;
    int x, y, u, v;
    unsigned mask;
    check(XQueryPointer(display, DefaultRootWindow(display), &root, &child, &x, &y, &u, &v, &mask)
          && x == p.x() && y == p.y(), "private pointer mismatch");
  }
  void click(QWidget *widget, QPoint point, bool right = false, bool shift = false) {
    check(widget && widget->isEnabled() && widget->isVisible(), "unavailable control " + feedback());
    released = false;
    widget->installEventFilter(this);
    const auto p = widget->mapToGlobal(point);
    pointAt(p);
    const auto modifier = XKeysymToKeycode(display, XK_Shift_L);
    if (shift)
      key(display, modifier, True, 0);
    button(display, right ? 3 : 1, True, 0);
    button(display, right ? 3 : 1, False, 0);
    if (shift)
      key(display, modifier, False, 0);
    XSync(display, False);
    ++clicks;
    QElapsedTimer wait;
    wait.start();
    do {
      QGuiApplication::sync();
      QThread::msleep(2);
    } while (!released && wait.elapsed() < 15000);
    widget->removeEventFilter(this);
    check(released, "missing release on " + widget->objectName().toStdString());
  }
  QPushButton *control(const char *name) {
    auto *b = viewer.findChild<QPushButton *>(name);
    check(b, name);
    return b;
  }
  void press(const char *name) {
    auto *b = control(name);
    click(b, b->rect().center());
  }
  void actor(unsigned slot, bool right = false, bool shift = false) {
    for (const auto &row : scene().frame().queue) {
      const auto &draw = row.draw;
      if (!row.actor || row.actor->family != game::Family::creature ||
          row.actor->slot != slot || !draw.visible)
        continue;
      const auto &art = scene().scene().resources().resident(draw.resource);
      const auto &f = std::get<assets::Sprite>(art.image).frames.at(draw.frame);
      // Aim inside a solid run, away from the moving edge of the pose.
      auto runs = f.opaqueRuns;
      std::stable_sort(runs.begin(), runs.end(), [](auto lhs, auto rhs) {
        return lhs.right - lhs.left > rhs.right - rhs.left;
      });
      for (auto run : runs) {
        int y = draw.anchorY - f.originY + int(run.row);
        for (unsigned i = 0; i < run.right - run.left; ++i) {
          const auto column = run.left + (run.right - run.left) / 2;
          int x = draw.anchorX - f.originX + int(column) + (i % 2 ? -int(i+1)/2 : int(i)/2);
          if (scene().pickActor(x, y) == row.actor) {
            click(canvas, {x, y}, right, shift);
            return;
          }
        }
      }
    }
    throw std::runtime_error("no exposed actor pixel for " + std::to_string(slot));
  }
  void ground(int column, int row) {
    for (const auto &entry : scene().frame().queue) {
      if (!entry.cell || int(*entry.cell % 1024) != row * 32 + column || !entry.ordinaryTerrainBody)
        continue;
      for (int dy = -32; dy <= 32; dy += 4) {
        const int x = entry.draw.anchorX, y = entry.draw.anchorY + dy;
        if (!canvas->rect().contains(x, y) || scene().pickActor(x, y))
          continue;
        const auto g = scene().scene().pickGround(scene().frame(), x, y).ground;
        if (g && int(g->column) == column && int(g->row) == row) {
          click(canvas, {x, y}, true);
          return;
        }
      }
    }
    throw std::runtime_error("no exposed stand " + std::to_string(column) + "," + std::to_string(row));
  }
  void move() {
    for (const auto &row : scene().frame().queue) {
      if (!row.cell || *row.cell % 1024 != 4 * 32 + 1 || !row.ordinaryTerrainBody)
        continue;
      for (int dy = -32; dy <= 32; dy += 4) {
        const int x = row.draw.anchorX, y = row.draw.anchorY + dy;
        if (scene().pickActor(x, y))
          continue;
        const auto g = scene().scene().pickGround(scene().frame(), x, y).ground;
        if (g && g->column == 1 && g->row == 4) {
          click(canvas, {x, y}, true);
          if (scene().committed().world.creatures.at(6).ai.behavior == 2)
            return;
        }
      }
    }
    throw std::runtime_error("no picked move to (1,4) " + feedback());
  }
  void file(const char *action, const fs::path &path) {
    bool submitted = false;
    std::cout << action << " dialog" << std::endl;
    QTimer timer;
    QElapsedTimer deadline;
    deadline.start();
    const QFileInfo desired(QString::fromStdString(fs::absolute(path).string()));
    QObject::connect(&timer, &QTimer::timeout, [&] {
      auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
      if (!dialog)
        return;
      if (deadline.elapsed() > 10000) {
        dialog->reject();
        return;
      }
      if (dialog->directory().absolutePath() != desired.absolutePath())
        dialog->setDirectory(desired.absolutePath());
      auto *field = dialog->findChild<QLineEdit *>("fileNameEdit");
      if (!field)
        return;
      field->setText(desired.fileName());
      if (dialog->selectedFiles() == QStringList{desired.absoluteFilePath()}) {
        submitted = QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection);
      }
    });
    timer.start(100);
    press(action);
    check(submitted, "file dialog was not submitted");
  }
  void order(unsigned slot) {
    actor(slot);
    check(viewer.selection() && viewer.selection()->slot == slot, "select #" + std::to_string(slot) + " " + feedback());
    actor(3, true);
    check(feedback() == "Ordered Attack #3", "attack " + feedback());
  }
  void spell(const char *name, unsigned target, unsigned cost) {
    auto mana = scene().battle()->mana;
    press(name);
    actor(target);
    check(scene().battle()->mana + cost == mana, std::string(name) + " " + feedback());
  }
  void advance(unsigned tick) {
    while (scene().tick() < tick) {
      const auto before = scene().tick();
      press("Step");
      check(scene().tick() == before + 1, "step " + feedback());
    }
    check(scene().tick() == tick, "unexpected tick");
  }

  // Run long stretches on the viewer clock. Pause early, then use the
  // ordinary Step button for precise decisions independent of frame rate.
  void playThrough(unsigned limit, bool terminal) {
    press("Play");
    QElapsedTimer deadline;
    deadline.start();
    unsigned report = scene().tick();
    while (scene().battle()->result == BattleResult::playing) {
      if (!terminal && scene().tick() + 20 >= limit) {
        press("Play");
        check(control("Play")->text() == "Play", "pause failed");
        advance(limit);
        return;
      }
      QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
      QThread::msleep(2);
      if (scene().tick() >= report + 200) {
        report = scene().tick();
        std::cout << "battle " << report << std::endl;
      }
      check(control("Play")->text() == "Pause" || scene().battle()->result != BattleResult::playing,
            "playback stopped " + feedback());
      check(deadline.elapsed() < 600000 && scene().tick() <= limit, "battle deadline");
    }
    check(terminal, "unexpected early result");
  }

  void focusFire(unsigned count) {
    check(viewer.members().size() == count, "attack group size");
    actor(3, true);
    check(feedback() == "Ordered Attack #3", "focus fire " + feedback());
    for (const auto &id : viewer.members()) {
      const auto &a = scene().committed().world.creatures.at(id.slot).ai;
      check(a.owner == 0 && a.type == 17 && a.target == 3 &&
            (a.behavior == 3 || a.pending == 3), "missing group attack");
    }
  }

  void recoverBattle() {
    const auto veteran = *viewer.selection();
    check(veteran.slot == 6 && scene().tick() == 175, "veteran at fork");
    press("Select all");
    check(viewer.members().size() == 3, "initial group");
    playThrough(699, false);
    check(!scene().selectable(veteran) && viewer.members().size() == 2 &&
          std::find(viewer.members().begin(), viewer.members().end(), veteran) == viewer.members().end() &&
          scene().battle()->power->player < 0 && scene().battle()->power->enemy < 0,
          "dead holder retained selection or income");
    saveFrame(scene(), out, "loss");
    advance(760);
    check(scene().battle()->power->enemy == 5 && scene().battle()->mana == 145,
          "enemy recapture or stored mana");
    press("Summon Crocodile");
    check(scene().battle()->mana == 94, "replacement " + feedback());
    press("Select all");
    const SceneIdentity recruit{game::Family::creature, 6, veteran.generation + 1};
    check(!scene().selectable(veteran) && scene().selectable(recruit) &&
          std::find(viewer.members().begin(), viewer.members().end(), recruit) != viewer.members().end(),
          "replacement selection");
    const auto rank = encounter::veterancy(scene().committed(), {6, recruit.generation});
    check(rank && !rank->xp && !rank->rank, "replacement inherited rank");
    focusFire(3);
    saveFrame(scene(), out, "replacement");
    std::cout << "holder lost 699, AI control and fresh recruit 760, three attackers" << std::endl;
    for (unsigned tick = 762; tick < 776; tick += 2) {
      advance(tick);
      spell("Magic Sphere", 3, 8);
    }
    advance(776);
    check(scene().battle()->result == BattleResult::victory && feedback().find("Victory") == 0 &&
          !control("Play")->isEnabled() && !control("Step")->isEnabled(), "recovery " + feedback());
    saveFrame(scene(), out, "end");
    std::cout << "tactical victory 776" << std::endl;
  }

public:
  Player(BattleViewer &v, fs::path dir)
      : viewer(v), out(std::move(dir)), canvas(v.findChild<QLabel *>("battlefield")) {
    check(display && motion && key && button && canvas, "XTest display");
    std::cout << scene().driver().renderer << std::endl;
    check(scene().driver().renderer.find("Apple M1") != std::string::npos, "private renderer");
  }
  ~Player() { XCloseDisplay(display); }
  void commander(std::optional<fs::path> resume) {
    auto state = [&] { return game::encodeSnapshot(scene().world().state()); };
    if (resume) {
      file("Load", *resume);
      check(viewer.selection() == scene().battle()->wizard && viewer.members().size() == 1,
            "selection persisted");
    } else {
      press("Summon Crocodile");
      const auto initial = state();
      const auto start = canvas->mapToGlobal(QPoint(4, 4));
      const auto end = canvas->mapToGlobal(canvas->rect().bottomRight() - QPoint(4, 4));
      pointAt(start);
      button(display, 1, True, 0);
      pointAt(end);
      button(display, 1, False, 0);
      XSync(display, False);
      QGuiApplication::sync();
      auto selected = [&] {
        std::set<unsigned> slots;
        for (auto id : viewer.members())
          slots.insert(id.slot);
        return slots;
      };
      check(selected() == std::set<unsigned>{1, 2, 6}, "drag group");
      actor(6, false, true);
      actor(3, false, true);
      check(selected() == std::set<unsigned>{1, 2}, "toggle and enemy filter");
      press("Select all");
      check(selected() == std::set<unsigned>{1, 2, 6} && state() == initial, "selection changed World");
      actor(1);
      ground(5, 2);
      check(feedback().find("Ordered Move") == 0, "first move " + feedback());
      actor(2, false, true);
      const auto before = state();
      actor(3, true, true);
      check(state() == before && feedback() == "Order unavailable here", "partial queue");
      ground(8, 4);
      check(state() == before && feedback() == "Order unavailable here", "invalid line");
      ground(5, 2);
      auto destination = [&](unsigned slot) { return scene().committed().world.creatures.at(slot).destination; };
      check(destination(1).y == 2 && destination(2).y == 2 &&
            destination(2).x - destination(1).x == 2, "line " + feedback());
      press("Column");
      ground(10, 5);
      check(destination(1).x == 10 && destination(2).x == 10 &&
            destination(2).y - destination(1).y == 2, "column " + feedback());
      actor(3, true, true);
      for (auto id : viewer.members()) {
        const auto q = scene().ordersFor(id);
        check(q && q->queued.size() == 1 && std::get<SceneIdentity>(q->queued.front()).slot == 3,
              "queued group attack " + feedback());
      }
      actor(3, true);
      for (auto id : viewer.members()) {
        const auto q = scene().ordersFor(id);
        check(q && q->queued.empty() && q->active && std::get<SceneIdentity>(*q->active).slot == 3,
              "group attack " + feedback());
      }
      press("Guard");
      actor(0);
      for (auto id : viewer.members())
        check(scene().ordersFor(id)->guard == scene().battle()->wizard, "group guard");
      actor(3, true);
      for (auto id : viewer.members())
        check(!scene().ordersFor(id)->guard && scene().committed().world.creatures.at(id.slot).ai.target == 3,
              "attack did not replace guard");
      press("Restart");
      press("Summon Crocodile");
      blockedPatrols(scene().world().state());
      actor(6);
      const auto unguarded = state();
      press("Guard");
      actor(3);
      check(state() == unguarded, "guarded enemy");
      press("Guard");
      actor(0);
      check(scene().ordersFor(*viewer.selection())->guard == scene().battle()->wizard,
            "guard " + feedback());
      actor(2);
      press("Patrol");
      ground(6, 1);
      check(scene().ordersFor(*viewer.selection())->patrol, "patrol " + feedback());
      for (int i = 0; i < 20; ++i)
        press("Step");
      press("Select all");
      viewer.layout()->activate();
      const auto summary = viewer.findChild<QLabel *>("selection")->text();
      check(summary.contains("3 selected") && summary.contains("Guard #0") &&
            summary.contains("Patrol"), "commander HUD " + summary.toStdString());
      check(viewer.grab().save(QString::fromStdString((out / "hud.png").string())), "commander capture");
      file("Save", out / "fight.mnw");
    }
    saveFrame(scene(), out, "mid");
    check(scene().tick() == 20 && scene().committed().execution.at(6).follow == 0 &&
          scene().committed().world.creatures.at(2).ai.position.x == 6, "guard or patrol save");
    unsigned home = 0, next = 0;
    for (unsigned tick = 21; tick <= 160; ++tick) {
      press("Step");
      check(scene().tick() == tick, "step " + feedback());
      const auto &c = scene().committed();
      const auto &q = c.execution.at(2);
      const auto position = c.world.creatures.at(2).ai.position;
      check(q.queuedFlag && q.orders.size() == 2, "lost patrol");
      if (!home && position == q.orders.back().destination)
        home = tick;
      if (home && !next && position == q.orders.front().destination)
        next = tick;
    }
    check(home == 143 && next == 159, "patrol did not complete a round trip");
    saveFrame(scene(), out, "end");
    std::cout << "commander save 20, patrol home 143, next lap 159" << std::endl;
  }
  void finishDefeat() {
    const auto wizard = scene().battle()->wizard;
    check(scene().selectable(wizard), "wizard died early");
    press("Step");
    check(scene().battle()->result == BattleResult::defeat && !viewer.selection() &&
          !scene().selectable(wizard) && !control("Play")->isEnabled() &&
          !control("Step")->isEnabled() && feedback().find("Defeat") == 0,
          "defeat or stale selection " + feedback());
    saveFrame(scene(), out, "lost");
    std::cout << "defeat " << scene().tick() << std::endl;
  }
  void enterSeed(const std::string &digits) {
    auto *field = viewer.findChild<QLineEdit *>("seed");
    check(field, "seed control");
    // A new rootful Xwayland server may have no active keyboard window.
    // Synchronize Qt focus and text delivery separately from pointer release.
    XSetInputFocus(display, viewer.winId(), RevertToParent, CurrentTime);
    XSync(display, False);
    QGuiApplication::sync();
    click(field, field->rect().center());
    auto waitFor = [&](auto ready, const char *what) {
      QElapsedTimer timer;
      timer.start();
      do {
        QGuiApplication::sync();
        if (ready())
          return;
        QThread::msleep(5);
      } while (timer.elapsed() < 3000);
      throw std::runtime_error(std::string(what) + " expected " + digits +
                               " observed " + field->text().toStdString());
    };
    waitFor([&] { return field->hasFocus(); }, "seed focus");
    auto type = [&](KeySym symbol, bool down) {
      key(display, XKeysymToKeycode(display, symbol), down, 0);
    };
    type(XK_Control_L, true);
    type(XK_a, true);
    type(XK_a, false);
    type(XK_Control_L, false);
    for (char digit : digits) {
      type(XK_0 + digit - '0', true);
      type(XK_0 + digit - '0', false);
    }
    XSync(display, False);
    waitFor([&] { return field->text().toStdString() == digits; }, "seed entry");
  }
  void inspect(const fs::path &path) {
    file("Load", path);
    check(feedback() == "Battle loaded", "diagnostic load " + feedback());
    const auto &c = scene().committed();
    auto profile = encounter::decodeInputs(scene().world().state().campaign);
    const auto decision = skirmish::result(c) ? skirmish::Decision{} : skirmish::decide(c, profile);
    saveFrame(scene(), out, "diagnostic");
    std::cout << "diagnostic seed " << c.seed << " tick " << scene().tick()
              << " decision " << int(decision.action) << std::endl;
  }
  void skirmishBattle(const fs::path &dir) {
    const auto start = game::readSnapshot(dir / "start.mnw");
    const auto seed = command_session::decode(start.systems).seed;
    const auto profile = encounter::decodeInputs(start.campaign);
    const auto fight = game::readSnapshot(dir / "fight.mnw");
    const auto end = game::readSnapshot(dir / "end.mnw");
    auto matches = [&](const game::State &expected) {
      return game::encodeSnapshot(expected) == game::encodeSnapshot(scene().world().state());
    };
    enterSeed(std::to_string(seed));
    press("New battle");
    check(matches(start), "new seed " + feedback());
    advance(1);
    enterSeed(std::to_string(seed ^ 1u));
    press("Restart");
    check(matches(start), "restart used uncommitted seed");
    while (scene().battle()->result == BattleResult::playing) {
      const auto tick = scene().tick();
      check(tick < end.tick, "viewer missed terminal tick");
      if (tick == fight.tick) {
        check(matches(fight), "viewer diverged before save");
        saveFrame(scene(), out, "mid");
      }
      if (tick % 2 == 0) {
        using skirmish::Action;
        const auto d = skirmish::decide(scene().committed(), profile);
        const auto status = *scene().battle();
        switch (d.action) {
        case Action::wait:
          break;
        case Action::summon:
          press("Summon Crocodile");
          check(scene().battle()->mana + status.summonCost == status.mana, "summon " + feedback());
          break;
        case Action::summonFaun:
          press("Summon Faun");
          check(scene().battle()->mana + status.faunCost == status.mana, "summon faun " + feedback());
          break;
        case Action::bloodLust:
          spell("Blood Lust", d.target.slot, status.bloodLustCost);
          break;
        case Action::capture:
          actor(d.units.front().slot);
          ground(status.power->stand.x, status.power->stand.y);
          check(feedback().find("Ordered Move") == 0, "capture " + feedback());
          break;
        case Action::attack:
          for (unsigned i = 0; i < d.units.size(); ++i)
            actor(d.units[i].slot, false, i != 0);
          check(viewer.members().size() == d.units.size(), "attack selection");
          actor(d.target.slot, true);
          check(feedback() == "Ordered Attack #" + std::to_string(d.target.slot), "attack " + feedback());
          break;
        case Action::cure:
          spell("Cure", d.target.slot, status.cureCost);
          break;
        case Action::sphere:
          spell("Magic Sphere", d.target.slot, status.sphereCost);
          break;
        }
      }
      advance(tick + 1);
    }
    saveFrame(scene(), out, "end");
    check(matches(end), "viewer diverged at result");
    enterSeed(std::to_string(seed ^ 1u));
    press("New battle");
    check(scene().committed().seed != seed, "seed did not change");
    file("Load", dir / "fight.mnw");
    check(matches(fight), "loaded skirmish");
    saveFrame(scene(), out, "loaded");
    press("Restart");
    check(matches(start), "restart after load");
    std::cout << "adaptive seed " << seed << " save " << fight.tick << " end " << end.tick << std::endl;
  }
  void rosterBattle(const std::optional<fs::path> &load) {
    auto state = [&] { return game::encodeSnapshot(scene().world().state()); };
    auto selected = [&] {
      std::set<unsigned> slots;
      for (auto id : viewer.members())
        slots.insert(id.slot);
      return slots;
    };
    if (load) {
      file("Load", *load);
      check(feedback() == "Battle loaded", "roster load " + feedback());
      check(scene().battle()->roster && scene().committed().world.creatures.size() == 10,
            "loaded roster mode");
    } else {
      check(scene().battle()->roster && scene().committed().world.creatures.size() == 10,
            "roster mode");
      check(control("Summon Faun")->isVisible() && control("Blood Lust")->isVisible(),
            "roster spell buttons hidden");
      actor(2);
      const auto faunDetails = viewer.findChild<QLabel *>("selection")->text();
      check(faunDetails.contains("Your Faun #2") && faunDetails.contains("Recruit"),
            "faun selection " + faunDetails.toStdString());
      // Dual-species simultaneous summoning (width-2 Crocodile #6 + width-1 Faun #7).
      const auto mana0 = scene().battle()->mana;
      press("Summon Crocodile");
      check(scene().committed().world.creatures.at(6).ai.active &&
            scene().battle()->mana + scene().battle()->summonCost == mana0,
            "roster summon crocodile " + feedback());
      const auto mana1 = scene().battle()->mana;
      press("Summon Faun");
      check(scene().committed().world.creatures.at(7).ai.active &&
            scene().committed().world.creatures.at(7).ai.type == 19 &&
            scene().battle()->mana + scene().battle()->faunCost == mana1,
            "roster summon faun " + feedback());
      // Duplicate summon refuses without spending mana.
      const auto afterSummons = state();
      press("Summon Faun");
      check(state() == afterSummons, "occupied faun slot spent mana");
      // Select all includes both Crocodiles (#1, #6) and Fauns (#2, #7).
      press("Select all");
      check(selected() == std::set<unsigned>{1, 2, 6, 7}, "roster select all");
      // Mixed-footprint Line & Column formations pack by each unit's actual width.
      actor(1);
      actor(2, false, true);
      check(selected() == std::set<unsigned>{1, 2}, "mixed pair selection");
      auto dest = [&](unsigned slot) { return scene().committed().world.creatures.at(slot).destination; };
      ground(6, 2);
      check(feedback().find("Ordered Move") == 0, "mixed line " + feedback());
      {
        const auto d1 = dest(1), d2 = dest(2);
        const int left = d1.x < d2.x ? 1 : 2;
        const int right = left == 1 ? 2 : 1;
        check(d1.y == 2 && d2.y == 2 &&
              dest(right).x - dest(left).x == int(scene().committed().world.creatures.at(left).width),
              "mixed line spacing");
      }
      press("Column");
      ground(10, 5);
      check(feedback().find("Ordered Move") == 0, "mixed column " + feedback());
      {
        const auto d1 = dest(1), d2 = dest(2);
        const int top = d1.y < d2.y ? 1 : 2;
        const int bot = top == 1 ? 2 : 1;
        check(d1.x == 10 && d2.x == 10 &&
              dest(bot).y - dest(top).y == int(scene().committed().world.creatures.at(top).width),
              "mixed column spacing");
      }
      // Blood Lust refuses wizard/enemy targets and buffs friendly Faun #2.
      const auto beforeBuff = state();
      press("Blood Lust");
      actor(0);
      check(state() == beforeBuff, "Blood Lust accepted wizard");
      press("Blood Lust");
      actor(3);
      check(state() == beforeBuff, "Blood Lust accepted enemy");
      spell("Blood Lust", 2, scene().battle()->bloodLustCost);
      {
        const auto &effects = scene().committed().native.wizards->effects;
        const auto drawn = std::any_of(scene().frame().queue.begin(), scene().frame().queue.end(),
            [&](const auto &row) {
              if (!row.actor || row.actor->family != game::Family::missileEffect || !row.draw.visible)
                return false;
              const auto &effect = effects.at(row.actor->slot);
              return effect.spell == 42 && effect.generation == row.actor->generation &&
                     scene().scene().animationSnapshot(*row.actor, 3).frame == row.draw.frame;
            });
        check(drawn, "Blood Lust missing from cast frame");
      }
      saveFrame(scene(), out, "bloodlust");
      // Duplicate Blood Lust while effect pending refuses.
      const auto afterCast = state();
      press("Blood Lust");
      actor(2);
      check(state() == afterCast, "duplicate pending Blood Lust accepted");
      // Step 1 tick: Blood Lust applies timer94=600 -> decremented to 599 by maintainCreature.
      press("Step");
      check(scene().committed().world.creatures.at(2).ai.bloodLust &&
            scene().committed().maintenance.at(2).timer94 == 599,
            "Blood Lust did not activate");
      actor(2);
      const auto buffedHud = viewer.findChild<QLabel *>("selection")->text();
      check(buffedHud.contains("Your Faun #2") && buffedHud.contains("Blood Lust"),
            "Blood Lust HUD " + buffedHud.toStdString());
      // Test Faun Guard on wizard #0 and mixed-species group attack on enemy #3.
      actor(7);
      press("Guard");
      actor(0);
      check(scene().ordersFor(*viewer.selection())->guard == scene().battle()->wizard,
            "faun guard " + feedback());
      actor(1);
      actor(2, false, true);
      actor(6, false, true);
      actor(3, true);
      check(feedback() == "Ordered Attack #3", "mixed group attack " + feedback());
      advance(30);
      file("Save", out / "fight.mnw");
      check(fs::exists(out / "fight.mnw"), "roster save");
    }
    check(scene().tick() == 30 && scene().committed().world.creatures.at(2).ai.bloodLust,
          "roster mid-battle state");
    saveFrame(scene(), out, "mid");
    check(viewer.grab().save(QString::fromStdString((out / "hud.png").string())), "roster HUD capture");
    // Finish the battle using the adaptive policy through real viewer controls.
    const auto profile = encounter::decodeInputs(scene().world().state().campaign);
    while (scene().battle()->result == BattleResult::playing) {
      const auto tick = scene().tick();
      check(tick < 2000, "roster battle did not finish");
      if (tick % 2 == 0) {
        using skirmish::Action;
        const auto d = skirmish::decide(scene().committed(), profile);
        const auto status = *scene().battle();
        switch (d.action) {
        case Action::wait: break;
        case Action::summon:
          press("Summon Crocodile");
          check(scene().battle()->mana + status.summonCost == status.mana, "roster summon " + feedback());
          break;
        case Action::summonFaun:
          press("Summon Faun");
          check(scene().battle()->mana + status.faunCost == status.mana, "roster faun " + feedback());
          break;
        case Action::bloodLust:
          spell("Blood Lust", d.target.slot, status.bloodLustCost);
          break;
        case Action::capture:
          actor(d.units.front().slot);
          ground(status.power->stand.x, status.power->stand.y);
          check(feedback().find("Ordered Move") == 0, "roster capture " + feedback());
          break;
        case Action::attack:
          for (unsigned i = 0; i < d.units.size(); ++i)
            actor(d.units[i].slot, false, i != 0);
          actor(d.target.slot, true);
          check(feedback() == "Ordered Attack #" + std::to_string(d.target.slot), "roster attack " + feedback());
          break;
        case Action::cure:
          spell("Cure", d.target.slot, status.cureCost);
          break;
        case Action::sphere:
          spell("Magic Sphere", d.target.slot, status.sphereCost);
          break;
        }
      }
      advance(tick + 1);
    }
    saveFrame(scene(), out, "end");
    std::cout << "roster " << (scene().battle()->result == BattleResult::victory ? "victory" : "defeat")
              << " tick " << scene().tick() << " summons " << scene().committed().native.wizards->summons
              << " casts " << scene().committed().native.wizards->casts << std::endl;
  }
  void controls() {
    const auto start = game::encodeSnapshot(scene().world().state());
    const auto image = scene().present();
    XSetInputFocus(display, viewer.winId(), RevertToParent, CurrentTime);
    XSync(display, False);
    QGuiApplication::sync();
    const auto arrow = [this](KeySym code) {
      const auto initial = scene().frame().serial;
      const auto scancode = XKeysymToKeycode(display, code);
      key(display, scancode, True, 0);
      key(display, scancode, False, 0);
      XSync(display, False);
      for (unsigned i = 0; i < 100 && initial == scene().frame().serial; ++i) {
        QThread::msleep(5);
        QGuiApplication::sync();
      }
      check(initial != scene().frame().serial, "arrow input " + feedback());
    };
    arrow(XK_Right);
    check(image != scene().present() && start == game::encodeSnapshot(scene().world().state()),
          "paused pan");
    arrow(XK_Left);
    check(image == scene().present(), "pan back");
    press("Magic Sphere");
    actor(0);
    check(start == game::encodeSnapshot(scene().world().state()), "friendly fire");
    press("Summon Crocodile");
    const auto summoned = game::encodeSnapshot(scene().world().state());
    press("Summon Crocodile");
    check(summoned == game::encodeSnapshot(scene().world().state()), "unavailable summon spent mana");
    actor(6);
    press("Play");
    move();
    actor(3, true, true);
    check(control("Play")->text() == "Pause" &&
          scene().committed().execution.at(6).orders.size() == 2, "live queue " + feedback());
    actor(3, true);
    check(control("Play")->text() == "Pause" && feedback() == "Ordered Attack #3",
          "live attack " + feedback());
    press("Play");
    check(control("Play")->text() == "Play", "pause");
    const auto frozen = game::encodeSnapshot(scene().world().state());
    QThread::msleep(120);
    QGuiApplication::sync();
    check(frozen == game::encodeSnapshot(scene().world().state()), "pause advanced");
    press("Restart");
    check(start == game::encodeSnapshot(scene().world().state()) && image == scene().present(),
          "restart state");
    press("Step");
    press("New battle");
    check(start == game::encodeSnapshot(scene().world().state()), "new battle");
    enterSeed("4294967296");
    press("New battle");
    check(start == game::encodeSnapshot(scene().world().state()) &&
          feedback().find("Enter a seed") == 0, "seed overflow accepted");
    for (const auto seed : {0u, UINT32_MAX}) {
      enterSeed(std::to_string(seed));
      press("New battle");
      check(scene().committed().seed == seed, "seed boundary");
      const auto initial = game::encodeSnapshot(scene().world().state());
      press("Step");
      press("Restart");
      check(initial == game::encodeSnapshot(scene().world().state()), "seed restart");
    }
    std::cout << "pan, refusals, live orders, pause, restart and new battle, uint32 seed limits" << std::endl;
  }
  void defensiveLine() {
    press("Summon Crocodile");
    actor(6);
    press("Guard");
    actor(0);
    check(scene().ordersFor(*viewer.selection())->guard == scene().battle()->wizard, "wizard escort");
    actor(1);
    actor(2, false, true);
    press("Line");
    ground(5, 2);
    check(viewer.members().size() == 2 &&
          scene().committed().world.creatures.at(1).destination.x == 3 &&
          scene().committed().world.creatures.at(2).destination.x == 5, "line assignment " + feedback());
    actor(3, true, true);
    for (auto id : viewer.members()) {
      const auto q = scene().ordersFor(id);
      check(q && q->queued.size() == 1 && std::get<SceneIdentity>(q->queued.front()).slot == 3,
            "line queue " + feedback());
    }
    advance(50);
    const auto &a = scene().committed().world.creatures.at(1).ai;
    check(a.position.x == 3 && a.position.y == 2 && a.target == 3 &&
          scene().committed().execution.at(6).follow == 0, "line delivery or guard");
    saveFrame(scene(), out, "line");
    playThrough(3500, true);
    check(scene().battle()->result == BattleResult::defeat && feedback().find("Defeat") == 0 &&
          !control("Play")->isEnabled() && !control("Step")->isEnabled(), "line " + feedback());
    saveFrame(scene(), out, "end");
    std::cout << "tactical defeat " << scene().tick() << std::endl;
  }

  void manaBattle(const std::optional<fs::path> &load, ManaPlan plan) {
    const bool ranks = plan != ManaPlan::capture;
    const bool recovery = plan == ManaPlan::recovery;
    auto attack = [&] {
      if (recovery) {
        actor(1);
        actor(2, false, true);
        focusFire(2);
      } else {
        order(1);
        order(2);
      }
    };
    auto hud = [&] {
      auto *label = viewer.findChild<QLabel *>("manaSource");
      check(label && label->isVisible(), "missing mana objective");
      return label->text();
    };
    auto progress = [&](unsigned xp, unsigned rank, const char *name) {
      const auto &c = scene().committed();
      const auto id = viewer.selection();
      check(id && id->slot == 6 && id->generation == c.generations.at(6), "summon selection");
      const auto v = encounter::veterancy(c, {6, id->generation});
      // The mouse release can precede Qt's deferred LayoutRequest. A grab
      // then clips the promoted creature's text to the previous wizard width.
      viewer.layout()->activate();
      const auto *label = viewer.findChild<QLabel *>("selection");
      check(label && label->width() >= label->sizeHint().width(), "clipped rank label");
      check(v && v->xp == xp && v->rank == rank && label->text().contains(name) &&
            label->text().contains(QString("%1 XP").arg(xp)), "rank HUD " +
            label->text().toStdString());
      check(!c.execution.at(6).bonusMode124 && c.world.creatures.at(6).ai.maximumHealth == 360,
            "veterancy changed combat stats");
      std::cout << "summon " << name << " XP " << xp << " tick " << scene().tick() << std::endl;
    };
    if (load) {
      file("Load", *load);
      check(feedback() == "Battle loaded", "mana load " + feedback());
    } else {
      if (!ranks) {
        const auto initial = game::encodeSnapshot(scene().world().state());
        check(hud().contains("Unclaimed"), "source initially occupied");
        check(viewer.grab().save(QString::fromStdString((out / "neutral.png").string())), "source HUD");
        advance(1);
        const auto &guard = scene().committed().world.creatures.at(5);
        check(guard.ai.behavior == 2 && guard.destination == encounter::ManaSite::center,
              "AI did not order a move to the source");
        advance(32);
        check(hud().contains("Enemy") && scene().battle()->power->enemy == 5, "enemy capture");
        advance(35);
        const auto &w = *scene().committed().native.wizards;
        check(w.regeneration == 1 && w.admission.resource[3] == 91 * 256 &&
              scene().battle()->mana == 145, "enemy income");
        check(viewer.grab().save(QString::fromStdString((out / "enemy.png").string())), "enemy HUD");
        advance(60);
        check(hud().contains("Unclaimed") && scene().committed().native.wizards->regeneration == 5,
              "income did not stop on departure");
        press("Restart");
        check(game::encodeSnapshot(scene().world().state()) == initial, "mana restart");
        std::cout << "AI captured at 32, earned 25, lost control by 60" << std::endl;
      }
      press("Summon Crocodile");
      actor(6);
      if (ranks)
        progress(0, 0, "Recruit");
      const auto stand = scene().battle()->power->stand;
      const auto d = scene().committed().world.dimensions;
      const reconstruction::TerrainViewProjection projection(d.x, d.y, scene().scene().camera());
      const auto [x, y] = projection.project(stand.x * 32, stand.y * 32, stand.z * 16);
      const auto picked = scene().scene().pickGround(scene().frame(), x, y).ground;
      check(picked && int(picked->column) == stand.x && int(picked->row) == stand.y &&
            int(picked->layer) == stand.z && !scene().pickActor(x, y) &&
            canvas->pixmap().toImage().pixelColor(x, y) == QColor("#ffda82"), "diamond center");
      click(canvas, {x, y}, true);
      check(scene().committed().world.creatures.at(6).destination == encounter::ManaSite::center,
            "diamond pick " + feedback());
      for (unsigned tick = 0; tick <= 14; tick += 2) {
        advance(tick);
        if (tick == 4)
          attack();
        spell("Magic Sphere", 3, 8);
        if (tick >= 10)
          spell("Cure", 1, 10);
      }
      check(scene().battle()->mana == 0 && !control("Magic Sphere")->isEnabled() &&
            hud().contains("Unclaimed"), "depletion before capture");
      advance(17);
      check(scene().battle()->power->player == 6 && hud().contains("Yours"),
            "summon did not capture");
      advance(19);
      if (!ranks)
        file("Save", out / "fight.mnw");
    }
    if (!ranks || !load) {
      check(scene().tick() == 19 && scene().battle()->power && scene().battle()->power->player == 6 &&
            scene().battle()->mana == 0 && hud().contains("+5 mana") &&
            scene().battle()->power->nextPulse == 1, "resumed ownership or clock");
      if (!ranks) {
        saveFrame(scene(), out, "mid");
        check(viewer.grab().save(QString::fromStdString((out / "captured.png").string())), "capture HUD");
      }
      advance(20);
      check(scene().battle()->mana == 5 && !control("Magic Sphere")->isEnabled(), "first pulse");
      advance(25);
      check(scene().battle()->mana == 10 && control("Magic Sphere")->isEnabled() &&
            scene().committed().world.creatures.at(5).ai.target == 6, "second pulse or AI contest");
      spell("Magic Sphere", 3, 8);
      check(scene().battle()->mana == 2, "funded cast");
      if (!ranks)
        std::cout << "empty at 14, summon captured at 17, saved at 19, mana 5 then 10, cast at 25" << std::endl;
      advance(32);
      attack();
      for (unsigned tick = 35; tick <= 95; tick += 10) {
        advance(tick);
        spell("Magic Sphere", 3, 8);
      }
      if (ranks && !recovery) {
        advance(100);
        file("Save", out / "fight.mnw");
      }
    }
    if (recovery) {
      if (!load) {
        for (unsigned tick = 105; tick <= 175; tick += 10) {
          advance(tick);
          spell("Magic Sphere", 3, 8);
        }
        file("Save", out / "fight.mnw");
      }
      check(scene().tick() == 175 && scene().battle()->power->player == 6, "tactical save");
      for (unsigned slot : {1u, 2u})
        check(scene().committed().world.creatures.at(slot).ai.target == 3, "lost focus target");
      actor(6);
      progress(57, 2, "Veteran");
      saveFrame(scene(), out, "mid");
      recoverBattle();
      return;
    }
    if (ranks) {
      check(scene().tick() == 100, "veterancy save tick");
      actor(6);
      progress(27, 1, "Blooded");
      saveFrame(scene(), out, "mid");
      check(viewer.grab().save(QString::fromStdString((out / "rank.png").string())), "rank HUD");
    }
    for (unsigned tick = 105; tick <= 195; tick += tick < 175 ? 10 : 5) {
      advance(tick);
      spell("Magic Sphere", 3, 8);
      if (tick == 175) {
        if (ranks) {
          actor(6);
          progress(57, 2, "Veteran");
        }
        if (!load)
          saveFrame(scene(), out, "branch");
      }
    }
    advance(196);
    check(scene().battle()->result == BattleResult::victory && feedback().find("Victory") == 0 &&
          scene().battle()->mana == 20 && scene().committed().native.wizards->regeneration == 36,
          "mana victory " + feedback());
    saveFrame(scene(), out, "end");
    if (ranks) {
      const auto &c = scene().committed();
      auto v = encounter::veterancy(c, {6, c.generations.at(6)});
      check(v && v->rank == 2 && v->xp == 80, "terminal veteran");
      std::cout << "veterancy victory 196 XP 80" << std::endl;
    } else
      std::cout << "mana victory 196, 36 pulses, 20 remaining" << std::endl;
  }
  void fight(const std::optional<fs::path> &load) {
    if (load) {
      file("Load", *load);
      check(feedback() == "Battle loaded", "load " + feedback());
    } else {
      const auto start = game::encodeSnapshot(scene().world().state());
      actor(3);
      actor(0, true);
      check(game::encodeSnapshot(scene().world().state()) == start &&
            feedback().find("blue units") != std::string::npos, "enemy control");
      press("Summon Crocodile");
      check(scene().battle()->mana == 94 && scene().committed().world.creatures.at(6).ai.active,
            "summon " + feedback());
      actor(6);
      check(viewer.selection() && viewer.selection()->slot == 6, "select summon");
      move();
      actor(3, true, true);
      check(scene().committed().execution.at(6).orders.size() == 2, "queue " + feedback());
      std::cout << "summon, move and queued attack" << std::endl;
      for (unsigned tick = 0; tick <= 54; ++tick) {
        check(scene().tick() == tick, "step " + std::to_string(tick) + " " + feedback());
        if (tick == 4 || tick == 32) {
          order(1);
          order(2);
        }
        if (tick % 6 == 0)
          spell("Magic Sphere", 3, 8);
        if (tick == 18) {
          spell("Cure", 1, 10);
          const auto &effects = scene().committed().native.wizards->effects;
          const auto drawn = std::any_of(scene().frame().queue.begin(), scene().frame().queue.end(),
              [&](const auto &row) {
                if (!row.actor || row.actor->family != game::Family::missileEffect || !row.draw.visible)
                  return false;
                const auto &effect = effects.at(row.actor->slot);
                return effect.spell == 41 && effect.generation == row.actor->generation &&
                       scene().scene().animationSnapshot(*row.actor, 3).frame == row.draw.frame;
              });
          check(drawn, "Cure missing from cast frame");
          saveFrame(scene(), out, "cure");
        }
        if (tick < 54)
          press("Step");
      }
      const auto &c = scene().committed();
      check(c.native.wizards->heals && c.native.wizards->impacts &&
            c.world.creatures.at(6).ai.target == 3 && c.execution.at(6).orders.empty(),
            "Cure, impact or queue execution");
      file("Save", out / "fight.mnw");
      check(fs::exists(out / "fight.mnw"), "save " + feedback());
    }
    check(scene().tick() == 54, "mid-fight tick");
    saveFrame(scene(), out, "mid");
    std::cout << "mid-fight with " << scene().battle()->mana << " mana" << std::endl;
    check(viewer.grab().save(QString::fromStdString((out / "hud.png").string())), "HUD capture");
    playThrough(1800, true);
    check(!control("Play")->isEnabled() && !control("Step")->isEnabled() &&
          scene().tick() == 1086 && scene().battle()->result == BattleResult::victory && feedback().find("Victory") == 0,
          "terminal " + feedback());
    saveFrame(scene(), out, "end");
    std::cout << "victory " << scene().tick() << " clicks " << clicks << std::endl;
  }
};
} // namespace
int main(int argc, char **argv) try {
  QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
  QApplication app(argc, argv);
  check(argc == 5 || argc == 6, "MODE INSTALL OUTPUT PRIVATE_DISPLAY [SAVE]");
  check(qEnvironmentVariable("DISPLAY") == argv[4] &&
        qEnvironmentVariable("WAYLAND_DISPLAY") == "battle-test", "private display required");
  const std::string mode = argv[1];
  fs::create_directories(argv[3]);
  if (mode == "turnover" && argc == 6) {
    turnover(argv[5]);
  } else if (mode == "defeat") {
    // Leave the player idle. Preserve the actual fight and render its last
    // tick in the viewer instead of manufacturing a dead wizard.
    auto initial = encounter::newBattle(argv[2]);
    auto profile = encounter::decodeInputs(initial.campaign);
    game::World world(0);
    world.restore(std::move(initial));
    game::CreatureRuleSession session(std::move(world), encounter::runtime(profile));
    for (unsigned tick = 0; tick < 2253; ++tick)
      session.step();
    const auto path = fs::path(argv[3]) / "last.mnw";
    check(game::writeSnapshot(path, session.world().state()).durable, "defeat save");
    BattleViewer viewer(argv[2], path);
    viewer.show();
    QGuiApplication::sync();
    Player player(viewer, argv[3]);
    player.finishDefeat();
  } else if (mode == "reference" && argc == 6)
    reference(argv[2], argv[5], argv[3]);
  else {
    const bool tactics = mode == "recovery" || mode == "line";
    const bool adaptive = argc == 6 && (mode == "skirmish" || mode == "inspect");
    const bool commander = adaptive || tactics || mode == "commander" || mode == "roster";
    check(commander || mode == "play" || mode == "controls" || mode == "mana" || mode == "veterancy", "mode");
    using encounter::BattleMode;
    BattleMode initial = BattleMode::standard;
    if (mode == "roster")
      initial = BattleMode::roster;
    else if (mode == "skirmish")
      initial = encounter::battleMode(game::readSnapshot(fs::path(argv[5]) / "start.mnw").campaign);
    else if (argc == 6 && !adaptive)
      initial = BattleMode::standard;
    else if (mode == "veterancy" || commander)
      initial = BattleMode::veterancy;
    else if (mode == "mana")
      initial = BattleMode::power;
    BattleViewer viewer(argv[2], {}, initial);
    if (commander)
      viewer.setCommander(true);
    viewer.show();
    QGuiApplication::sync();
    Player player(viewer, argv[3]);
    const auto load = argc == 6 ? std::optional<fs::path>(argv[5]) : std::nullopt;
    if (mode == "roster")
      player.rosterBattle(load);
    else if (mode == "skirmish")
      player.skirmishBattle(*load);
    else if (mode == "inspect")
      player.inspect(*load);
    else if (mode == "commander")
      player.commander(load);
    else if (mode == "line")
      player.defensiveLine();
    else if (mode == "mana" || mode == "veterancy" || mode == "recovery")
      player.manaBattle(load, mode == "mana" ? ManaPlan::capture :
                              mode == "recovery" ? ManaPlan::recovery : ManaPlan::promotion);
    else if (mode == "controls")
      player.controls();
    else
      player.fight(load);
  }
} catch (const std::exception &e) {
  std::cerr << e.what() << std::endl;
  return 1;
}
