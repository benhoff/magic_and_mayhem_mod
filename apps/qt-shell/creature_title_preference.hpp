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
inline int nativeZoomPercent(QSettings& settings){
    const int value=settings.value("presentation/v1/nativeZoomPercent",100).toInt();
    if(value>=175)return 200;
    if(value>=125)return 150;
    return 100;
}
inline bool saveNativeZoomPercent(QSettings& settings,int percent){
    const int normalized=percent>=175?200:(percent>=125?150:100);
    settings.setValue("presentation/v1/nativeZoomPercent",normalized);settings.sync();
    return settings.status()==QSettings::NoError;
}
}
