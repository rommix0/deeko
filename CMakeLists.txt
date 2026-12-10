cmake_minimum_required(VERSION 3.22)
project(Deeko VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Static C++ runtime: the app and the plugin run on PCs without the Visual C++ Redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Engine: plain C++, no JUCE.
file(GLOB ENGINE_SOURCES CONFIGURE_DEPENDS src/engine/*.cpp)
list(REMOVE_ITEM ENGINE_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/engine/KernelsNone.cpp)
file(GLOB CIRCUIT_FILES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/engine/circuits/*.cir)
set(CIRCUITS_CPP ${CMAKE_BINARY_DIR}/gen/Circuits.cpp)
add_custom_command(OUTPUT ${CIRCUITS_CPP}
    COMMAND ${CMAKE_COMMAND} -DOUT=${CIRCUITS_CPP} "-DFILES=${CIRCUIT_FILES}" -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_circuits.cmake
    DEPENDS ${CIRCUIT_FILES} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_circuits.cmake
    COMMENT "Embedding circuit netlists"
    VERBATIM)
add_library(deeko_engine_core OBJECT ${ENGINE_SOURCES} ${CIRCUITS_CPP})
target_include_directories(deeko_engine_core PUBLIC src/engine)
# The solver's per-netlist kernels, generated from the same netlists by a tool built from the engine itself
# (linked with KernelsNone.cpp, so it has no kernels of its own).
add_executable(gen_kernels tools/gen_kernels.cpp src/engine/KernelsNone.cpp $<TARGET_OBJECTS:deeko_engine_core>)
target_include_directories(gen_kernels PRIVATE src/engine)
set(KERNELS_CPP ${CMAKE_BINARY_DIR}/gen/Kernels.cpp)
add_custom_command(OUTPUT ${KERNELS_CPP}
    COMMAND gen_kernels ${KERNELS_CPP}
    DEPENDS gen_kernels
    COMMENT "Generating circuit kernels"
    VERBATIM)
add_library(deeko_engine STATIC $<TARGET_OBJECTS:deeko_engine_core> ${KERNELS_CPP})
target_include_directories(deeko_engine PUBLIC src/engine)

add_executable(engine_tests tests/engine_tests.cpp tests/sequencer_tests.cpp tests/voice_tests.cpp tests/pattern_tests.cpp tests/host_tests.cpp)
find_package(Threads REQUIRED)
target_link_libraries(engine_tests PRIVATE deeko_engine Threads::Threads)
set_target_properties(engine_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

# render: plays a pattern file through the Machine, writes trigger clicks and prints the trigger times.
add_executable(render tools/render.cpp)
target_link_libraries(render PRIVATE deeko_engine)
set_target_properties(render PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

# voicesim: one voice netlist alone, driven like the step line drives it, for tools/voicecheck.py.
add_executable(voicesim tools/voicesim.cpp)
target_link_libraries(voicesim PRIVATE deeko_engine)
set_target_properties(voicesim PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

# speedtable: regenerates src/engine/SpeedTable.cpp (checked in) from the clock simulation.
add_executable(speedtable tools/speedtable.cpp)
target_link_libraries(speedtable PRIVATE deeko_engine)
set_target_properties(speedtable PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
