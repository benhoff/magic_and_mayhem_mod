#include "performance_store.hpp"
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QUuid>
#include <stdexcept>

namespace {
void require(bool ok,const QString& error){if(!ok)throw std::runtime_error(error.toStdString());}
}
PerformanceStore::PerformanceStore(const QString& path,bool create):connection_(QUuid::createUuid().toString(QUuid::Id128)){
    if(create)require(QDir().mkpath(QFileInfo(path).absolutePath()),"Cannot create performance storage directory");
    database_=QSqlDatabase::addDatabase("QSQLITE",connection_);
    database_.setDatabaseName(path);
    database_.setConnectOptions("QSQLITE_BUSY_TIMEOUT=100");
    // Refuse a missing reader database rather than creating an empty recording.
    if(!create&&!QFileInfo::exists(path)){database_=QSqlDatabase();QSqlDatabase::removeDatabase(connection_);throw std::runtime_error("No performance sessions recorded yet");}
    if(!database_.open()){
        const auto error=database_.lastError().text();database_=QSqlDatabase();QSqlDatabase::removeDatabase(connection_);
        throw std::runtime_error(error.toStdString());
    }
    try{
        execute("PRAGMA foreign_keys=ON");
        const int version=query("PRAGMA user_version").front().value("user_version").toInt();
        require(version==1||(create&&version==0),"Unsupported performance database version");
        if(create){
            execute("PRAGMA journal_mode=TRUNCATE");
            const auto page=query("PRAGMA page_size").front().value("page_size").toLongLong();
            execute(QString("PRAGMA max_page_count=%1").arg(256ll*1024*1024/page));
            execute("CREATE TABLE IF NOT EXISTS sessions(id TEXT PRIMARY KEY,started_utc TEXT,updated_utc TEXT,finished INTEGER DEFAULT 0,error TEXT DEFAULT '',dropped INTEGER DEFAULT 0,omitted INTEGER DEFAULT 0,active_us INTEGER DEFAULT 0,metadata TEXT NOT NULL)");
            execute("CREATE TABLE IF NOT EXISTS metrics(session_id TEXT REFERENCES sessions(id),context TEXT,kind TEXT,samples INTEGER,bad INTEGER,total_us INTEGER,max_us INTEGER,histogram TEXT,PRIMARY KEY(session_id,context,kind))");
            execute("CREATE TABLE IF NOT EXISTS problems(id TEXT PRIMARY KEY,signature TEXT UNIQUE,label TEXT,status TEXT DEFAULT 'Investigating',notes TEXT DEFAULT '',provisional INTEGER DEFAULT 1)");
            execute("CREATE TABLE IF NOT EXISTS incidents(id TEXT PRIMARY KEY,problem_id TEXT REFERENCES problems(id),session_id TEXT REFERENCES sessions(id),begin_us INTEGER,end_us INTEGER,last_issue_us INTEGER,peak_us INTEGER,bad_count INTEGER,excess_us INTEGER,context TEXT,action TEXT,symptom TEXT,clipped INTEGER,post_complete INTEGER,sample_count INTEGER,details BLOB,details_sha256 TEXT)");
            execute("CREATE INDEX IF NOT EXISTS incident_problem ON incidents(problem_id,session_id)");
            execute("CREATE TABLE IF NOT EXISTS comparisons(id TEXT PRIMARY KEY,problem_id TEXT REFERENCES problems(id),baseline TEXT REFERENCES sessions(id),candidate TEXT REFERENCES sessions(id),scenario TEXT,notes TEXT,result TEXT,created_utc TEXT)");
            execute("PRAGMA user_version=1");
        }
    }catch(...){database_.close();database_=QSqlDatabase();QSqlDatabase::removeDatabase(connection_);throw;}
}
PerformanceStore::~PerformanceStore(){database_.close();database_=QSqlDatabase();QSqlDatabase::removeDatabase(connection_);}
void PerformanceStore::execute(const QString& sql,const QVariantList& values){
    QSqlQuery q(database_);require(q.prepare(sql),q.lastError().text());
    for(const auto& v:values)q.addBindValue(v);
    require(q.exec(),q.lastError().text());
}
QVector<QVariantMap> PerformanceStore::query(const QString& sql,const QVariantList& values) const{
    QSqlQuery q(database_);require(q.prepare(sql),q.lastError().text());
    for(const auto& v:values)q.addBindValue(v);
    require(q.exec(),q.lastError().text());QVector<QVariantMap> rows;
    while(q.next()){QVariantMap r;const auto record=q.record();for(int i=0;i<record.count();++i)r[record.fieldName(i)]=q.value(i);rows.append(r);}
    return rows;
}
void PerformanceStore::begin(){require(database_.transaction(),database_.lastError().text());}
void PerformanceStore::commit(){require(database_.commit(),database_.lastError().text());}
void PerformanceStore::rollback(){database_.rollback();}
QString PerformanceStore::defaultPath(const QString& repository){return qEnvironmentVariable("MNM_PERFORMANCE_DATABASE",QDir(repository).filePath("working/performance/incidents.sqlite3"));}
QJsonObject PerformanceStore::decodeDetails(const QByteArray& bytes,const QString& hash){
    require(bytes.size()>=4&&bytes.size()<=8*1024*1024,"Invalid incident detail extent");
    const auto* p=reinterpret_cast<const unsigned char*>(bytes.constData());
    const quint32 size=(quint32(p[0])<<24)|(quint32(p[1])<<16)|(quint32(p[2])<<8)|p[3];
    require(size<=8*1024*1024,"Incident detail expansion exceeds limit");
    const auto plain=qUncompress(bytes);require(plain.size()==size,"Damaged incident details");
    require(QString::fromLatin1(QCryptographicHash::hash(plain,QCryptographicHash::Sha256).toHex())==hash,"Incident detail hash differs");
    QJsonParseError error;const auto doc=QJsonDocument::fromJson(plain,&error);
    require(error.error==QJsonParseError::NoError&&doc.isObject()&&doc.object()["schema"].toInt()==1,"Unsupported incident detail schema");return doc.object();
}
