#pragma once
#include <QProcessEnvironment>
#include <QStringList>

// Application launch policy only. Widgets do not own observation addresses.
inline QString combatTraceLaunchArguments(const QProcessEnvironment& environment,
                                         bool nativeCommands, QStringList& arguments) {
    if(environment.contains("MNM_COMBAT_TRACE"))
        return QStringLiteral("Combat trace output must be assigned by the launcher.");
    if(!environment.contains("MNM_COMBAT_TRACE_ACTIVE"))return {};
    if(environment.value("MNM_COMBAT_TRACE_ACTIVE")!=QStringLiteral("1"))
        return QStringLiteral("MNM_COMBAT_TRACE_ACTIVE must be absent or 1.");
    if(!nativeCommands||environment.value("MNM_NATIVE_DRAW",QStringLiteral("1"))==QStringLiteral("0")||
       environment.value("MNM_PUBLIC_RESIDENT_WORLD")!=QStringLiteral("1"))
        return QStringLiteral("Combat tracing requires resident native gameplay.");
    arguments.append({QStringLiteral("--campaign-observe"),QStringLiteral("--combat-trace")});
    return {};
}
