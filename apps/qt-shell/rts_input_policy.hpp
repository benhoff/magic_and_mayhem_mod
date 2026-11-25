#pragma once
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QString>
#include <Qt>

// Application policy derived from the same staged configuration admitted by the
// launcher. Keep configured shortcuts ahead of the optional WASD camera aliases.
// The launcher owns full schema/chord validation; this reads only reservations.
inline int panChord(int key,Qt::KeyboardModifiers modifiers){
    return key|int(modifiers&Qt::ShiftModifier);
}
inline bool loadRtsPanReservations(const QString& directory,QSet<int>& result,QString* error=nullptr){
    auto fail=[&](const QString& reason){if(error)*error=reason;return false;};
    QFile manifest(QDir(directory).filePath("manifest.json"));
    if(!manifest.open(QIODevice::ReadOnly)||manifest.size()>1024*1024)
        return fail("Cannot read staged input policy manifest");
    QJsonParseError parse;
    const auto document=QJsonDocument::fromJson(manifest.readAll(),&parse);
    if(parse.error!=QJsonParseError::NoError||!document.isObject())return fail("Invalid staged input policy manifest");
    const auto metadata=document.object();QSet<int> reserved;
    if(metadata.value("rts_controls").toBool()&&metadata.value("rts_controls_mode").toString()=="1"){
        QFile config(QDir(directory).filePath("rts-controls.json"));
        if(!config.open(QIODevice::ReadOnly)||config.size()>16384)return fail("Cannot read staged RTS input policy");
        const auto bytes=config.readAll();
        const auto expected=metadata.value("rts_controls_config_sha256").toString().toLatin1();
        if(expected.size()!=64||QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()!=expected)
            return fail("Staged RTS input policy hash mismatch");
        const auto controls=QJsonDocument::fromJson(bytes,&parse);
        if(parse.error!=QJsonParseError::NoError||!controls.isObject()||controls.object().value("schema").toInt()!=1||
            !controls.object().value("bindings").isObject()||!controls.object().value("spell_slots").isObject())
            return fail("Invalid staged RTS input policy");
        auto reserve=[&](const QString& chord){
            const auto parts=chord.split('+');Qt::KeyboardModifiers modifiers;
            for(int i=0;i+1<parts.size();++i){
                const auto& part=parts[i];const auto flag=part=="Shift"?Qt::ShiftModifier:part=="Ctrl"?Qt::ControlModifier:part=="Alt"?Qt::AltModifier:Qt::NoModifier;
                if(flag==Qt::NoModifier||(modifiers&flag))return false;
                modifiers|=flag;
            }
            const auto key=parts.last();
            if(key.size()==1&&QString("WASD").contains(key)&&!(modifiers&(Qt::ControlModifier|Qt::AltModifier)))
                reserved.insert(panChord(key.front().unicode(),modifiers));
            return !key.isEmpty();
        };
        const auto bindings=controls.object().value("bindings").toObject();
        for(auto it=bindings.begin();it!=bindings.end();++it)
            if(!it.value().isString()||!reserve(it.value().toString()))return fail("Invalid staged RTS shortcut");
        const auto spells=controls.object().value("spell_slots").toObject();
        for(auto it=spells.begin();it!=spells.end();++it)
            if(!reserve(it.key()))return fail("Invalid staged RTS spell shortcut");
    }
    result=reserved;if(error)error->clear();return true;
}
