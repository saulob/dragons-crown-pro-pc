# The desktop video core (gpu/) linked into libdcp_android.so: -DDCP_ANDROID_GPU=ON (tools/build-android.ps1 -Gpu).
set(DCP_ANDROID_GPU_HEADERS "" CACHE PATH "Header-only dependencies staged by tools/build-android.ps1 -Gpu")
set(DCP_GLSLANG "" CACHE FILEPATH "Host glslang that compiles the video core's shaders")
if (NOT EXISTS "${DCP_ANDROID_GPU_HEADERS}/boost/version.hpp" OR NOT EXISTS "${DCP_GLSLANG}")
    message(FATAL_ERROR "DCP_ANDROID_GPU needs staged headers and glslang; use tools/build-android.ps1 -Gpu")
endif()
set(gpu ${root}/gpu)
foreach (dep imgui magic_enum miniz)
    if (NOT EXISTS "${gpu}/third_party/${dep}/.dcp_commit")
        message(FATAL_ERROR "gpu/third_party/${dep} is missing; use tools/build-android.ps1 -Gpu")
    endif()
endforeach()
set(GLSLANG_COMPILER ${DCP_GLSLANG})
include(${gpu}/host_shaders.cmake)

set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_FUZZERS OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
add_subdirectory(${gpu}/third_party/miniz ${CMAKE_CURRENT_BINARY_DIR}/miniz EXCLUDE_FROM_ALL)
unset(CMAKE_POLICY_DEFAULT_CMP0077)
unset(CMAKE_POLICY_VERSION_MINIMUM)
# miniz picks its 64-bit file calls by a glibc macro that Bionic does not define.
target_compile_definitions(miniz PRIVATE __USE_LARGEFILE64 _LARGEFILE64_SOURCE)
set(SIRIT_USE_SYSTEM_SPIRV_HEADERS OFF CACHE BOOL "" FORCE)
add_subdirectory(${gpu}/third_party/sirit ${CMAKE_CURRENT_BINARY_DIR}/sirit EXCLUDE_FROM_ALL)

file(GLOB_RECURSE video_core CONFIGURE_DEPENDS ${gpu}/shadps4/video_core/*.cpp)
list(FILTER video_core EXCLUDE REGEX "renderdoc\\.cpp$|/renderer_opengl/")
file(GLOB_RECURSE recompiler CONFIGURE_DEPENDS ${gpu}/shadps4/shader_recompiler/*.cpp)
file(GLOB shim CONFIGURE_DEPENDS ${gpu}/shim/*.cpp ${gpu}/shim/*/*.cpp)
# Replaced on Android: window.cpp (gpu_window_android.cpp) and dcp_png.cpp (gpu_png_android.cpp).
list(FILTER shim EXCLUDE REGEX "imgui_impl_gles3\\.cpp$|/shim/window\\.cpp$|/dcp_png\\.cpp$")
set(common "")
# decoder.cpp (Zydis) serves only the x86 SRT walker.
foreach (name error io_file native_clock number_utils path_util rdtsc spin_lock recursive_lock string_util thread
         signal_context)
    list(APPEND common ${gpu}/shadps4/common/${name}.cpp)
endforeach()
list(APPEND common ${gpu}/shim/common/logging/log.cpp)
set(platform gpu_png_android.cpp gpu_sdl_android.cpp gpu_window_android.cpp
    game_settings_android.cpp ${root}/src/advanced_camera.c ${root}/src/pass_points.c ${root}/src/ultrawide_hooks.c
    ${root}/src/character_highlight.cpp ${root}/src/comms_text.c ${root}/src/dcp_keys.c ${root}/src/dcp_keyboard_player.c ${root}/src/dcp_pad_assign.c ${root}/src/dcp_mouse.c
    ${root}/src/dcp_pointer_motion.c)

add_library(dcpgpu_android STATIC ${video_core} ${recompiler} ${common} ${shim} ${platform}
    ${gpu}/shadps4/core/libraries/gnmdriver/gnmdriver.cpp
    ${gpu}/shadps4/core/libraries/videoout/driver.cpp ${gpu}/shadps4/core/libraries/videoout/video_out.cpp
    ${gpu}/shadps4/core/libraries/kernel/equeue.cpp
    ${gpu}/third_party/imgui/imgui.cpp ${gpu}/third_party/imgui/imgui_draw.cpp
    ${gpu}/third_party/imgui/imgui_tables.cpp ${gpu}/third_party/imgui/imgui_widgets.cpp
    ${gpu}/third_party/imgui/backends/imgui_impl_vulkan.cpp)
set_target_properties(dcpgpu_android PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
add_dependencies(dcpgpu_android host_shaders)
target_include_directories(dcpgpu_android PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${gpu}/shim ${gpu}/shadps4 ${root}/src
    ${root}/launcher ${root}/third_party/trg-launcher/include ${SHADER_INCLUDE} ${gpu}/third_party/gcn/include
    ${gpu}/third_party/half/include ${gpu}/third_party/imgui ${gpu}/third_party/imgui/backends
    ${gpu}/third_party/magic_enum/include ${gpu}/third_party/magic_enum/include/magic_enum)
target_include_directories(dcpgpu_android SYSTEM PRIVATE ${DCP_ANDROID_GPU_HEADERS} ${DCP_ANDROID_GPU_HEADERS}/vma)
target_compile_definitions(dcpgpu_android PRIVATE BOOST_ASIO_STANDALONE NDEBUG IMGUI_IMPL_VULKAN_NO_PROTOTYPES
    FMT_HEADER_ONLY XXH_INLINE_ALL DCP_FONT_PATH="${gpu}/third_party/fonts/DejaVuSans.ttf"
    DCP_COMMS_ICONS_PATH="${root}/assets/comms/icons.png")
# The Gradle Debug build compiles at -O0, far too slow for a renderer and shader translator.
target_compile_options(dcpgpu_android PRIVATE -O2 -fno-omit-frame-pointer -Wno-deprecated-declarations
    -Wno-missing-field-initializers "$<$<COMPILE_LANGUAGE:C,CXX>:-ffile-prefix-map=${root}/=>")
target_link_libraries(dcpgpu_android PRIVATE sirit miniz)

# One VideoOut port state: the video core's. runtime_videoout.c is the build without it.
get_target_property(dcp_android_sources dcp_android SOURCES)
list(FILTER dcp_android_sources EXCLUDE REGEX "runtime_videoout\\.c$")
set_property(TARGET dcp_android PROPERTY SOURCES ${dcp_android_sources})
target_compile_definitions(dcp_android PRIVATE DCP_ANDROID_GPU=1)
# The game services (online play, statistics, the launcher models): see dcp_android_game_services in CMakeLists.txt.
target_sources(dcp_android PRIVATE ${dcp_android_game_services})

# Menu & Subtitles translations: the desktop launcher's pipeline (game_translation.cpp) with the same embedded tables,
# generated by the same launcher/embed_files.cmake (launcher/CMakeLists.txt).
function(dcp_android_embed SYMBOL NAME PATTERN)
    set(files)
    foreach (pattern ${PATTERN} ${ARGN})
        file(GLOB found CONFIGURE_DEPENDS ${root}/${pattern})
        list(APPEND files ${found})
    endforeach()
    list(SORT files)
    set(list_file ${CMAKE_CURRENT_BINARY_DIR}/generated/${NAME}.txt)
    file(CONFIGURE OUTPUT ${list_file} CONTENT "${files}")
    set(source ${CMAKE_CURRENT_BINARY_DIR}/generated/${NAME}_data.cpp)
    add_custom_command(OUTPUT ${source}
        COMMAND ${CMAKE_COMMAND} -DINPUT_LIST=${list_file} -DOUTPUT=${source} -DSYMBOL=${SYMBOL}
                -P ${root}/launcher/embed_files.cmake
        DEPENDS ${list_file} ${files} ${root}/launcher/embed_files.cmake
        COMMENT "Embedding ${PATTERN}")
    target_sources(dcp_android PRIVATE ${source})
endfunction()
dcp_android_embed(kPtBrTranslation ptbr_translation localization/pt-BR/sheets/*.json)
dcp_android_embed(kPtBrSources ptbr_source_maps localization/pt-BR/sources/*.json)
dcp_android_embed(kPtBrVisualPatches ptbr_visual localization/pt-BR/visual/*.dcpx.z)
dcp_android_embed(kEnTranslation en_translation localization/en/sheets/*.json)
dcp_android_embed(kEnSources en_source_maps localization/en/sources/*.json)
dcp_android_embed(kRuTranslation ru_sheets localization/ru/sheets/*.json)
dcp_android_embed(kRuSources ru_sources localization/ru/sources/*.json)
dcp_android_embed(kRuFont ru_font localization/ru/font/*.glyphs.z)
dcp_android_embed(kKoTranslation ko_sheets localization/ko/sheets/*.json)
dcp_android_embed(kKoFont ko_font localization/ko/font/*.glyphs.z)
target_sources(dcp_android PRIVATE ${root}/launcher/game_translation.cpp ${root}/launcher/fms_sheet.cpp
    ${root}/launcher/latin_font.cpp ${root}/launcher/cyrillic_font.cpp ${root}/launcher/hangul_font.cpp
    ${root}/src/default_message_hook.c)
target_link_libraries(dcp_android PRIVATE dcpgpu_android jnigraphics)
message(STATUS "Android video core: dcpgpu_android linked into libdcp_android.so")

# The character appearance runtime (wizard_hood.cpp, appearance_runtime.cpp): libpng of android/deps.txt, the
# desktop's release. Static and without its tools; zlib is the platform's.
if (NOT EXISTS "${root}/third_party/libpng/CMakeLists.txt")
    message(FATAL_ERROR "third_party/libpng is missing; tools/build-android.ps1 fetches it (android/deps.txt)")
endif()
foreach (option PNG_SHARED PNG_TESTS PNG_TOOLS PNG_FRAMEWORK)
    set(${option} OFF CACHE BOOL "" FORCE)
endforeach()
set(PNG_STATIC ON CACHE BOOL "" FORCE)
set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)
add_subdirectory(${root}/third_party/libpng ${CMAKE_CURRENT_BINARY_DIR}/libpng EXCLUDE_FROM_ALL)
target_compile_options(png_static PRIVATE -O2)
target_link_libraries(dcp_android PRIVATE png_static)

# The desktop launcher, every page and model, drawn by Dear ImGui on GLES 3 (launcher_host_android.cpp instead of the
# SDL host.cpp). TRG's curl downloads are http_android.cpp; the updater's ZIP reader uses the video core's miniz.
set(launcher_pages
    file_browser headless install_source game_patches header_art home_art home_community home_portraits home_stats
    device_reports incident_report leaderboard_model trophy_sync log_scrubber report_history online_client options page_icons paths
    trophy_content save_edit inventory_data modifier_values item_catalog inventory_model save_import save_page_model
    save_sfo save_zip save_ps3 save_ps3_layout crypto_hmac sprite_render character_art editor_model appearance_runtime
    appearance_loader wizard_hood hp_override_runtime appearance_remote home_page incident_page launcher
    leaderboard_page integrity_badge my_reports online_lists online_page package_browser problem_dialog shift_key trophy_page
    update_config editor_page editor_inventory game_install_ui mobile_dialog save_page android_driver_page
    android_storage_page)
set(launcher_updater json github_release sha256 update_controller update_job update_paths update_platform update_ui
    update_zip version)
list(TRANSFORM launcher_pages PREPEND ${root}/launcher/)
list(TRANSFORM launcher_pages APPEND .cpp)
list(TRANSFORM launcher_updater PREPEND ${root}/launcher/updater/)
list(TRANSFORM launcher_updater APPEND .cpp)
target_sources(dcp_android PRIVATE ${launcher_pages} ${launcher_updater} launcher_host_android.cpp http_android.cpp
    ${root}/third_party/trg-launcher/src/launcher.cpp ${root}/third_party/trg-launcher/src/headers.cpp
    ${gpu}/third_party/imgui/backends/imgui_impl_opengl3.cpp)
set_property(SOURCE ${root}/launcher/launcher.cpp ${root}/launcher/update_config.cpp APPEND PROPERTY
    COMPILE_DEFINITIONS DCP_PORT_VERSION="${PROJECT_VERSION}")
# The Editor's appearance art (texture decode, region maps, sprite composition, BC7 re-encode) is per-pixel work that the
# Debug build's -O0 made take minutes on a phone; optimized as the installer is.
if (DCP_ANDROID_INSTALLER_OPT)
    foreach (source appearance_custom appearance_loader appearance_runtime character_art fighter_bare_head game_mbs
            game_texture sprite_render wizard_hood)
        set_property(SOURCE ${root}/launcher/${source}.cpp APPEND PROPERTY COMPILE_OPTIONS ${DCP_ANDROID_INSTALLER_OPT})
    endforeach()
endif()
set_property(SOURCE ${gpu}/third_party/imgui/backends/imgui_impl_opengl3.cpp APPEND PROPERTY
    COMPILE_DEFINITIONS IMGUI_IMPL_OPENGL_ES3)
set_property(SOURCE ${root}/third_party/trg-launcher/src/launcher.cpp ${root}/third_party/trg-launcher/src/headers.cpp
    APPEND PROPERTY COMPILE_OPTIONS -std=c++17)
target_include_directories(dcp_android PRIVATE ${root}/launcher/updater ${gpu}/third_party/imgui
    ${gpu}/third_party/imgui/backends)
# The launcher pages and the host include <SDL3/SDL.h>; its symbols are the shim's (gpu_sdl_android.cpp).
target_include_directories(dcp_android SYSTEM PRIVATE ${DCP_ANDROID_GPU_HEADERS})
dcp_android_embed(kPageIconFiles page_icons assets/launcher/icons/*.svg packaging/icons/app-icon.svg)
dcp_android_embed(kWizardHoodArt wizard_hood_art assets/launcher/wizard-hood/*.png)
foreach (patch "kXboxPromptsPatch;xbox-prompts;prompts_patch" "kSpiderSafeModePatch;arachnophobia-spider;spider_patch")
    list(GET patch 0 symbol)
    list(GET patch 1 file)
    list(GET patch 2 name)
    set(source ${CMAKE_CURRENT_BINARY_DIR}/generated/${name}_data.cpp)
    add_custom_command(OUTPUT ${source}
        COMMAND ${CMAKE_COMMAND} -DINPUT=${root}/launcher/prompts/${file}.dcpx -DOUTPUT=${source} -DSYMBOL=${symbol}
                -P ${root}/launcher/embed.cmake
        DEPENDS ${root}/launcher/prompts/${file}.dcpx ${root}/launcher/embed.cmake
        COMMENT "Embedding launcher/prompts/${file}.dcpx")
    target_sources(dcp_android PRIVATE ${source})
endforeach()
target_link_libraries(dcp_android PRIVATE miniz EGL GLESv3)
