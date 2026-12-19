set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} ${PROJECT_SOURCE_DIR}/CMakeModules)

add_library(citra_sdl STATIC EXCLUDE_FROM_ALL
    config.cpp
    config.h
    default_ini.h
    emu_window/emu_window_sdl2.cpp
    gv_xbox.cpp
    gv_xbox.h
    gv_carry.cpp
    gv_carry.h
    emu_window/emu_window_sdl2.h
    citra_sdl.cpp
    precompiled_headers.h
    resource.h
)

if (ENABLE_SOFTWARE_RENDERER)
    target_sources(citra_sdl PRIVATE
        emu_window/emu_window_sdl2_sw.cpp
        emu_window/emu_window_sdl2_sw.h
    )
endif()
if (ENABLE_OPENGL)
    target_sources(citra_sdl PRIVATE
        emu_window/emu_window_sdl2_gl.cpp
        emu_window/emu_window_sdl2_gl.h
    )
endif()
if (ENABLE_VULKAN)
    target_sources(citra_sdl PRIVATE
        emu_window/emu_window_sdl2_vk.cpp
        emu_window/emu_window_sdl2_vk.h
    )
endif()

create_target_directory_groups(citra_sdl)

target_link_libraries(citra_sdl PRIVATE citra_common citra_core input_common network)
target_link_libraries(citra_sdl PRIVATE inih)
if (MSVC)
    target_link_libraries(citra_sdl PRIVATE getopt)
endif()
target_link_libraries(citra_sdl PRIVATE ${PLATFORM_LIBRARIES} SDL2::SDL2 Threads::Threads)

if (ENABLE_OPENGL)
    target_link_libraries(citra_sdl PRIVATE glad)
endif()

if (CITRA_USE_PRECOMPILED_HEADERS)
    target_precompile_headers(citra_sdl PRIVATE precompiled_headers.h)
endif()

# Game Vault (Xbox): the pause menu, drawn with Dear ImGui (MIT, externals/gv-imgui) over the game picture
if (WIN32 AND ENABLE_OPENGL)
    set(GV_IMGUI ${PROJECT_SOURCE_DIR}/externals/gv-imgui)
    target_sources(citra_sdl PRIVATE
        gv_menu.cpp
        gv_menu.h
        ${GV_IMGUI}/imgui.cpp
        ${GV_IMGUI}/imgui_draw.cpp
        ${GV_IMGUI}/imgui_tables.cpp
        ${GV_IMGUI}/imgui_widgets.cpp
        ${GV_IMGUI}/imgui_impl_opengl3.cpp
    )
    target_include_directories(citra_sdl PRIVATE ${GV_IMGUI})
    # ImGui's OpenGL code uses Azahar's GL loader (glad), loaded from our Mesa
    set_source_files_properties(${GV_IMGUI}/imgui_impl_opengl3.cpp PROPERTIES
        COMPILE_DEFINITIONS IMGUI_IMPL_OPENGL_LOADER_CUSTOM COMPILE_OPTIONS "/FIglad/glad.h"
        SKIP_PRECOMPILE_HEADERS ON)
    set_source_files_properties(gv_menu.cpp ${GV_IMGUI}/imgui.cpp ${GV_IMGUI}/imgui_draw.cpp
        ${GV_IMGUI}/imgui_tables.cpp ${GV_IMGUI}/imgui_widgets.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
    target_compile_definitions(citra_sdl PRIVATE GV_MENU)
endif()
