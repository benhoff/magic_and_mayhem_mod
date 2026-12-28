cmake_minimum_required(VERSION 3.16)
project(mnm_lockstep_net LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Network)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

# Pure-native Qt-free simulation core (mnm-pe32-lockstep + mnm-world).
add_library(mnm-lockstep-core STATIC
    ../../game/simulation/pe32_lockstep.cpp
    ../../game/simulation/world.cpp
    ../../game/simulation/tick_clock.cpp
    ../../game/simulation/movement.cpp
    ../../game/simulation/occupancy.cpp
    ../../game/persistence/snapshot.cpp)
target_include_directories(mnm-lockstep-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../../game")
target_compile_options(mnm-lockstep-core PRIVATE -Wall -Wextra -Werror -pedantic)

# Cross-platform Qt6::Network UDP/TCP/Hybrid adapter, LAN discovery, UPnP/NAT-PMP, relay & dedicated lobby server.
add_library(mnm-qt-lockstep-transport STATIC
    lockstep_transport.cpp
    lockstep_transport.hpp
    lan_discovery.cpp
    lan_discovery.hpp
    nat_port_mapper.cpp
    nat_port_mapper.hpp
    relay_server.cpp
    relay_server.hpp
    tls_config.cpp
    tls_config.hpp
    dedicated_server.cpp
    dedicated_server.hpp)
target_include_directories(mnm-qt-lockstep-transport PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(mnm-qt-lockstep-transport PUBLIC QT_NO_KEYWORDS)
target_link_libraries(mnm-qt-lockstep-transport PUBLIC mnm-lockstep-core Qt6::Core Qt6::Network)
target_compile_options(mnm-qt-lockstep-transport PRIVATE -Wall -Wextra -Werror -pedantic)

# Standalone cross-platform lockstep host/peer process for real OS socket sessions.
add_executable(mnm-lockstep-peer lockstep_peer_main.cpp)
target_link_libraries(mnm-lockstep-peer PRIVATE mnm-qt-lockstep-transport)
target_compile_options(mnm-lockstep-peer PRIVATE -Wall -Wextra -Werror -pedantic)

# Persistent standalone dedicated lobby + lockstep server (Hybrid TCP+UDP + LAN beacon + UPnP + Relay).
add_executable(mnm-dedicated-server dedicated_server_main.cpp)
target_link_libraries(mnm-dedicated-server PRIVATE mnm-qt-lockstep-transport)
target_compile_options(mnm-dedicated-server PRIVATE -Wall -Wextra -Werror -pedantic)

# Lightweight NAT-traversal room-code TCP relay server.
add_executable(mnm-relay-server relay_server_main.cpp)
target_link_libraries(mnm-relay-server PRIVATE mnm-qt-lockstep-transport)
target_compile_options(mnm-relay-server PRIVATE -Wall -Wextra -Werror -pedantic)

include(CTest)
if(BUILD_TESTING)
    add_executable(qt-lockstep-transport-test ../../tests/qt-lockstep-transport-test.cpp)
    target_link_libraries(qt-lockstep-transport-test PRIVATE mnm-qt-lockstep-transport)
    target_compile_options(qt-lockstep-transport-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME qt-lockstep-transport COMMAND qt-lockstep-transport-test)
    set_tests_properties(qt-lockstep-transport PROPERTIES TIMEOUT 30)

    add_test(NAME qt-lockstep-multiprocess
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/test-qt-lockstep-multiprocess.py"
                "$<TARGET_FILE:mnm-lockstep-peer>")
    set_tests_properties(qt-lockstep-multiprocess PROPERTIES TIMEOUT 45)
endif()
