cmake_minimum_required(VERSION 3.21)
project(fuwafuwadance VERSION 0.1.3
        DESCRIPTION "Play and edit MikuMikuDance models, motions, projects and music"
        HOMEPAGE_URL "https://github.com/ZeonPlay/FuwaFuwaDance"
        LANGUAGES C CXX)

# FuwaFuwaDance: SDL3 + OpenGL 3.3 (libepoxy) + Dear ImGui + Bullet 2.75.

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
include(GNUInstallDirs)

# Release packages that must run on distributions without SDL3 (.deb, .rpm,
# AppImage, tar.gz) build SDL3 from source and link it statically.  SDL still
# loads X11 / Wayland / PipeWire / PulseAudio / ALSA at run time.
option(FFD_BUNDLED_SDL "Build SDL3 from source and link it statically" OFF)
set(FFD_SDL_VERSION 3.4.22)
set(FFD_SDL_SHA256 60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427)

set(FFD_FETCH_ARGS)
if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.24)
    set(FFD_FETCH_ARGS DOWNLOAD_EXTRACT_TIMESTAMP ON)
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(EPOXY REQUIRED IMPORTED_TARGET epoxy)

if(FFD_BUNDLED_SDL)
    include(FetchContent)
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(SDL3
        URL https://github.com/libsdl-org/SDL/releases/download/release-${FFD_SDL_VERSION}/SDL3-${FFD_SDL_VERSION}.tar.gz
        URL_HASH SHA256=${FFD_SDL_SHA256}
        ${FFD_FETCH_ARGS})
    FetchContent_MakeAvailable(SDL3)
    set(FFD_SDL_TARGET SDL3::SDL3-static)
else()
    pkg_check_modules(SDL3 REQUIRED IMPORTED_TARGET sdl3)
    set(FFD_SDL_TARGET PkgConfig::SDL3)
endif()

find_package(glm QUIET)
if(NOT glm_FOUND)
    include(FetchContent)
    FetchContent_Declare(glm
        URL https://github.com/g-truc/glm/archive/refs/tags/1.0.1.tar.gz
        URL_HASH SHA256=9f3174561fd26904b23f0db5e560971cbf9b3cbda0b280f04d5c379d03bf234c
        ${FFD_FETCH_ARGS})
    FetchContent_MakeAvailable(glm)
endif()

# Bullet 2.75, unmodified (third_party/bullet275), so the physics behaves like
# MikuMikuDance v9.32.
set(BULLET_SRC "${CMAKE_CURRENT_SOURCE_DIR}/third_party/bullet275/src")
foreach(component LinearMath BulletCollision BulletDynamics)
    file(GLOB_RECURSE bt_sources CONFIGURE_DEPENDS "${BULLET_SRC}/${component}/*.cpp")
    add_library(ffd_${component} STATIC ${bt_sources})
    target_include_directories(ffd_${component} SYSTEM PUBLIC "${BULLET_SRC}")
    target_compile_options(ffd_${component} PRIVATE -w -fwrapv)
    set_target_properties(ffd_${component} PROPERTIES POSITION_INDEPENDENT_CODE ON)
endforeach()
target_link_libraries(ffd_BulletCollision PUBLIC ffd_LinearMath)
target_link_libraries(ffd_BulletDynamics PUBLIC ffd_BulletCollision)

# Bullet 3.25 (third_party/bullet3, unmodified apart from dropping its build
# files) as a second, selectable engine.  It defines the same names as 2.75,
# so it and the physics code compiled against it are linked into one object
# whose symbols are renamed (cmake/isolate_object.sh); only the factory
# mds::CreateBullet3Physics stays visible.
set(BULLET3_SRC "${CMAKE_CURRENT_SOURCE_DIR}/third_party/bullet3/src")
file(GLOB_RECURSE bt3_sources CONFIGURE_DEPENDS
    "${BULLET3_SRC}/LinearMath/*.cpp"
    "${BULLET3_SRC}/BulletCollision/*.cpp"
    "${BULLET3_SRC}/BulletDynamics/*.cpp")
add_library(ffd_bullet3 OBJECT ${bt3_sources})
target_include_directories(ffd_bullet3 SYSTEM PRIVATE "${BULLET3_SRC}")
# -fno-lto: the sealing below needs real machine code in these objects
# (makepkg builds with -flto=auto, whose objects hold only GCC's IR).
target_compile_options(ffd_bullet3 PRIVATE -w -fwrapv -ffunction-sections -fdata-sections -fno-lto)
set_target_properties(ffd_bullet3 PROPERTIES POSITION_INDEPENDENT_CODE ON)

# The physics code, once per engine.
add_library(ffd_physics275 STATIC src/physics_bullet.cpp)
target_compile_definitions(ffd_physics275 PRIVATE
    FFD_PHYSICS_NS=bullet275 FFD_PHYSICS_FACTORY=CreateBullet275Physics)
target_link_libraries(ffd_physics275 PRIVATE ffd_BulletDynamics)

add_library(ffd_physics3 OBJECT src/physics_bullet.cpp)
target_compile_definitions(ffd_physics3 PRIVATE
    FFD_PHYSICS_NS=bullet3 FFD_PHYSICS_FACTORY=CreateBullet3Physics)
target_include_directories(ffd_physics3 SYSTEM PRIVATE "${BULLET3_SRC}")
target_compile_options(ffd_physics3 PRIVATE -ffunction-sections -fdata-sections -fno-lto)

foreach(physics ffd_physics275 ffd_physics3)
    target_include_directories(${physics} PRIVATE src third_party)
    target_link_libraries(${physics} PRIVATE glm::glm)
    target_compile_definitions(${physics} PRIVATE GLM_ENABLE_EXPERIMENTAL)
    target_compile_options(${physics} PRIVATE -Wall -Wextra -Wno-unused-parameter -g1)
    set_target_properties(${physics} PROPERTIES POSITION_INDEPENDENT_CODE ON)
endforeach()

set(FFD_BULLET3_OBJECT "${CMAKE_CURRENT_BINARY_DIR}/physics_bullet3_isolated.o")
add_custom_command(OUTPUT "${FFD_BULLET3_OBJECT}"
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/cmake/isolate_object.sh"
        "${FFD_BULLET3_OBJECT}" _ZN3mds20CreateBullet3PhysicsERNS_13ModelInstanceE ffd_b3_
        "${CMAKE_LINKER}" "${CMAKE_NM}" "${CMAKE_OBJCOPY}" "${CMAKE_READELF}"
        "$<TARGET_OBJECTS:ffd_physics3>" "$<TARGET_OBJECTS:ffd_bullet3>"
    DEPENDS ffd_physics3 ffd_bullet3 "$<TARGET_OBJECTS:ffd_physics3>" "$<TARGET_OBJECTS:ffd_bullet3>"
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/isolate_object.sh"
    COMMAND_EXPAND_LISTS
    COMMENT "Sealing Bullet 3 into one object"
    VERBATIM)
set_source_files_properties("${FFD_BULLET3_OBJECT}" PROPERTIES EXTERNAL_OBJECT ON GENERATED ON)

add_library(ffd_imgui STATIC
    third_party/imgui/imgui.cpp
    third_party/imgui/imgui_draw.cpp
    third_party/imgui/imgui_tables.cpp
    third_party/imgui/imgui_widgets.cpp
    third_party/imgui/imgui_impl_sdl3.cpp
    third_party/imgui/imgui_impl_opengl3.cpp
)
target_include_directories(ffd_imgui PUBLIC third_party/imgui)
target_link_libraries(ffd_imgui PUBLIC ${FFD_SDL_TARGET})

add_executable(fuwafuwadance
    src/main.cpp
    src/text.cpp
    src/fs.cpp
    src/pmx.cpp
    src/pmd.cpp
    src/vmd.cpp
    src/animation.cpp
    src/physics.cpp
    src/retarget.cpp
    "${FFD_BULLET3_OBJECT}"
    src/renderer.cpp
    src/audio.cpp
    src/image.cpp
    src/app.cpp
    src/ui.cpp
    src/pmm.cpp
    src/export.cpp
    src/process.cpp
    src/diag.cpp
    src/perf.cpp
    src/xfile.cpp
    src/accessory.cpp
)
target_include_directories(fuwafuwadance PRIVATE src third_party)
target_link_libraries(fuwafuwadance PRIVATE
    ffd_imgui ${FFD_SDL_TARGET} PkgConfig::EPOXY glm::glm ffd_physics275)
target_compile_options(fuwafuwadance PRIVATE -Wall -Wextra -Wno-unused-parameter
    -g1) # line tables only: crash / hang reports in the log can name file:line
# -rdynamic: function names in stack traces (diag.cpp)
set_target_properties(fuwafuwadance PROPERTIES ENABLE_EXPORTS ON)
target_compile_definitions(fuwafuwadance PRIVATE
    GLM_ENABLE_EXPERIMENTAL
    FFD_VERSION="${PROJECT_VERSION}")
# Optional: a folder with MikuMikuDance's toon01..10 for development runs.
set(FFD_TOON_DIR "" CACHE PATH "Extra folder searched for toon01..10 (.bmp / .png)")
if(FFD_TOON_DIR)
    target_compile_definitions(fuwafuwadance PRIVATE FFD_TOON_DIR="${FFD_TOON_DIR}")
endif()

# ---- install ----------------------------------------------------------------
install(TARGETS fuwafuwadance RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
# A launcher installed under $HOME runs the binary by absolute path:
# ~/.local/bin is often not on the desktop session's PATH.
file(READ data/fuwafuwadance.desktop FFD_DESKTOP)
if(DEFINED ENV{HOME} AND CMAKE_INSTALL_PREFIX MATCHES "^$ENV{HOME}/")
    string(REPLACE "Exec=fuwafuwadance" "Exec=${CMAKE_INSTALL_FULL_BINDIR}/fuwafuwadance"
           FFD_DESKTOP "${FFD_DESKTOP}")
endif()
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/fuwafuwadance.desktop "${FFD_DESKTOP}")
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/fuwafuwadance.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES data/fuwafuwadance.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES data/fuwafuwadance-256.png DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps
        RENAME fuwafuwadance.png)
install(FILES data/fuwafuwadance.png DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/128x128/apps)
install(FILES data/fuwafuwadance-mime.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/mime/packages)
install(FILES data/io.github.zeonplay.fuwafuwadance.metainfo.xml
        DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
install(FILES LICENSE README.md DESTINATION ${CMAKE_INSTALL_DOCDIR})
install(FILES third_party/bullet275/LICENSE.txt DESTINATION ${CMAKE_INSTALL_DOCDIR}/licenses RENAME bullet.txt)
install(FILES third_party/bullet3/LICENSE.txt DESTINATION ${CMAKE_INSTALL_DOCDIR}/licenses RENAME bullet3.txt)
install(FILES third_party/imgui/LICENSE.txt DESTINATION ${CMAKE_INSTALL_DOCDIR}/licenses RENAME imgui.txt)
install(FILES THIRD-PARTY-NOTICES.md DESTINATION ${CMAKE_INSTALL_DOCDIR})
if(FFD_BUNDLED_SDL)
    install(FILES ${sdl3_SOURCE_DIR}/LICENSE.txt DESTINATION ${CMAKE_INSTALL_DOCDIR}/licenses RENAME SDL3.txt)
endif()

# ---- packages (cpack): tar.gz, .deb, .rpm ----------------------------------
set(CPACK_PACKAGE_NAME fuwafuwadance)
set(CPACK_PACKAGE_VENDOR "ZeonPlay")
set(CPACK_PACKAGE_CONTACT "ZeonPlay <https://github.com/ZeonPlay>")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "${PROJECT_DESCRIPTION}")
set(CPACK_PACKAGE_DESCRIPTION
    "FuwaFuwaDance plays and edits MikuMikuDance data natively on Linux: PMX/PMD models, VMD motions and cameras, .x accessories and stages, .pmm projects, music, Bullet physics like MMD 9.32, and video export through ffmpeg.")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_PACKAGE_FILE_NAME "${CPACK_PACKAGE_NAME}-${PROJECT_VERSION}-linux-x86_64")
set(CPACK_STRIP_FILES OFF) # keep line tables for crash reports
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_DEBIAN_PACKAGE_SECTION graphics)
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "ffmpeg")
set(CPACK_DEBIAN_PACKAGE_HOMEPAGE "${PROJECT_HOMEPAGE_URL}")
set(CPACK_RPM_FILE_NAME RPM-DEFAULT)
set(CPACK_RPM_PACKAGE_LICENSE "MIT")
set(CPACK_RPM_PACKAGE_GROUP "Applications/Multimedia")
set(CPACK_RPM_PACKAGE_URL "${PROJECT_HOMEPAGE_URL}")
set(CPACK_RPM_PACKAGE_AUTOREQ ON)
set(CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION
    /usr/share/applications /usr/share/icons /usr/share/icons/hicolor
    /usr/share/icons/hicolor/128x128 /usr/share/icons/hicolor/128x128/apps
    /usr/share/icons/hicolor/256x256 /usr/share/icons/hicolor/256x256/apps
    /usr/share/icons/hicolor/scalable /usr/share/icons/hicolor/scalable/apps
    /usr/share/mime /usr/share/mime/packages /usr/share/metainfo)
include(CPack)
