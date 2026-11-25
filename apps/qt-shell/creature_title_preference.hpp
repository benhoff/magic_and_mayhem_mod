#pragma once
#include <QSettings>
// Host-only preference; never enters the original engine's seven-value wire.
namespace mnm::host {
inline bool creatureTitlesEnabled(QSettings& settings){
    return settings.value("presentation/v1/showCreatureTitles",true).toBool();
}
inline bool saveCreatureTitles(QSettings& settings,bool enabled){
    settings.setValue("presentation/v1/showCreatureTitles",enabled);settings.sync();
    return settings.status()==QSettings::NoError;
}
}
