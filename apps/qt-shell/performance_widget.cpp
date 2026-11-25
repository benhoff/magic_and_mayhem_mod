#include "performance_widget.hpp"
#include "performance_store.hpp"
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTabWidget>
#include <QTreeWidget>
#include <QUuid>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <stdexcept>

namespace {
QString current(QTreeWidget* tree){return tree->currentItem()?tree->currentItem()->data(0,Qt::UserRole).toString():QString{};}
QJsonObject object(const QVariant& v){return QJsonDocument::fromJson(v.toString().toUtf8()).object();}
QString milliseconds(const QVariant& us){return QString::number(us.toDouble()/1000.,'f',2)+" ms";}
QPushButton* button(const QString& text,QBoxLayout* row,const std::function<void()>& fn){auto* b=new QPushButton(text);row->addWidget(b);QObject::connect(b,&QPushButton::clicked,b,fn);return b;}
QTreeWidget* tree(const QStringList& columns,QWidget* parent){auto* t=new QTreeWidget(parent);t->setHeaderLabels(columns);t->setRootIsDecorated(false);t->setAlternatingRowColors(true);t->setSelectionMode(QAbstractItemView::SingleSelection);t->header()->setSectionResizeMode(QHeaderView::ResizeToContents);t->header()->setStretchLastSection(true);return t;}
QString quality(const QVariantMap& r){return r["details"].isNull()?"Summary only":r["clipped"].toBool()?"Clipped":!r["post_complete"].toBool()?"Recovery incomplete":"Complete · timing only";}
QJsonObject summarizeMetric(const QVariantMap& r){
    const auto count=r["samples"].toLongLong();const auto h=QJsonDocument::fromJson(r["histogram"].toString().toUtf8()).array();
    static const double limits[]={1,2,4,8,16.667,33.334,50,100,250,1000};
    const auto percentile=[&](double fraction){qint64 total=0;for(int i=0;i<h.size();++i){total+=h[i].toString().toLongLong();if(total>=std::ceil(count*fraction))return i<10?QString("≤ %1 ms").arg(limits[i]):QString("> 1000 ms");}return QString("Unavailable");};
    return {{"samples",QString::number(count)},{"mean_ms",count?r["total_us"].toDouble()/count/1000.:0.},{"maximum_ms",r["max_us"].toDouble()/1000.},{"over_budget_percent",count?100.*r["bad"].toDouble()/count:0.},{"p95_bucket",percentile(.95)},{"p99_bucket",percentile(.99)}};
}
}

class PerformanceTimeline final:public QWidget {
public:
    explicit PerformanceTimeline(QWidget* parent):QWidget(parent){setMinimumHeight(190);setAccessibleName("Incident timing lanes, relative seconds; host wall spans include waits");}
    QJsonArray rows;
    void paintEvent(QPaintEvent*) override{
        QPainter p(this);p.fillRect(rect(),palette().base());const int left=125,top=30,chartWidth=std::max(1,width()-left-15),lane=27;
        p.setPen(palette().text().color());
        const QStringList names{"World","Commands","Extra UI / export","GUI / paint","Markers"};
        for(int i=0;i<names.size();++i)p.drawText(QRect(4,top+i*lane,115,lane),Qt::AlignVCenter,names[i]);
        if(rows.isEmpty()){p.drawText(QRect(left,top,chartWidth,100),Qt::AlignCenter,"No retained timing window");return;}
        qint64 start=std::numeric_limits<qint64>::max(),end=0;
        for(const auto& v:rows){const auto r=v.toArray();start=std::min(start,r[1].toString().toLongLong());end=std::max(end,r[2].toString().toLongLong());}
        const double span=std::max<qint64>(1,end-start);
        for(int tick=0;tick<=4;++tick){const int x=left+chartWidth*tick/4;p.setPen(palette().mid().color());p.drawLine(x,top,x,top+lane*5);p.setPen(palette().text().color());p.drawText(QRect(x-28,3,56,22),Qt::AlignCenter,QString::number(span*tick/4/1000000.,'f',1)+" s");}
        const auto mark=[&](int line,qint64 a,qint64 b){const double x=left+(a-start)/span*chartWidth;const double w=std::max(1.,(b-a)/span*chartWidth);p.fillRect(QRectF(x,top+line*lane+5,w,16),palette().highlight());};
        // Pixel-bin reduction avoids painting thousands of indistinguishable polls.
        std::array<int,5> previous{{-1,-1,-1,-1,-1}};
        for(const auto& v:rows){const auto r=v.toArray();const int kind=r[0].toInt();const qint64 a=r[1].toString().toLongLong(),b=r[2].toString().toLongLong();
            if(kind==0){const auto stages=r[6].toArray();qint64 cursor=a;for(int i=0;i<4;++i){const auto until=cursor+qint64(stages[i].toDouble()*1000);const int line=std::min(i,2),pixel=int((cursor-start)/span*chartWidth);if(until-cursor>=500||pixel!=previous[line]){mark(line,cursor,std::min(until,b));previous[line]=pixel;}cursor=until;}}
            else mark(kind==3?4:3,a,b);
        }
    }
};

PerformanceWindow::PerformanceWindow(QString path,QWidget* parent):QDialog(parent),database_(std::move(path)){
    setWindowTitle("Performance — Magic & Mayhem");resize(1080,760);setObjectName("performanceWindow");
    auto* layout=new QVBoxLayout(this);auto* top=new QHBoxLayout;layout->addLayout(top);
    message_=new QLabel;message_->setWordWrap(true);top->addWidget(message_,1);button("Refresh",top,[this]{refresh();});
    auto* tabs=new QTabWidget(this);layout->addWidget(tabs,1);
    auto* problemPage=new QWidget;auto* problemLayout=new QVBoxLayout(problemPage);tabs->addTab(problemPage,"Problems");
    problems_=tree({"Problem / provisional symptom","Episodes","Observed delay","Worst span","Status"},problemPage);problems_->setObjectName("performanceProblems");problemLayout->addWidget(problems_,2);
    auto* edit=new QHBoxLayout;problemLayout->addLayout(edit);label_=new QLineEdit;label_->setPlaceholderText("Problem label");edit->addWidget(label_,1);status_=new QComboBox;status_->addItems({"Investigating","Needs reproduction","Candidate fix","Verified in scenario","Dismissed"});edit->addWidget(status_);
    button("Save",edit,[this]{saveProblem();});button("Merge into…",edit,[this]{mergeProblem();});
    notes_=new QPlainTextEdit;notes_->setPlaceholderText("Investigation notes; a symptom group does not establish a cause.");notes_->setMaximumHeight(65);problemLayout->addWidget(notes_);
    incidents_=tree({"Incident","Session time","Context / action","Worst span","Capture"},problemPage);incidents_->setObjectName("performanceIncidents");problemLayout->addWidget(incidents_,2);
    auto* incidentActions=new QHBoxLayout;problemLayout->addLayout(incidentActions);incidentInfo_=new QLabel("Select an incident.");incidentInfo_->setWordWrap(true);incidentActions->addWidget(incidentInfo_,1);button("Split into new problem…",incidentActions,[this]{moveIncident();});
    auto* detailTabs=new QTabWidget;problemLayout->addWidget(detailTabs,2);timeline_=new PerformanceTimeline(detailTabs);detailTabs->addTab(timeline_,"Timing window");deliveryDetails_=new QPlainTextEdit;deliveryDetails_->setReadOnly(true);detailTabs->addTab(deliveryDetails_,"Delivery state");metadata_=new QPlainTextEdit;metadata_->setReadOnly(true);detailTabs->addTab(metadata_,"Metadata");
    worldDetails_=new QPlainTextEdit;worldDetails_->setObjectName("performanceWorldProcessing");worldDetails_->setReadOnly(true);detailTabs->addTab(worldDetails_,"World processing");
    auto* sessionPage=new QWidget;auto* sessionLayout=new QVBoxLayout(sessionPage);tabs->addTab(sessionPage,"Sessions");
    sessions_=tree({"Session","Started (UTC)","Recording state","Active owner time","Dropped / omitted"},sessionPage);sessions_->setObjectName("performanceSessions");sessionLayout->addWidget(sessions_);
    sessionDetails_=new QPlainTextEdit;sessionDetails_->setReadOnly(true);sessionLayout->addWidget(sessionDetails_);
    auto* comparePage=new QWidget;auto* compareLayout=new QVBoxLayout(comparePage);tabs->addTab(comparePage,"Compare");
    auto* selects=new QHBoxLayout;compareLayout->addLayout(selects);selects->addWidget(new QLabel("Baseline"));baseline_=new QComboBox;selects->addWidget(baseline_,1);selects->addWidget(new QLabel("Candidate"));candidate_=new QComboBox;selects->addWidget(candidate_,1);
    scenario_=new QLineEdit;scenario_->setPlaceholderText("Repeatable scenario / save and input identity");compareLayout->addWidget(scenario_);
    comparisonNotes_=new QPlainTextEdit;comparisonNotes_->setPlaceholderText("Describe the repeated workload and changed commits. Unmatched play sessions are descriptive observations.");comparisonNotes_->setMaximumHeight(90);compareLayout->addWidget(comparisonNotes_);
    comparisonInfo_=new QLabel("Select a problem and two sessions. All measured samples are compared, including runs with no incident.");comparisonInfo_->setWordWrap(true);compareLayout->addWidget(comparisonInfo_);
    comparison_=tree({"Context / measure","Baseline mean","Candidate mean","p95 bucket: baseline → candidate","Over budget: baseline → candidate"},comparePage);comparison_->setObjectName("performanceComparison");compareLayout->addWidget(comparison_);
    auto* compareActions=new QHBoxLayout;compareLayout->addLayout(compareActions);button("Preview comparison",compareActions,[this]{compare(false);});button("Save comparison",compareActions,[this]{compare(true);});
    comparisonHistory_=tree({"Saved comparison","Problem","Scenario","Created (UTC)"},comparePage);comparisonHistory_->setMaximumHeight(110);compareLayout->addWidget(comparisonHistory_);
    comparisonDetails_=new QPlainTextEdit;comparisonDetails_->setReadOnly(true);comparisonDetails_->setMaximumHeight(100);compareLayout->addWidget(comparisonDetails_);
    connect(comparisonHistory_,&QTreeWidget::itemSelectionChanged,this,[this]{attempt([&]{if(!store_||current(comparisonHistory_).isEmpty())return;const auto rows=store_->query("SELECT * FROM comparisons WHERE id=?",{current(comparisonHistory_)});if(rows.isEmpty())return;auto r=QJsonObject::fromVariantMap(rows.front());r["result"]=object(rows.front()["result"]);comparisonDetails_->setPlainText(QString::fromUtf8(QJsonDocument(r).toJson(QJsonDocument::Indented)));});});
    auto* close=new QDialogButtonBox(QDialogButtonBox::Close);layout->addWidget(close);connect(close,&QDialogButtonBox::rejected,this,&QDialog::close);
    connect(problems_,&QTreeWidget::itemSelectionChanged,this,[this]{selectProblem();});connect(incidents_,&QTreeWidget::itemSelectionChanged,this,[this]{selectIncident();});connect(sessions_,&QTreeWidget::itemSelectionChanged,this,[this]{selectSession();});
    refresh();
}
PerformanceWindow::~PerformanceWindow()=default;
void PerformanceWindow::attempt(const std::function<void()>& action){try{action();}catch(const std::exception& e){message_->setText("Performance data unavailable: "+QString::fromUtf8(e.what()));}}
void PerformanceWindow::refresh(){attempt([&]{
    if(!store_)store_=std::make_unique<PerformanceStore>(database_);
    const auto selected=current(problems_);problems_->clear();sessions_->clear();baseline_->clear();candidate_->clear();
    const auto rows=store_->query("SELECT p.*,COUNT(i.id) episodes,COALESCE(SUM(i.excess_us),0) delay,MAX(i.peak_us) peak FROM problems p LEFT JOIN incidents i ON i.problem_id=p.id GROUP BY p.id HAVING COUNT(i.id)>0 ORDER BY delay DESC,episodes DESC");
    for(const auto& r:rows){auto* item=new QTreeWidgetItem(problems_,{r["label"].toString()+(r["provisional"].toBool()?" (provisional)":""),r["episodes"].toString(),milliseconds(r["delay"]),milliseconds(r["peak"]),r["status"].toString()});item->setData(0,Qt::UserRole,r["id"]);if(r["id"].toString()==selected)problems_->setCurrentItem(item);}
    const auto sessions=store_->query("SELECT * FROM sessions ORDER BY started_utc DESC");
    for(const auto& r:sessions){const auto meta=object(r["metadata"]);const QString state=!r["error"].toString().isEmpty()?"Recording error":!meta["recording_enabled"].toBool()?"Recording disabled":r["finished"].toBool()?"Completed":"Recording / not finalized";
        auto* item=new QTreeWidgetItem(sessions_,{r["id"].toString(),r["started_utc"].toString(),state,QString::number(r["active_us"].toDouble()/1000000.,'f',1)+" s",r["dropped"].toString()+" / "+r["omitted"].toString()});item->setData(0,Qt::UserRole,r["id"]);
        const auto name=r["id"].toString().left(12)+" · "+meta["launch_revision"].toString().left(8)+" · "+r["started_utc"].toString();baseline_->addItem(name,r["id"]);candidate_->addItem(name,r["id"]);
    }
    if(baseline_->count()>1)baseline_->setCurrentIndex(1);
    comparisonHistory_->clear();for(const auto& r:store_->query("SELECT id,problem_id,scenario,created_utc FROM comparisons ORDER BY created_utc DESC")){auto* item=new QTreeWidgetItem(comparisonHistory_,{r["id"].toString(),r["problem_id"].toString(),r["scenario"].toString(),r["created_utc"].toString()});item->setData(0,Qt::UserRole,r["id"]);}
    message_->setText(QString("%1 problems · %2 sessions. Observed delay is the union of captured over-budget host spans within each episode; clipped captures give a lower bound. Timing only; no replay.").arg(rows.size()).arg(sessions.size()));
    if(!problems_->currentItem()&&problems_->topLevelItemCount())problems_->setCurrentItem(problems_->topLevelItem(0));
});}
void PerformanceWindow::selectProblem(){attempt([&]{
    incidents_->clear();if(!store_||current(problems_).isEmpty())return;
    const auto rows=store_->query("SELECT * FROM problems WHERE id=?",{current(problems_)});if(rows.isEmpty())return;const auto r=rows.front();label_->setText(r["label"].toString());notes_->setPlainText(r["notes"].toString());status_->setCurrentText(r["status"].toString());
    for(const auto& v:store_->query("SELECT * FROM incidents WHERE problem_id=? ORDER BY peak_us DESC",{r["id"]})){auto* item=new QTreeWidgetItem(incidents_,{v["id"].toString(),QString::number(v["last_issue_us"].toDouble()/1000000.,'f',2)+" s",v["context"].toString()+" / "+v["action"].toString(),milliseconds(v["peak_us"]),quality(v)});item->setData(0,Qt::UserRole,v["id"]);}
    if(incidents_->topLevelItemCount())incidents_->setCurrentItem(incidents_->topLevelItem(0));
});}
void PerformanceWindow::selectIncident(){attempt([&]{
    timeline_->rows={};timeline_->update();metadata_->clear();deliveryDetails_->setPlainText("No retained delivery state");worldDetails_->setPlainText("No retained World processing breakdown. Older recordings and asynchronous/source-only polls have no per-World breakdown.");if(!store_||current(incidents_).isEmpty())return;
    const auto rows=store_->query("SELECT * FROM incidents WHERE id=?",{current(incidents_)});if(rows.isEmpty())return;auto r=rows.front();
    incidentInfo_->setText(r["id"].toString()+" · "+r["session_id"].toString()+" · "+quality(r)+" · "+r["bad_count"].toString()+" triggers");
    if(!r["details"].isNull()){const auto details=PerformanceStore::decodeDetails(r["details"].toByteArray(),r["details_sha256"].toString());timeline_->rows=details["rows"].toArray();timeline_->update();
        quint64 sourceOutstanding=0,gpuOutstanding=0,blocked=0,ownerSamples=0;QMap<int,int> reasons;
        for(const auto& value:timeline_->rows){const auto row=value.toArray();if(row.size()<10||row[0].toInt()!=0)continue;++ownerSamples;const auto counters=row[7].toArray();sourceOutstanding=std::max(sourceOutstanding,counters[2].toString().toULongLong());gpuOutstanding=std::max(gpuOutstanding,counters[7].toString().toULongLong());if(row[9].toBool())++blocked;++reasons[row[8].toInt()];}
        static const QStringList reasonNames{"UI publication","Incomplete UI","Pending World import","Hidden / paused","Source completed","Render attempt","No recipe","First seal","Static UI","Generation mismatch"};
        QString text=QString("Retained owner polls: %1\nMaximum source outstanding: %2\nMaximum GPU outstanding: %3\nExport refused by presentation lease: %4 polls\n\nObserved deadline states (poll counts; not independent frames):\n").arg(ownerSamples).arg(sourceOutstanding).arg(gpuOutstanding).arg(blocked);
        for(auto i=reasons.cbegin();i!=reasons.cend();++i)text+=(i.key()<0||i.key()>=reasonNames.size()?QString("Not due / inactive"):reasonNames[i.key()])+": "+QString::number(i.value())+"\n";
        deliveryDetails_->setPlainText(text+"\nCounter/state correlation does not establish a cause. Clipped or selected windows do not cover the full session.");}
    QVector<QJsonArray> worlds;
    for(const auto& value:timeline_->rows){const auto row=value.toArray();if(row.size()>=12&&row[0].toInt()==0&&row[10].toArray().size()==6&&row[11].toArray().size()==6)worlds.append(row);}
    if(!worlds.isEmpty()){
        std::stable_sort(worlds.begin(),worlds.end(),[](const auto& a,const auto& b){return a[10].toArray()[1].toDouble()>b[10].toArray()[1].toDouble();});
        QString text=QString("%1 retained World updates; showing up to 20 slowest. Host wall milliseconds include driver/OS waits. Scene submission is not GPU busy time. Other includes validation, assembly and presentation. Decode/handoff occur upstream and are excluded.\n").arg(worlds.size());
        for(int i=0;i<std::min(20,int(worlds.size()));++i){const auto row=worlds[i];const auto ms=row[10].toArray(),work=row[11].toArray();
            text+=QString("\nWorld %1 at %2 s: total %3 ms\n  Producer %4 · Resources %5 · Scene submission %6 · Other %7\n  Source records %8 · Visible draws %9 · GL draws %10 · Upload bytes %11 · Cache evictions %12 · Snapshot pixels %13\n")
                .arg(ms[0].toString()).arg(row[2].toString().toDouble()/1000000.,0,'f',3)
                .arg(ms[1].toDouble(),0,'f',3).arg(ms[2].toDouble(),0,'f',3).arg(ms[3].toDouble(),0,'f',3).arg(ms[4].toDouble(),0,'f',3).arg(ms[5].toDouble(),0,'f',3)
                .arg(work[0].toString(),work[1].toString(),work[2].toString(),work[3].toString(),work[4].toString(),work[5].toString());
        }
        worldDetails_->setPlainText(text+"\nSelected/clipped timing windows cannot establish full-session frequencies or replay the scene.");
    }
    r.remove("details");const auto session=store_->query("SELECT * FROM sessions WHERE id=?",{r["session_id"]});
    QJsonObject meta=QJsonObject::fromVariantMap(r);if(!session.isEmpty())meta["session"]=object(session.front()["metadata"]);
    metadata_->setPlainText(QString::fromUtf8(QJsonDocument(meta).toJson(QJsonDocument::Indented)));
});}
void PerformanceWindow::selectSession(){attempt([&]{if(!store_||current(sessions_).isEmpty())return;const auto rows=store_->query("SELECT * FROM sessions WHERE id=?",{current(sessions_)});if(rows.isEmpty())return;auto r=QJsonObject::fromVariantMap(rows.front());r["metadata"]=object(rows.front()["metadata"]);sessionDetails_->setPlainText(QString::fromUtf8(QJsonDocument(r).toJson(QJsonDocument::Indented)));});}
void PerformanceWindow::saveProblem(){attempt([&]{if(!store_||current(problems_).isEmpty()||label_->text().trimmed().isEmpty())return;store_->execute("UPDATE problems SET label=?,notes=?,status=?,provisional=0 WHERE id=?",{label_->text().trimmed().left(256),notes_->toPlainText().left(16384),status_->currentText(),current(problems_)});refresh();});}
void PerformanceWindow::moveIncident(){attempt([&]{
    if(!store_||current(incidents_).isEmpty())return;
    bool ok=false;
    const auto label=QInputDialog::getText(this,"Split incident","New problem label",QLineEdit::Normal,{},&ok).trimmed();
    if(!ok||label.isEmpty())return;
    const auto id="P-"+QUuid::createUuid().toString(QUuid::Id128);store_->begin();try{store_->execute("INSERT INTO problems(id,signature,label,provisional) VALUES(?,?,?,0)",{id,"manual:"+id,label.left(256)});store_->execute("UPDATE incidents SET problem_id=? WHERE id=?",{id,current(incidents_)});store_->commit();}catch(...){store_->rollback();throw;}refresh();
});}
void PerformanceWindow::mergeProblem(){attempt([&]{
    if(!store_||current(problems_).isEmpty())return;
    const auto source=current(problems_);
    const auto targets=store_->query("SELECT id,label FROM problems WHERE id<>? AND status NOT LIKE 'Merged into %' ORDER BY label",{source});
    QStringList names;
    for(const auto& t:targets)names.append(t["label"].toString()+" · "+t["id"].toString());
    if(names.isEmpty())return;
    bool ok=false;const auto selected=QInputDialog::getItem(this,"Merge problems","Move occurrences into",names,0,false,&ok);if(!ok)return;
    const auto target=targets[names.indexOf(selected)]["id"];store_->begin();try{
        store_->execute("UPDATE incidents SET problem_id=? WHERE problem_id=?",{target,source});
        store_->execute("UPDATE problems SET notes=notes || ? WHERE id=?",{"\nMerged "+source+": "+notes_->toPlainText(),target});
        // Preserve source group identity, notes and saved comparisons. Future
        // captures are redirected through the authored merge alias.
        store_->execute("UPDATE problems SET status=? WHERE id=?",{"Merged into "+target.toString(),source});store_->commit();
    }catch(...){store_->rollback();throw;}refresh();
});}
void PerformanceWindow::compare(bool save){attempt([&]{
    if(!store_||baseline_->currentData().isNull()||candidate_->currentData().isNull())return;
    const auto a=baseline_->currentData().toString(),b=candidate_->currentData().toString();if(a==b)throw std::runtime_error("Choose two different sessions");
    const auto ar=store_->query("SELECT * FROM sessions WHERE id=?",{a}).front(),br=store_->query("SELECT * FROM sessions WHERE id=?",{b}).front();
    const auto am=object(ar["metadata"]),bm=object(br["metadata"]);
    QStringList differences;
    for(const auto& key:{"machine","renderer","settings","capture_policy"})if(am[key]!=bm[key])differences.append(QString::fromLatin1(key));
    if(!ar["finished"].toBool()||!br["finished"].toBool())differences.append("unfinished session");
    if(!am["recording_enabled"].toBool()||!bm["recording_enabled"].toBool())differences.append("recording disabled");
    if(am["launch_dirty"].toString()=="true"||bm["launch_dirty"].toString()=="true")differences.append("uncommitted launch sources");
    if(ar["dropped"].toLongLong()||br["dropped"].toLongLong()||!ar["error"].toString().isEmpty()||!br["error"].toString().isEmpty())differences.append("recording incomplete");
    const bool scenarioMatch=!scenario_->text().trimmed().isEmpty()&&am["scenario"].toString()==scenario_->text().trimmed()&&bm["scenario"].toString()==scenario_->text().trimmed();
    if(!scenarioMatch)differences.append("scenario not recorded identically");
    comparisonInfo_->setText(differences.isEmpty()?"Conditions match the recorded scenario declaration. Repeated runs and a trace-disabled confirmation are still needed for a causal improvement claim.":"Descriptive comparison only: "+differences.join(", "));
    comparison_->clear();QJsonArray values;
    for(const auto& r:store_->query("SELECT DISTINCT context,kind FROM metrics WHERE session_id IN (?,?) AND kind IN ('World update','Paint gap','GUI lateness') ORDER BY context,kind",{a,b})){
        const auto baselineRows=store_->query("SELECT * FROM metrics WHERE session_id=? AND context=? AND kind=?",{a,r["context"],r["kind"]});
        const auto matches=store_->query("SELECT * FROM metrics WHERE session_id=? AND context=? AND kind=?",{b,r["context"],r["kind"]});
        QJsonObject left,right;if(!baselineRows.isEmpty())left=summarizeMetric(baselineRows.front());if(!matches.isEmpty())right=summarizeMetric(matches.front());
        auto* item=new QTreeWidgetItem(comparison_,{r["context"].toString()+" / "+r["kind"].toString(),left.isEmpty()?"No samples":QString::number(left["mean_ms"].toDouble(),'f',2)+" ms",right.isEmpty()?"No samples":QString::number(right["mean_ms"].toDouble(),'f',2)+" ms",left["p95_bucket"].toString()+" → "+right["p95_bucket"].toString(),(left.isEmpty()?QString("Unavailable"):QString::number(left["over_budget_percent"].toDouble(),'f',1)+"%")+" → "+(right.isEmpty()?"Unavailable":QString::number(right["over_budget_percent"].toDouble(),'f',1)+"%")});
        item->setToolTip(0,"Percentiles are histogram bounds, not exact quantiles. All samples include healthy intervals; owner work is separate from GUI paint.");
        values.append(QJsonObject{{"context",r["context"].toString()},{"kind",r["kind"].toString()},{"baseline",left},{"candidate",right}});
    }
    if(save){if(current(problems_).isEmpty())throw std::runtime_error("Select the problem this comparison investigates");if(scenario_->text().trimmed().isEmpty())throw std::runtime_error("Name the scenario or comparison workload");
        const QJsonObject result{{"schema",1},{"limitations",comparisonInfo_->text()},{"conditions_match",differences.isEmpty()},{"baseline_metadata",am},{"candidate_metadata",bm},{"measures",values}};
        const auto id="C-"+QUuid::createUuid().toString(QUuid::Id128);store_->execute("INSERT INTO comparisons VALUES(?,?,?,?,?,?,?,?)",{id,current(problems_),a,b,scenario_->text().trimmed().left(256),comparisonNotes_->toPlainText().left(16384),QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact)),QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)});refresh();message_->setText("Saved comparison "+id+". Linked to "+current(problems_));
    }
});}
