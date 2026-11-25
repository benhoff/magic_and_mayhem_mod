#include "performance_recorder.hpp"
#include "performance_store.hpp"
#include "performance_widget.hpp"
#include <QApplication>
#include <QJsonDocument>
#include <QJsonArray>
#include <QLabel>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QPushButton>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <thread>

namespace {
void yield(){std::this_thread::sleep_for(std::chrono::milliseconds(2));}
PerformanceSample sample(qint64 t,qint64 duration=1000){PerformanceSample s;s.begin=t;s.end=t+duration;s.generation=100;s.stages[0]=duration/1000.;s.active=true;s.progressed=true;s.delivery={100,99,1,0,2,1,1,1};return s;}
}
int main(int argc,char** argv){
 QApplication app(argc,argv);QTemporaryDir directory;assert(directory.isValid());const auto path=directory.filePath("incidents.sqlite3");
 QString baseline,candidate;
 {
  PerformanceRecorder recorder(path,{{"machine","fixture"},{"renderer","fixture"},{"scenario","camera-pan-v1"}});baseline=recorder.sessionId();recorder.context("Campaign map","Directional input");
  auto t=PerformanceRecorder::now()+1000;
  // One synthetic hour, healthy work in every frame. The recorder must not
  // write full-session timing rows or lose the healthy denominator.
  for(int i=0;i<72000;++i){recorder.record(sample(t));t+=50000;if(i%128==0)yield();}
  // Four separated recurrences, followed by a long continuously bad episode.
  for(int episode=0;episode<4;++episode){auto s=sample(t,60000+episode*10000);s.world.generation=100;s.world.milliseconds={50,10,15,20,5};s.world.work={42,30,12,123456789012345ULL,2,400};recorder.record(s);t+=100000;recorder.record(sample(t,70000));t+=3000000;recorder.record(sample(t));t+=100000;yield();}
  for(int i=0;i<10000;++i){recorder.record(sample(t,40000));t+=50000;if(i%128==0)yield();}
  t+=3000000;recorder.record(sample(t));yield();recorder.finish();assert(recorder.error().isEmpty());
 }
 PerformanceStore store(path);const auto sessions=store.query("SELECT * FROM sessions");assert(sessions.size()==1);assert(sessions.front()["finished"].toBool());assert(sessions.front()["dropped"].toLongLong()==0);
 const auto metric=store.query("SELECT * FROM metrics WHERE kind='World update'").front();assert(metric["samples"].toLongLong()==82013);
 const auto problems=store.query("SELECT * FROM problems");assert(problems.size()==1);
 const auto incidents=store.query("SELECT * FROM incidents ORDER BY begin_us");assert(incidents.size()==5);
 assert(store.query("SELECT id FROM incidents WHERE details IS NOT NULL").size()==3);
 bool clipped=false;for(const auto& i:incidents){assert(i["post_complete"].toBool());if(i["clipped"].toBool())clipped=true;if(!i["details"].isNull()){const auto details=PerformanceStore::decodeDetails(i["details"].toByteArray(),i["details_sha256"].toString());assert(details["rows"].toArray().size()<=int(PerformanceRecorder::DetailLimit));for(const auto& value:details["rows"].toArray()){const auto row=value.toArray();if(row[0].toInt()==0){assert(row[7].toArray().size()==8);assert(row[7].toArray()[2].toString()=="1");}}}}
 assert(clipped);
 bool damagedRefused=false;try{const auto i=store.query("SELECT * FROM incidents WHERE details IS NOT NULL LIMIT 1").front();PerformanceStore::decodeDetails(i["details"].toByteArray(),"wrong");}catch(...){damagedRefused=true;}assert(damagedRefused);
 {
  PerformanceRecorder recorder(path,{{"machine","fixture"},{"renderer","fixture"},{"scenario","camera-pan-v1"}});candidate=recorder.sessionId();recorder.context("Campaign map");auto t=PerformanceRecorder::now();for(int i=0;i<100;++i)recorder.record(sample(t+i*50000));recorder.finish();assert(recorder.error().isEmpty());
 }
 assert(store.query("SELECT * FROM sessions").size()==2);assert(store.query("SELECT * FROM incidents WHERE session_id=?",{candidate}).isEmpty());assert(store.query("SELECT * FROM metrics WHERE session_id=? AND kind='World update'",{candidate}).front()["samples"].toInt()==100);
 {
  PerformanceWindow window(path);window.show();app.processEvents();const auto* list=window.findChild<QTreeWidget*>("performanceProblems");assert(list&&list->topLevelItemCount()==1);
  const auto* sessionList=window.findChild<QTreeWidget*>("performanceSessions");assert(sessionList&&sessionList->topLevelItemCount()==2);assert(window.findChild<QTabWidget*>()->count()==3);
  bool preview=false;for(auto* button:window.findChildren<QPushButton*>())if(button->text()=="Preview comparison"){button->click();preview=true;}assert(preview);assert(window.findChild<QTreeWidget*>("performanceComparison")->topLevelItemCount()==1);
  auto* incidentList=window.findChild<QTreeWidget*>("performanceIncidents");assert(incidentList&&incidentList->topLevelItemCount()==5);
  bool attributed=false,unavailable=false;
  auto* worldText=window.findChild<QPlainTextEdit*>("performanceWorldProcessing");assert(worldText);
  for(int i=0;i<incidentList->topLevelItemCount();++i){incidentList->setCurrentItem(incidentList->topLevelItem(i));app.processEvents();const auto text=worldText->toPlainText();
   if(text.contains("World 100")){assert(text.contains("total 50.000 ms")&&text.contains("Scene submission 20.000")&&text.contains("Upload bytes 123456789012345"));attributed=true;}
   if(text.contains("No retained World processing breakdown"))unavailable=true;
  }
  assert(attributed&&unavailable);
  const auto edits=window.findChildren<QLineEdit*>();for(auto* edit:edits)if(edit->placeholderText().startsWith("Repeatable scenario"))edit->setText("camera-pan-v1");
  for(auto* button:window.findChildren<QPushButton*>())if(button->text()=="Save comparison")button->click();
  assert(store.query("SELECT * FROM comparisons").size()==1);
  if(argc>1)assert(window.grab().save(QString::fromLocal8Bit(argv[1])));
 }
 {
  PerformanceRecorder recorder(directory.filePath("missing-parent-as-file/x.sqlite3"),{});recorder.context("Manual");recorder.mark();recorder.finish();assert(recorder.error().isEmpty());
 }
 // A startup/storage failure remains inspectable and does not escape into play.
 {
  PerformanceRecorder recorder(path+"/not-a-directory.sqlite3",{});recorder.record(sample(PerformanceRecorder::now(),100000));recorder.finish();assert(!recorder.error().isEmpty());
 }
 {
  PerformanceRecorder recorder(path,{{"recording_enabled",false}});const auto id=recorder.sessionId();recorder.record(sample(PerformanceRecorder::now(),100000));recorder.mark();recorder.finish();assert(recorder.error().isEmpty());
  const auto session=store.query("SELECT * FROM sessions WHERE id=?",{id}).front();assert(!QJsonDocument::fromJson(session["metadata"].toString().toUtf8()).object()["recording_enabled"].toBool());assert(store.query("SELECT * FROM incidents WHERE session_id=?",{id}).isEmpty());
 }
 {
  // A contended writer forces producer queue overflow without blocking callers.
  store.execute("BEGIN EXCLUSIVE");PerformanceRecorder recorder(path,{});const auto id=recorder.sessionId();auto t=PerformanceRecorder::now();
  for(std::size_t i=0;i<PerformanceRecorder::QueueLimit+100;++i)recorder.record(sample(t+qint64(i)*1000));
  store.execute("COMMIT");recorder.finish();assert(recorder.error().isEmpty());
  const auto session=store.query("SELECT * FROM sessions WHERE id=?",{id}).front();assert(session["dropped"].toLongLong()>0);
 }
 {
  PerformanceRecorder recorder(path,{});recorder.context("Review exclusion");recorder.reviewing(true);recorder.record(sample(PerformanceRecorder::now(),200000));recorder.reviewing(false);recorder.mark();recorder.finish();assert(recorder.error().isEmpty());
  const auto rows=store.query("SELECT * FROM incidents WHERE session_id=?",{recorder.sessionId()});assert(rows.size()==1);assert(rows.front()["symptom"]=="Manual marker");assert(!rows.front()["post_complete"].toBool());
 }
 {
  PerformanceRecorder recorder(path,{});recorder.context("Stalled paint");auto s=sample(PerformanceRecorder::now(),100000);s.kind=PerformanceSample::Paint;recorder.record(s);
  std::this_thread::sleep_for(std::chrono::milliseconds(2300));recorder.finish();assert(recorder.error().isEmpty());
  const auto rows=store.query("SELECT * FROM incidents WHERE session_id=?",{recorder.sessionId()});assert(rows.size()==1);assert(!rows.front()["post_complete"].toBool());
 }
 std::puts("performance incidents: hour denominator, merged episodes, bounded detail, healthy candidate, storage failure and UI passed");
}
