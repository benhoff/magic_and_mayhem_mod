#pragma once
#include <QJsonObject>
#include <QSqlDatabase>
#include <QVariantMap>
#include <QVector>

// Application storage, independent of widgets and original-game contracts.
// Each instance and its SQLite connection belong to the constructing thread.
class PerformanceStore {
public:
    explicit PerformanceStore(const QString& path,bool create=false);
    ~PerformanceStore();
    PerformanceStore(const PerformanceStore&)=delete;
    PerformanceStore& operator=(const PerformanceStore&)=delete;
    void execute(const QString& sql,const QVariantList& values={});
    QVector<QVariantMap> query(const QString& sql,const QVariantList& values={}) const;
    void begin();
    void commit();
    void rollback();
    static QString defaultPath(const QString& repository);
    static QJsonObject decodeDetails(const QByteArray& bytes,const QString& sha256);
private:
    QString connection_;
    QSqlDatabase database_;
};
