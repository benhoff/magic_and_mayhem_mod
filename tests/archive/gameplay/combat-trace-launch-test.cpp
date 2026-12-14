#include "combat_trace_launch.hpp"
#include <QCoreApplication>
#include <iostream>
#include <stdexcept>
int main(int argc,char** argv)try{
 QCoreApplication app(argc,argv);unsigned checks=0;
 auto check=[&](bool ok){++checks;if(!ok)throw std::runtime_error("Combat launch admission mismatch");};
 QProcessEnvironment env;QStringList args;
 check(combatTraceLaunchArguments(env,false,args).isEmpty()&&args.isEmpty());
 env.insert("MNM_COMBAT_TRACE_ACTIVE","1");env.insert("MNM_PUBLIC_RESIDENT_WORLD","1");
 check(combatTraceLaunchArguments(env,true,args).isEmpty());
 check(args==QStringList({"--campaign-observe","--combat-trace"}));
 for(const auto& invalid:QStringList{"","0","true","11"}){
  auto bad=env;bad.insert("MNM_COMBAT_TRACE_ACTIVE",invalid);QStringList out;
  check(!combatTraceLaunchArguments(bad,true,out).isEmpty()&&out.isEmpty());
 }
 for(const auto& key:QStringList{"MNM_PUBLIC_RESIDENT_WORLD","MNM_NATIVE_DRAW","MNM_COMBAT_TRACE"}){
  auto bad=env;bad.insert(key,key=="MNM_COMBAT_TRACE"?"Z:\\elsewhere":"0");QStringList out;
  check(!combatTraceLaunchArguments(bad,true,out).isEmpty()&&out.isEmpty());
 }
 args.clear();check(!combatTraceLaunchArguments(env,false,args).isEmpty()&&args.isEmpty());
 std::cout<<"{\"success\":true,\"checks\":"<<checks<<",\"original_execution\":false}\n";
 return 0;
}catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
