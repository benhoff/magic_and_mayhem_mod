#pragma once
#include <QString>
#include <QPoint>
#include <array>
#include <cstdint>
#include <optional>
struct CreatureHover {
    std::uint32_t sequence=0,epoch=0,slot=0,type=0,owner=0;
    QPoint point;
    std::array<std::uint32_t,4> camera{};
    bool sameCreature(const CreatureHover& b) const{
        return epoch==b.epoch&&slot==b.slot&&type==b.type&&owner==b.owner&&camera==b.camera;
    }
};
inline QString creatureTypeTitle(std::uint32_t type){
    // Installed CREATURE_0..26 identities; presentation spelling only.
    static const char* const names[]={"Wizard","Brownie","Centaur","Elf","Griffin","Hero",
        "Phoenix","Unicorn","Black Dog","Manticore","Redcap","Skeleton","Vampire",
        "Wraith","Zombie","Bat","Basilisk","Crocodile","Dragon","Faun",
        "Champion of Law","Troll","Eye","Champion of Chaos","Wizard","Wizard","Wizard"};
    return type<27?QString::fromLatin1(names[type]):QString{};
}
