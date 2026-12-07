# draconix, built against a Kyubu checkout: cmake -S <kyubu> -B build -DKYUBU_MODS=<this folder> (README.md).
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  message(FATAL_ERROR "Build this mod through a Kyubu checkout: cmake -S <kyubu> -B build -DKYUBU_MODS=${CMAKE_CURRENT_SOURCE_DIR}")
endif()
# It needs the headers of two other mods: EMTweaks (required) and BossBar (optional in game, needed to build).
set(EMTWEAKS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../emtweaks" CACHE PATH "a checkout of the EMTweaks repository")
set(BOSSBAR_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../bossbar" CACHE PATH "a checkout of the BossBar repository")
if(NOT EXISTS "${EMTWEAKS_DIR}/emtweaks/api/emtweaks.h" OR NOT EXISTS "${BOSSBAR_DIR}/bossbar/api/bossbar.h")
  message(FATAL_ERROR "draconix needs EMTweaks and BossBar: pass -DEMTWEAKS_DIR=<checkout> and -DBOSSBAR_DIR=<checkout>")
endif()
# The effects are the Animator's own code, so the game shows what the preview shows.
set(DRAGON_FX_SOURCES ${CMAKE_SOURCE_DIR}/tools/animator/effects.cpp ${CMAKE_SOURCE_DIR}/tools/animator/particles.cpp
  ${CMAKE_SOURCE_DIR}/tools/animator/cubmesh.cpp ${CMAKE_SOURCE_DIR}/tools/animator/camera.cpp)
kyubu_native_mod(gameplay-mods ${CMAKE_CURRENT_SOURCE_DIR} draconix draconix/src/main.cpp draconix/src/legs.cpp
  draconix/src/music.cpp draconix/src/music_decode.cpp ${CMAKE_SOURCE_DIR}/loader/src/game/creature_body_core.cpp ${DRAGON_FX_SOURCES})
target_include_directories(draconix PRIVATE ${TP}/stb_vorbis ${CMAKE_SOURCE_DIR}/loader/src/game ${EMTWEAKS_DIR}/emtweaks/api
  ${BOSSBAR_DIR}/bossbar/api)
target_link_libraries(draconix PRIVATE kyubu_rig)
# data/dragon.clips.kbin holds the clips parsed; a build on Windows remakes it when a clip changes.
if(CMAKE_HOST_WIN32)
  set(DRAGON_CLIP_NAMES idle sleep sleep_down sleep_up bite flame leap_jump leap_land walk walk_left walk_right gallop gallop_left gallop_right walk_back hatch fly hover pet_gallop pet_gallop_left pet_gallop_right climb glide land)
  set(DRAGON_CLIP_FILES "")
  foreach(clip ${DRAGON_CLIP_NAMES})
    list(APPEND DRAGON_CLIP_FILES ${CMAKE_CURRENT_SOURCE_DIR}/draconix/data/${clip}.anim.toml)
  endforeach()
  add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/dragon_clips.stamp
    COMMAND kanim pack ${CMAKE_CURRENT_SOURCE_DIR}/draconix/data/dragon.clips.kbin ${DRAGON_CLIP_FILES}
    COMMAND ${CMAKE_COMMAND} -E touch ${CMAKE_CURRENT_BINARY_DIR}/dragon_clips.stamp
    DEPENDS kanim ${DRAGON_CLIP_FILES} VERBATIM)
  add_custom_target(dragon_clips_pack DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/dragon_clips.stamp)
  add_dependencies(stage_draconix dragon_clips_pack)
endif()
if(KYUBU_BUILD_TESTS)
  file(GLOB DRAGON_TESTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_*.cpp)
  add_executable(draconix_tests ${DRAGON_TESTS} ${DRAGON_FX_SOURCES} ${CMAKE_CURRENT_SOURCE_DIR}/draconix/src/legs.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/draconix/src/music_decode.cpp ${CMAKE_SOURCE_DIR}/loader/src/game/creature_body_core.cpp)
  target_include_directories(draconix_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/draconix/src ${TP}/doctest ${TP}/stb_vorbis
    ${CMAKE_SOURCE_DIR}/loader/src/game ${CMAKE_SOURCE_DIR}/tools/animator ${EMTWEAKS_DIR}/emtweaks/api ${EMTWEAKS_DIR}/emtweaks/src
    ${CMAKE_SOURCE_DIR}/sdk/include)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(draconix_tests PRIVATE -msse2 -mfpmath=sse)   # as the mod builds
  endif()
  target_compile_definitions(draconix_tests PRIVATE DB_MOD_DIR="${CMAKE_CURRENT_SOURCE_DIR}/draconix")
  target_link_libraries(draconix_tests PRIVATE kyubu_rig ${KYUBU_STATIC_LINK})
  add_test(NAME draconix_tests COMMAND draconix_tests)
endif()
