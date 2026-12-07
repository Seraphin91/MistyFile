cmake_minimum_required(VERSION 3.16)
project(MistyFile CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)

set(SB_WARNINGS "")
if (CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set(SB_WARNINGS -Wall -Wextra)
endif()

# ---------------------------------------------------------------- Code commun (PC et Switch)
add_library(sb_core STATIC
    core/agent.cpp
    core/binary_io.cpp
    core/crypto.cpp
    core/i18n.cpp
    core/model.cpp
    core/net.cpp
    core/nro.cpp
    core/protocol.cpp
    core/secure.cpp
    core/sha256.cpp
    core/tree.cpp)
target_include_directories(sb_core PUBLIC core ui)
target_compile_options(sb_core PRIVATE ${SB_WARNINGS})
if (WIN32)
    target_compile_definitions(sb_core PUBLIC _WIN32_WINNT=0x0A00 WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
    target_link_libraries(sb_core PUBLIC ws2_32 bcrypt)
endif()

# Modèle de l'app Switch (copie de l'état du PC), sans interface.
add_library(sb_remote STATIC remote/remote_model.cpp)
target_include_directories(sb_remote PUBLIC remote)
target_link_libraries(sb_remote PUBLIC sb_core)
target_compile_options(sb_remote PRIVATE ${SB_WARNINGS})

# ---------------------------------------------------------------- Logique PC (sans interface)
add_library(sb_pc STATIC
    pc/config.cpp
    pc/control_server.cpp
    pc/controller.cpp
    pc/engine.cpp
    pc/fake_backend.cpp
    pc/fs_tree.cpp
    pc/icons.cpp
    pc/pairings.cpp
    pc/pc_util.cpp
    pc/sync.cpp)
target_include_directories(sb_pc PUBLIC pc)
target_link_libraries(sb_pc PUBLIC sb_core Threads::Threads)
target_compile_options(sb_pc PRIVATE ${SB_WARNINGS})
if (WIN32)
    target_link_libraries(sb_pc PUBLIC shell32 ole32 uuid windowscodecs crypt32 iphlpapi)
endif()

# ---------------------------------------------------------------- Interface commune (Dear ImGui)
set(IMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui)
add_library(imgui STATIC
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp)
target_include_directories(imgui PUBLIC ${IMGUI_DIR})
target_compile_definitions(imgui PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS)

add_library(sb_ui STATIC
    ui/home.cpp
    ui/png_write.cpp
    ui/screens.cpp
    ui/soft_render.cpp
    ui/widgets.cpp
    remote/switch_app.cpp)
target_include_directories(sb_ui PUBLIC ui remote)
target_link_libraries(sb_ui PUBLIC sb_remote imgui)
target_compile_options(sb_ui PRIVATE ${SB_WARNINGS})

# ---------------------------------------------------------------- Outils de test
# Fausse Switch (tests sans console), test de bout en bout, captures d'écran des interfaces.
add_executable(mistyfile-fake-switch pc/fake_switch.cpp)
target_link_libraries(mistyfile-fake-switch PRIVATE sb_pc)
add_executable(mistyfile-selftest pc/selftest.cpp)
target_link_libraries(mistyfile-selftest PRIVATE sb_pc sb_remote)
target_compile_definitions(mistyfile-selftest PRIVATE SB_SOURCE_DIR="${CMAKE_SOURCE_DIR}")  # vérification des traductions
add_executable(mistyfile-uitest pc/uitest.cpp)
target_link_libraries(mistyfile-uitest PRIVATE sb_pc sb_ui)
set(SB_EXECUTABLES mistyfile-fake-switch mistyfile-selftest mistyfile-uitest)

# ---------------------------------------------------------------- App PC avec interface (Windows)
if (WIN32)
    add_library(imgui_win STATIC
        ${IMGUI_DIR}/backends/imgui_impl_dx11.cpp
        ${IMGUI_DIR}/backends/imgui_impl_win32.cpp)
    target_include_directories(imgui_win PUBLIC ${IMGUI_DIR}/backends)
    target_link_libraries(imgui_win PUBLIC imgui d3d11 dxgi d3dcompiler dwmapi)

    enable_language(RC)
    add_executable(MistyFile WIN32
        pc/gui/app.cpp
        pc/gui/main_win.cpp
        pc/gui/win_dialogs.cpp
        pc/gui/mistyfile.rc)
    target_include_directories(MistyFile PRIVATE pc/gui)
    target_link_libraries(MistyFile PRIVATE sb_pc sb_ui imgui_win)
    target_compile_options(MistyFile PRIVATE ${SB_WARNINGS})
    list(APPEND SB_EXECUTABLES MistyFile)
endif()

# MinGW de CLion : pas de lien 100 % statique possible (libwinpthread demande l'UCRT),
# on embarque libgcc / libstdc++ et on copie libwinpthread-1.dll à côté des exe.
if (MINGW)
    foreach(target ${SB_EXECUTABLES})
        target_link_options(${target} PRIVATE -static-libgcc -static-libstdc++)
    endforeach()
    get_filename_component(SB_MINGW_BIN "${CMAKE_CXX_COMPILER}" DIRECTORY)
    if (EXISTS "${SB_MINGW_BIN}/libwinpthread-1.dll")
        add_custom_command(TARGET mistyfile-selftest POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SB_MINGW_BIN}/libwinpthread-1.dll"
                    "$<TARGET_FILE_DIR:mistyfile-selftest>")
    endif()
endif()
