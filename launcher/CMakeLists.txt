# The launcher: TRG Launcher (third_party/trg-launcher, fetched by tools\build.ps1) in a window of its own that is
# closed before the loader creates the game window.
set(TRG_DIR ${PROJECT_SOURCE_DIR}/third_party/trg-launcher)
if (NOT EXISTS ${TRG_DIR}/include/trg/launcher.h)
    message(FATAL_ERROR "TRG Launcher is missing: run tools\\build.ps1, which fetches it (gpu\\deps.txt).")
endif()
set(IMGUI_DIR ${PROJECT_SOURCE_DIR}/gpu/third_party/imgui)

# TRG's settings file, platform helpers and HTTPS downloads do not need Dear ImGui.
add_library(trg_core STATIC ${TRG_DIR}/src/settings.cpp ${TRG_DIR}/src/platform.cpp ${TRG_DIR}/src/download.cpp)
target_include_directories(trg_core PUBLIC ${TRG_DIR}/include)
target_compile_definitions(trg_core PRIVATE _CRT_SECURE_NO_WARNINGS)
if (WIN32)
    target_link_libraries(trg_core PRIVATE shell32 ole32 comdlg32 winhttp)
else()
    target_link_libraries(trg_core PRIVATE Threads::Threads)
endif()

# The launcher draws with the Dear ImGui compiled into the video core library.
add_library(trg_launcher STATIC ${TRG_DIR}/src/launcher.cpp ${TRG_DIR}/src/headers.cpp)
target_include_directories(trg_launcher PUBLIC ${IMGUI_DIR})
target_compile_definitions(trg_launcher PRIVATE _CRT_SECURE_NO_WARNINGS)
target_link_libraries(trg_launcher PUBLIC trg_core dcpgpu)

# Written for C++17: in C++20 and later u8string() is a different type.
set_target_properties(trg_core trg_launcher PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)

add_library(dcp_imgui_sdl STATIC ${IMGUI_DIR}/backends/imgui_impl_sdl3.cpp ${IMGUI_DIR}/backends/imgui_impl_sdlrenderer3.cpp)
target_include_directories(dcp_imgui_sdl PUBLIC ${IMGUI_DIR})
target_link_libraries(dcp_imgui_sdl PUBLIC SDL3::SDL3)

# Game files (check, PKG unpacking, install, boot image), the trophies (src/trophies), the settings file, the Display options and the Controller prompts patch:
# no window needed (tests link only this).
find_package(ZLIB REQUIRED)
find_package(PNG REQUIRED)
add_library(dcp_launcher_core STATIC atlas_signatures.cpp boot_image.cpp build_diagnostics.cpp build_scan.cpp build_scan_sites.cpp combat_records.cpp controller_prompts.cpp cpk_patch.cpp executable_identity.cpp file_browser.cpp fms_sheet.cpp game_files.cpp headless.cpp install_lock.cpp install_source.cpp
    feature_sites.cpp game_install.cpp game_patches.cpp game_process.cpp game_profile.cpp game_translation.cpp header_art.cpp home_art.cpp home_community.cpp home_portraits.cpp home_stats.cpp device_reports.cpp incident_report.cpp leaderboard_model.cpp trophy_sync.cpp character_sync.cpp latin_font.cpp cyrillic_font.cpp hangul_font.cpp ${PROJECT_SOURCE_DIR}/src/latin_glyphs.c ${PROJECT_SOURCE_DIR}/src/cyrillic_glyphs.c ${PROJECT_SOURCE_DIR}/src/hangul_glyphs.c log_scrubber.cpp report_history.cpp online_client.cpp online_settings.cpp online_view.cpp voice_language_resources.cpp options.cpp page_icons.cpp paths.cpp pkg_extract.cpp resolution.c resolution_probe.c settings.cpp text_languages.cpp trophy_content.cpp
    save_edit.cpp save_backup.cpp save_data.cpp inventory_data.cpp modifier_values.cpp item_catalog.cpp inventory_model.cpp save_discovery.cpp save_import.cpp save_page_model.cpp save_sfo.cpp save_zip.cpp save_ps3.cpp save_ps3_layout.cpp crypto_hmac.cpp game_texture.cpp game_mbs.cpp
    sprite_render.cpp character_art.cpp editor_model.cpp appearance_custom.cpp appearance_runtime.cpp appearance_loader.cpp fighter_horns.cpp fighter_bare_head.cpp wizard_hood.cpp
    hp_override.cpp hp_override_runtime.cpp character_integrity.cpp
    appearance_remote.cpp ${PROJECT_SOURCE_DIR}/src/appearance_net.cpp updater/json.cpp
    ${PROJECT_SOURCE_DIR}/src/trophies/trophy_data.cpp ${PROJECT_SOURCE_DIR}/src/trophies/trophy_key.cpp ${PROJECT_SOURCE_DIR}/src/trophies/trophy_pack.cpp
    ${PROJECT_SOURCE_DIR}/src/trophies/trophy_runtime.cpp ${PROJECT_SOURCE_DIR}/src/trophies/trophy_service.cpp
    ${PROJECT_SOURCE_DIR}/src/trophies/trophy_store.cpp ${PROJECT_SOURCE_DIR}/src/trophies/trophy_view.cpp
    ${PROJECT_SOURCE_DIR}/src/trophies/trp_archive.cpp
    ${PROJECT_SOURCE_DIR}/src/skip_intro.c ${PROJECT_SOURCE_DIR}/src/gallery_unlock.c ${PROJECT_SOURCE_DIR}/src/default_message_hook.c ${PROJECT_SOURCE_DIR}/src/menu_buttons.c ${PROJECT_SOURCE_DIR}/src/appearance_hooks.c ${PROJECT_SOURCE_DIR}/src/hp_override_hooks.c
    ${PROJECT_SOURCE_DIR}/src/combat_remote.c
    ${PROJECT_SOURCE_DIR}/src/guest_hook.c)
target_include_directories(dcp_launcher_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(dcp_launcher_core PUBLIC trg_core SDL3::SDL3 dcp_ui_text dcp_keys dcp_net dcp_startup_phase PRIVATE ZLIB::ZLIB PNG::PNG)
# Hashes and ciphers: CNG on Windows, OpenSSL's libcrypto elsewhere.
if (WIN32)
    target_sources(dcp_launcher_core PRIVATE crypto_win.cpp)
    target_link_libraries(dcp_launcher_core PRIVATE bcrypt)
    set(DCP_LOG_SOURCE ${PROJECT_SOURCE_DIR}/src/runtime_log.c)
else()
    find_package(OpenSSL REQUIRED COMPONENTS Crypto)
    target_sources(dcp_launcher_core PRIVATE crypto_openssl.cpp)
    target_link_libraries(dcp_launcher_core PRIVATE OpenSSL::Crypto)
    set(DCP_LOG_SOURCE ${PROJECT_SOURCE_DIR}/src/runtime_log_posix.c)
endif()
set(DCP_LOG_SOURCES ${DCP_LOG_SOURCE} ${PROJECT_SOURCE_DIR}/src/runtime_session_log.c)

# The Brazilian Portuguese translation (localization/pt-BR/sheets/*.json) as a table of byte arrays, game_translation.h.
file(GLOB DCP_PTBR_SHEETS CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/localization/pt-BR/sheets/*.json)
list(SORT DCP_PTBR_SHEETS)
# Rewritten only when the list changes, so adding or removing a sheet regenerates the source.
set(DCP_PTBR_LIST ${CMAKE_BINARY_DIR}/generated/ptbr_sheets.txt)
file(CONFIGURE OUTPUT ${DCP_PTBR_LIST} CONTENT "${DCP_PTBR_SHEETS}")
set(DCP_PTBR_SOURCE ${CMAKE_BINARY_DIR}/generated/ptbr_translation_data.cpp)
add_custom_command(OUTPUT ${DCP_PTBR_SOURCE}
    COMMAND ${CMAKE_COMMAND} -DINPUT_LIST=${DCP_PTBR_LIST} -DOUTPUT=${DCP_PTBR_SOURCE} -DSYMBOL=kPtBrTranslation
            -P ${CMAKE_CURRENT_SOURCE_DIR}/embed_files.cmake
    DEPENDS ${DCP_PTBR_LIST} ${DCP_PTBR_SHEETS} ${CMAKE_CURRENT_SOURCE_DIR}/embed_files.cmake
    COMMENT "Embedding the pt-BR translation")
target_sources(dcp_launcher_core PRIVATE ${DCP_PTBR_SOURCE})

# The source record hashes of the slots PT-BR maps by index (localization/pt-BR/sources/*.json), game_translation.h.
file(GLOB DCP_PTBR_SOURCE_MAPS CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/localization/pt-BR/sources/*.json)
list(SORT DCP_PTBR_SOURCE_MAPS)
set(DCP_PTBR_SOURCE_MAP_LIST ${CMAKE_BINARY_DIR}/generated/ptbr_sources.txt)
file(CONFIGURE OUTPUT ${DCP_PTBR_SOURCE_MAP_LIST} CONTENT "${DCP_PTBR_SOURCE_MAPS}")
set(DCP_PTBR_SOURCE_MAP_SOURCE ${CMAKE_BINARY_DIR}/generated/ptbr_source_maps.cpp)
add_custom_command(OUTPUT ${DCP_PTBR_SOURCE_MAP_SOURCE}
    COMMAND ${CMAKE_COMMAND} -DINPUT_LIST=${DCP_PTBR_SOURCE_MAP_LIST} -DOUTPUT=${DCP_PTBR_SOURCE_MAP_SOURCE}
            -DSYMBOL=kPtBrSources -P ${CMAKE_CURRENT_SOURCE_DIR}/embed_files.cmake
    DEPENDS ${DCP_PTBR_SOURCE_MAP_LIST} ${DCP_PTBR_SOURCE_MAPS} ${CMAKE_CURRENT_SOURCE_DIR}/embed_files.cmake
    COMMENT "Embedding the pt-BR source maps")
target_sources(dcp_launcher_core PRIVATE ${DCP_PTBR_SOURCE_MAP_SOURCE})

# The English translation (localization/en/sheets/*.json) as a table of byte arrays, game_translation.h.
file(GLOB DCP_EN_SHEETS CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/localization/en/sheets/*.json)
list(SORT DCP_EN_SHEETS)
set(DCP_EN_SHEET_LIST ${CMAKE_BINARY_DIR}/generated/en_sheets.txt)
file(CONFIGURE OUTPUT ${DCP_EN_SHEET_LIST} CONTENT "${DCP_EN_SHEETS}")
set(DCP_EN_SHEET_SOURCE ${CMAKE_BINARY_DIR}/generated/en_translation_data.cpp)
add_custom_command(OUTPUT ${DCP_EN_SHEET_SOURCE}
    COMMAND ${CMAKE_COMMAND} -DINPUT_LIST=${DCP_EN_SHEET_LIST} -DOUTPUT=${DCP_EN_SHEET_SOURCE} -DSYMBOL=kEnTranslation
            -P ${CMAKE_CURRENT_SOURCE_DIR}/embed_files.cmake
    DEPENDS ${DCP_EN_SHEET_LIST} ${DCP_EN_SHEETS} ${CMAKE_CURRENT_SOURCE_DIR}/embed_files.cmake
    COMMENT "Embedding the English translation")
target_sources(dcp_launcher_core PRIVATE ${DCP_EN_SHEET_SOURCE})

# The English record hashes and slot maps (localization/en/sources/*.json), game_translation.h.
file(GLOB DCP_EN_SOURCE_MAPS CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/localization/en/sources/*.json)
list(SORT DCP_EN_SOURCE_MAPS)
set(DCP_EN_SOURCE_MAP_LIST ${CMAKE_BINARY_DIR}/generated/en_sources.txt)
file(CONFIGURE OUTPUT ${DCP_EN_SOURCE_MAP_LIST} CONTENT "${DCP_EN_SOURCE_MAPS}")
set(DCP_EN_SOURCE_MAP_SOURCE ${CMAKE_BINARY_DIR}/generated/en_source_maps.cpp)
add_custom_command(OUTPUT ${DCP_EN_SOURCE_MAP_SOURCE}
    COMMAND ${CMAKE_COMMAND} -DINPUT_LIST=${DCP_EN_SOURCE_MAP_LIST} -DOUTPUT=${DCP_EN_SOURCE_MAP_SOURCE}
            -DSYMBOL=kEnSources -P ${CMAKE_CURRENT_SOURCE_DIR}/embed_files.cmake
    DEPENDS ${DCP_EN_SOURCE_MAP_LIST} ${DCP_EN_SOURCE_MAPS} ${CMAKE_CURRENT_SOURCE_DIR}/embed_files.cmake
    COMMENT "Embedding the English source maps")
target_sources(dcp_launcher_core PRIVATE ${DCP_EN_SOURCE_MAP_SOURCE})

# The Russian translation (localization/ru): its sheets, its slot map deltas and its letters, game_translation.h.
function(dcp_embed_folder SYMBOL NAME PATTERN)
    file(GLOB files CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/${PATTERN})
    list(SORT files)
    set(list_file ${CMAKE_BINARY_DIR}/generated/${NAME}.txt)
    file(CONFIGURE OUTPUT ${list_file} CONTENT "${files}")
    set(source ${CMAKE_BINARY_DIR}/generated/${NAME}_data.cpp)
    add_custom_command(OUTPUT ${source}
        COMMAND ${CMAKE_COMMAND} -DINPUT_LIST=${list_file} -DOUTPUT=${source} -DSYMBOL=${SYMBOL}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/embed_files.cmake
        DEPENDS ${list_file} ${files} ${CMAKE_CURRENT_SOURCE_DIR}/embed_files.cmake
        COMMENT "Embedding ${PATTERN}")
    target_sources(dcp_launcher_core PRIVATE ${source})
endfunction()
dcp_embed_folder(kWizardHoodArt wizard_hood_art assets/launcher/wizard-hood/*.png)
dcp_embed_folder(kRuTranslation ru_sheets localization/ru/sheets/*.json)
dcp_embed_folder(kRuSources ru_sources localization/ru/sources/*.json)
dcp_embed_folder(kRuFont ru_font localization/ru/font/*.glyphs.z)

# The Korean translation (localization/ko): its sheets and the Hangul syllables drawn for the main font atlas.
dcp_embed_folder(kKoTranslation ko_sheets localization/ko/sheets/*.json)
dcp_embed_folder(kKoFont ko_font localization/ko/font/*.glyphs.z)

# The PT-BR visual patches (localization/pt-BR/visual/*.dcpx.z) as a table of byte arrays, game_translation.h.
file(GLOB DCP_PTBR_VISUAL_PATCHES CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/localization/pt-BR/visual/*.dcpx.z)
list(SORT DCP_PTBR_VISUAL_PATCHES)
set(DCP_PTBR_VISUAL_LIST ${CMAKE_BINARY_DIR}/generated/ptbr_visual_patches.txt)
file(CONFIGURE OUTPUT ${DCP_PTBR_VISUAL_LIST} CONTENT "${DCP_PTBR_VISUAL_PATCHES}")
set(DCP_PTBR_VISUAL_SOURCE ${CMAKE_BINARY_DIR}/generated/ptbr_visual_data.cpp)
add_custom_command(OUTPUT ${DCP_PTBR_VISUAL_SOURCE}
    COMMAND ${CMAKE_COMMAND} -DINPUT_LIST=${DCP_PTBR_VISUAL_LIST} -DOUTPUT=${DCP_PTBR_VISUAL_SOURCE}
            -DSYMBOL=kPtBrVisualPatches -P ${CMAKE_CURRENT_SOURCE_DIR}/embed_files.cmake
    DEPENDS ${DCP_PTBR_VISUAL_LIST} ${DCP_PTBR_VISUAL_PATCHES} ${CMAKE_CURRENT_SOURCE_DIR}/embed_files.cmake
    COMMENT "Embedding the pt-BR visual patches")
target_sources(dcp_launcher_core PRIVATE ${DCP_PTBR_VISUAL_SOURCE})

# The sidebar's page icons (assets/launcher/icons/*.svg) as a table of byte arrays, page_icons.cpp, with the application
# icon, which the Online lists show beside this project's players.
file(GLOB DCP_PAGE_ICONS CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/assets/launcher/icons/*.svg
     ${PROJECT_SOURCE_DIR}/packaging/icons/app-icon.svg)
list(SORT DCP_PAGE_ICONS)
set(DCP_PAGE_ICON_LIST ${CMAKE_BINARY_DIR}/generated/page_icons.txt)
file(CONFIGURE OUTPUT ${DCP_PAGE_ICON_LIST} CONTENT "${DCP_PAGE_ICONS}")
set(DCP_PAGE_ICON_SOURCE ${CMAKE_BINARY_DIR}/generated/page_icon_data.cpp)
add_custom_command(OUTPUT ${DCP_PAGE_ICON_SOURCE}
    COMMAND ${CMAKE_COMMAND} -DINPUT_LIST=${DCP_PAGE_ICON_LIST} -DOUTPUT=${DCP_PAGE_ICON_SOURCE} -DSYMBOL=kPageIconFiles
            -P ${CMAKE_CURRENT_SOURCE_DIR}/embed_files.cmake
    DEPENDS ${DCP_PAGE_ICON_LIST} ${DCP_PAGE_ICONS} ${CMAKE_CURRENT_SOURCE_DIR}/embed_files.cmake
    COMMENT "Embedding the page icons")
target_sources(dcp_launcher_core PRIVATE ${DCP_PAGE_ICON_SOURCE})

# The Controller prompts patch (prompts/xbox-prompts.dcpx) as a byte array, prompts_patch.h.
set(DCP_PROMPTS_PATCH ${CMAKE_CURRENT_SOURCE_DIR}/prompts/xbox-prompts.dcpx)
set(DCP_PROMPTS_PATCH_SOURCE ${CMAKE_BINARY_DIR}/generated/prompts_patch_data.cpp)
add_custom_command(OUTPUT ${DCP_PROMPTS_PATCH_SOURCE}
    COMMAND ${CMAKE_COMMAND} -DINPUT=${DCP_PROMPTS_PATCH} -DOUTPUT=${DCP_PROMPTS_PATCH_SOURCE} -DSYMBOL=kXboxPromptsPatch
            -P ${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake
    DEPENDS ${DCP_PROMPTS_PATCH} ${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake
    COMMENT "Embedding prompts/xbox-prompts.dcpx")

set(DCP_SPIDER_PATCH ${CMAKE_CURRENT_SOURCE_DIR}/prompts/arachnophobia-spider.dcpx)
set(DCP_SPIDER_PATCH_SOURCE ${CMAKE_BINARY_DIR}/generated/spider_patch_data.cpp)
add_custom_command(OUTPUT ${DCP_SPIDER_PATCH_SOURCE}
    COMMAND ${CMAKE_COMMAND} -DINPUT=${DCP_SPIDER_PATCH} -DOUTPUT=${DCP_SPIDER_PATCH_SOURCE} -DSYMBOL=kSpiderSafeModePatch
            -P ${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake
    DEPENDS ${DCP_SPIDER_PATCH} ${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake
    COMMENT "Embedding prompts/arachnophobia-spider.dcpx")

add_library(dcp_launcher STATIC controller_assignment.cpp home_page.cpp host.cpp incident_page.cpp launcher.cpp leaderboard_page.cpp integrity_badge.cpp my_reports.cpp online_lists.cpp online_page.cpp package_browser.cpp problem_dialog.cpp shift_key.cpp trophy_page.cpp update_config.cpp
    editor_page.cpp editor_inventory.cpp game_install_ui.cpp launcher_input.cpp mobile_dialog.cpp save_page.cpp
    updater/github_release.cpp updater/sha256.cpp updater/third_party/miniz/miniz.c
    updater/update_controller.cpp updater/update_job.cpp updater/update_paths.cpp updater/update_platform.cpp
    updater/update_ui.cpp updater/update_zip.cpp updater/version.cpp
    ${DCP_PROMPTS_PATCH_SOURCE} ${DCP_SPIDER_PATCH_SOURCE})
set_source_files_properties(updater/third_party/miniz/miniz.c PROPERTIES COMPILE_OPTIONS "-w")
target_compile_definitions(dcp_launcher PRIVATE DCP_PORT_VERSION="${PROJECT_VERSION}")
target_include_directories(dcp_launcher PRIVATE ${PROJECT_SOURCE_DIR}/gpu/shim)
target_link_libraries(dcp_launcher PUBLIC dcp_launcher_core trg_launcher dcp_imgui_sdl ${CMAKE_DL_LIBS})

# Windows helper that replaces the launcher after it exits; not part of the Linux package.
if (WIN32)
    add_executable(trg-updater WIN32 updater/helper_main.cpp updater/install_transaction.cpp updater/sha256.cpp
        updater/update_job.cpp updater/update_paths.cpp updater/update_platform.cpp)
    target_include_directories(trg-updater PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(trg-updater PRIVATE shell32)
    target_link_options(trg-updater PRIVATE -static)
    set_target_properties(trg-updater PROPERTIES OUTPUT_NAME "trg-updater" CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF)
    target_compile_options(trg-updater PRIVATE -Wall -Wextra)

    add_executable(dcp-update-restart-marker EXCLUDE_FROM_ALL WIN32 ../tests/update_restart_marker.cpp)
    target_link_libraries(dcp-update-restart-marker PRIVATE shell32)
    target_link_options(dcp-update-restart-marker PRIVATE -static)
    set_target_properties(dcp-update-restart-marker PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF)

    add_executable(dcp-update-helper-tests EXCLUDE_FROM_ALL ../tests/update_helper_tests.cpp)
    target_compile_definitions(dcp-update-helper-tests PRIVATE
        DCP_UPDATER_EXE="$<TARGET_FILE:trg-updater>"
        DCP_MARKER_EXE="$<TARGET_FILE:dcp-update-restart-marker>")
    add_dependencies(dcp-update-helper-tests trg-updater dcp-update-restart-marker)
    set_target_properties(dcp-update-helper-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF)
    target_compile_options(dcp-update-helper-tests PRIVATE -Wall -Wextra)
endif()

set_target_properties(dcp_launcher_core dcp_launcher PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(dcp_launcher_core PRIVATE -Wall -Wextra)
target_compile_options(dcp_launcher PRIVATE -Wall -Wextra)

# Page screenshots from a hidden launcher window (tests/launcher_shots.cpp); not part of the default build.
add_executable(dcp-launcher-shots EXCLUDE_FROM_ALL ../tests/launcher_shots.cpp)
target_link_libraries(dcp-launcher-shots PRIVATE dcp_launcher)
set_target_properties(dcp-launcher-shots PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)

# TRG's launcher on Dear ImGui alone, so that the tests draw real frames with no window or renderer.
set(DCP_LAUNCHER_TEST_IMGUI ${IMGUI_DIR}/imgui.cpp ${IMGUI_DIR}/imgui_draw.cpp ${IMGUI_DIR}/imgui_tables.cpp ${IMGUI_DIR}/imgui_widgets.cpp)
set_source_files_properties(${DCP_LAUNCHER_TEST_IMGUI} PROPERTIES COMPILE_OPTIONS -w)
add_library(trg_launcher_headless STATIC EXCLUDE_FROM_ALL ${TRG_DIR}/src/launcher.cpp ${DCP_LAUNCHER_TEST_IMGUI})
target_include_directories(trg_launcher_headless PUBLIC ${IMGUI_DIR})
target_compile_definitions(trg_launcher_headless PRIVATE _CRT_SECURE_NO_WARNINGS)
target_link_libraries(trg_launcher_headless PUBLIC trg_core)
set_target_properties(trg_launcher_headless PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)

# Focused tests with synthetic data and temporary folders (tools\test.ps1); not part of the default build.
add_executable(dcp-launcher-tests EXCLUDE_FROM_ALL ../tests/launcher_tests.cpp ${DCP_LOG_SOURCES}
    ../gpu/shim/dcp_settings.cpp ../gpu/shim/dcp_png.cpp ${PROJECT_SOURCE_DIR}/src/exit_game_text.c leaderboard_page.cpp integrity_badge.cpp controller_assignment.cpp
    android_driver_page.cpp android_storage_page.cpp ${PROJECT_SOURCE_DIR}/android/native/game_storage.cpp
    mobile_dialog.cpp online_lists.cpp online_page.cpp launcher_input.cpp)
target_compile_definitions(dcp-launcher-tests PRIVATE DCP_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_link_libraries(dcp-launcher-tests PRIVATE dcp_launcher_core dcp_imgui_sdl trg_launcher_headless PNG::PNG)
target_include_directories(dcp-launcher-tests PRIVATE ${PROJECT_SOURCE_DIR}/gpu/shim ${PROJECT_SOURCE_DIR}/android/native)
set_target_properties(dcp-launcher-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(dcp-launcher-tests PRIVATE -Wall -Wextra)

# Launcher startup without Vulkan: renderer fallback, the Vulkan probe and the graphics card list on scripted systems.
# Header-only logic: no SDL, no Vulkan, no window.
add_executable(dcp-launcher-startup-tests EXCLUDE_FROM_ALL ../tests/launcher_startup_tests.cpp)
target_include_directories(dcp-launcher-startup-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/gpu/shim)
set_target_properties(dcp-launcher-startup-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(dcp-launcher-startup-tests PRIVATE -Wall -Wextra)

# Focused tests of the Korean Menu & Subtitles language (tools/test.ps1 and tools/build.sh --korean-localization): the
# USA and European profiles, the corpus, the Hangul atlas and glyph table. The local USA game folder is read only.
add_executable(dcp-korean-localization-tests EXCLUDE_FROM_ALL ../tests/korean_localization_tests.cpp)
target_link_libraries(dcp-korean-localization-tests PRIVATE dcp_launcher_core ZLIB::ZLIB)
target_compile_definitions(dcp-korean-localization-tests PRIVATE DCP_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
set_target_properties(dcp-korean-localization-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(dcp-korean-localization-tests PRIVATE -Wall -Wextra)

# Unsupported-build diagnostics: SELF parsing, signature scan, relations, classification and report, on synthetic images
# (plus the local game fixtures under game\prepared when present).
add_executable(dcp-build-diagnostics-tests EXCLUDE_FROM_ALL ../tests/build_diagnostics_tests.cpp)
target_compile_definitions(dcp-build-diagnostics-tests PRIVATE DCP_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_link_libraries(dcp-build-diagnostics-tests PRIVATE dcp_launcher_core)
set_target_properties(dcp-build-diagnostics-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(dcp-build-diagnostics-tests PRIVATE -Wall -Wextra)

# Canonical executable identity (DCP-H8N3V6): SELF/ELF equivalence, mutations, security validation, installer, cache, headless CLI.
add_executable(dcp-executable-identity-tests EXCLUDE_FROM_ALL ../tests/executable_identity_tests.cpp)
target_compile_definitions(dcp-executable-identity-tests PRIVATE DCP_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_link_libraries(dcp-executable-identity-tests PRIVATE dcp_launcher_core)
set_target_properties(dcp-executable-identity-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(dcp-executable-identity-tests PRIVATE -Wall -Wextra)

# Focused updater tests: versions, release JSON, SHA-256, ZIP safety, staging, jobs and rollback; no network.
add_executable(dcp-update-tests EXCLUDE_FROM_ALL ../tests/update_tests.cpp
    updater/github_release.cpp updater/install_transaction.cpp updater/json.cpp updater/sha256.cpp
    updater/update_job.cpp updater/update_paths.cpp updater/update_platform.cpp updater/update_zip.cpp
    updater/version.cpp updater/third_party/miniz/miniz.c)
target_include_directories(dcp-update-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(dcp-update-tests PRIVATE DCP_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
    DCP_UPDATER_SRC_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
if (WIN32)
    target_link_libraries(dcp-update-tests PRIVATE shell32)
endif()
set_target_properties(dcp-update-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(dcp-update-tests PRIVATE -Wall -Wextra)

# Update failures against a scripted loopback HTTP server: 504, dropped connections, stalls, redirects and retries.
add_executable(dcp-update-network-tests EXCLUDE_FROM_ALL ../tests/update_network_tests.cpp
    updater/github_release.cpp updater/install_transaction.cpp updater/json.cpp updater/sha256.cpp
    updater/update_controller.cpp updater/update_job.cpp updater/update_paths.cpp updater/update_platform.cpp
    updater/update_zip.cpp updater/version.cpp updater/third_party/miniz/miniz.c)
target_include_directories(dcp-update-network-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(dcp-update-network-tests PRIVATE trg_core)
if (WIN32)
    target_link_libraries(dcp-update-network-tests PRIVATE shell32 ws2_32)
endif()
set_target_properties(dcp-update-network-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(dcp-update-network-tests PRIVATE -Wall -Wextra)

# Focused tests of the Bug Report page's logic, on synthetic logs in temporary folders: no window, no network.
add_executable(dcp-incident-tests EXCLUDE_FROM_ALL ../tests/incident_tests.cpp)
target_compile_definitions(dcp-incident-tests PRIVATE DCP_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_include_directories(dcp-incident-tests PRIVATE ../gpu/shim ../gpu/shadps4)
target_link_libraries(dcp-incident-tests PRIVATE dcp_launcher_core)
set_target_properties(dcp-incident-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(dcp-incident-tests PRIVATE -Wall -Wextra)

# The launcher's crash dump upload against a loopback development lobby (tools/test.ps1 starts one): no window.
add_executable(dcp-incident-upload-tests EXCLUDE_FROM_ALL ../tests/incident_upload_tests.cpp)
target_link_libraries(dcp-incident-upload-tests PRIVATE dcp_launcher_core)
set_target_properties(dcp-incident-upload-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(dcp-incident-upload-tests PRIVATE -Wall -Wextra)

# Focused tests of the local trophies (tools/test.ps1); not part of the default build.
add_executable(dcp-trophy-tests EXCLUDE_FROM_ALL ../tests/trophy_tests.cpp ${DCP_LOG_SOURCES} ../gpu/shim/dcp_png.cpp)
target_link_libraries(dcp-trophy-tests PRIVATE dcp_launcher_core PNG::PNG)
target_include_directories(dcp-trophy-tests PRIVATE ${PROJECT_SOURCE_DIR}/gpu/shim)
target_compile_definitions(dcp-trophy-tests PRIVATE DCP_TROPHY_SOURCE_DIR="${PROJECT_SOURCE_DIR}/src/trophies")
set_target_properties(dcp-trophy-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(dcp-trophy-tests PRIVATE -Wall -Wextra)

# Trophy notifications: queue, timing, layout, drawing and the chime, headless (tools/test.ps1); not part of the default build.
add_executable(dcp-trophy-notice-tests EXCLUDE_FROM_ALL ../tests/trophy_notice_tests.cpp)
target_link_libraries(dcp-trophy-notice-tests PRIVATE trg_launcher_headless SDL3::SDL3)
target_include_directories(dcp-trophy-notice-tests PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_compile_definitions(dcp-trophy-notice-tests PRIVATE DCP_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
set_target_properties(dcp-trophy-notice-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(dcp-trophy-notice-tests PRIVATE -Wall -Wextra)

# The Leaderboards page's data: boards, filters, requests, answers, local records and the answer cache; no window, no network.
add_executable(dcp-leaderboard-tests EXCLUDE_FROM_ALL ../tests/leaderboard_tests.cpp)
target_link_libraries(dcp-leaderboard-tests PRIVATE dcp_launcher_core)
target_compile_definitions(dcp-leaderboard-tests PRIVATE DCP_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
set_target_properties(dcp-leaderboard-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(dcp-leaderboard-tests PRIVATE -Wall -Wextra)

# Focused tests of the Editor's SAVE0.DAT parsing, CRC32, validation, writing, backups and appearance sidecar; no window,
# no game, and real saves are copied to a temporary folder before being read.
add_executable(dcp-save-editor-tests EXCLUDE_FROM_ALL ../tests/save_editor_tests.cpp)
target_link_libraries(dcp-save-editor-tests PRIVATE dcp_launcher_core)
target_compile_definitions(dcp-save-editor-tests PRIVATE DCP_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
set_target_properties(dcp-save-editor-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(dcp-save-editor-tests PRIVATE -Wall -Wextra)

# Focused tests of the Save page: overview, DATA slots, backups, export, import, restore and the Editor invalidation
# contract on synthetic saves in a temporary folder; no window, no game.
add_executable(dcp-save-page-tests EXCLUDE_FROM_ALL ../tests/save_page_tests.cpp)
target_link_libraries(dcp-save-page-tests PRIVATE dcp_launcher_core)
target_compile_definitions(dcp-save-page-tests PRIVATE DCP_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
set_target_properties(dcp-save-page-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(dcp-save-page-tests PRIVATE -Wall -Wextra)

# Focused tests of the Inventory Editor: item records, catalog, edits, safety and the editor page's structure on
# synthetic saves; no window, no game.
add_executable(dcp-inventory-editor-tests EXCLUDE_FROM_ALL ../tests/inventory_editor_tests.cpp)
target_link_libraries(dcp-inventory-editor-tests PRIVATE dcp_launcher_core)
target_compile_definitions(dcp-inventory-editor-tests PRIVATE DCP_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
set_target_properties(dcp-inventory-editor-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(dcp-inventory-editor-tests PRIVATE -Wall -Wextra)

# Focused tests of the shared test progress reporter (tests/test_progress.h); header only, injected clock, no game.
add_executable(dcp-test-progress-tests EXCLUDE_FROM_ALL ../tests/test_progress_tests.cpp)
target_compile_definitions(dcp-test-progress-tests PRIVATE DCP_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
set_target_properties(dcp-test-progress-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(dcp-test-progress-tests PRIVATE -Wall -Wextra)
target_link_libraries(dcp-test-progress-tests PRIVATE Threads::Threads)

# Online custom looks: the recipe codec, the room session, the remote textures and the seat-aware hooks; the real-archive
# parity check runs when game/prepared/v1.03 is present. Not part of the default build.
add_executable(dcp-appearance-online-tests EXCLUDE_FROM_ALL ../tests/appearance_online_tests.cpp
    ${PROJECT_SOURCE_DIR}/src/appearance_session.cpp)
target_link_libraries(dcp-appearance-online-tests PRIVATE dcp_launcher_core)
target_compile_definitions(dcp-appearance-online-tests PRIVATE DCP_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
set_target_properties(dcp-appearance-online-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(dcp-appearance-online-tests PRIVATE -Wall -Wextra)

# Character Integrity: online_integrity.dat, the Editor classification and the character_overrides.dat backfill.
add_executable(dcp-character-integrity-tests EXCLUDE_FROM_ALL ../tests/character_integrity_tests.cpp ../tests/cxx_exception_capture.cpp
    ../src/boss_battle_telemetry.c ../src/boss_battle_telemetry_sender.cpp)
target_link_libraries(dcp-character-integrity-tests PRIVATE dcp_launcher_core)
set_target_properties(dcp-character-integrity-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(dcp-character-integrity-tests PRIVATE -Wall -Wextra)

# F3K8S: persistent per-character stat overrides, native fallback per field, and real build hooks.
add_executable(dcp-character-override-tests EXCLUDE_FROM_ALL ../tests/character_override_tests.cpp)
target_link_libraries(dcp-character-override-tests PRIVATE dcp_launcher_core)
target_compile_definitions(dcp-character-override-tests PRIVATE DCP_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
set_target_properties(dcp-character-override-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(dcp-character-override-tests PRIVATE -Wall -Wextra)

# Game installation tests: update layers, complete packages, interrupted recovery, version switching, update removal.
add_executable(dcp-game-install-tests EXCLUDE_FROM_ALL ../tests/game_install_tests.cpp
    game_install_ui.cpp mobile_dialog.cpp updater/update_paths.cpp)
target_link_libraries(dcp-game-install-tests PRIVATE dcp_launcher_core trg_launcher_headless)
target_compile_definitions(dcp-game-install-tests PRIVATE DCP_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
set_target_properties(dcp-game-install-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(dcp-game-install-tests PRIVATE -Wall -Wextra)

# The Android game installation (android/native/install_session.cpp) over the desktop installer: stages, metadata of
# every build, invalid packages, descriptors and 64-bit sizes, cancellation and failures that keep the installed game.
set(DCP_ANDROID_INSTALL_TEST_SOURCES ../tests/android_install_tests.cpp ../tests/android_storage_tests.cpp
    ${PROJECT_SOURCE_DIR}/android/native/game_storage.cpp
    ${PROJECT_SOURCE_DIR}/android/native/install_benchmark.cpp
    ${PROJECT_SOURCE_DIR}/android/native/install_session.cpp updater/update_paths.cpp)
if (NOT WIN32)
    list(APPEND DCP_ANDROID_INSTALL_TEST_SOURCES ${PROJECT_SOURCE_DIR}/android/native/game_import.cpp
        ${PROJECT_SOURCE_DIR}/src/boot_tables.c)
endif()
add_executable(dcp-android-install-tests EXCLUDE_FROM_ALL ${DCP_ANDROID_INSTALL_TEST_SOURCES})
target_include_directories(dcp-android-install-tests PRIVATE ${PROJECT_SOURCE_DIR}/android/native)
target_link_libraries(dcp-android-install-tests PRIVATE dcp_launcher_core)
target_compile_definitions(dcp-android-install-tests PRIVATE DCP_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
set_target_properties(dcp-android-install-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(dcp-android-install-tests PRIVATE -Wall -Wextra)

# Package unpacking (pkg_extract.cpp, pkg_xts.h) over a synthetic fake package: AES-XTS against the earlier algorithm,
# byte-identical output in the pipelined and sequential forms, cancellation, failures, statistics and timings.
add_executable(dcp-pkg-extract-tests EXCLUDE_FROM_ALL ../tests/pkg_extract_tests.cpp
    ${PROJECT_SOURCE_DIR}/android/native/game_storage.cpp ${PROJECT_SOURCE_DIR}/android/native/install_benchmark.cpp
    ${PROJECT_SOURCE_DIR}/android/native/install_session.cpp)
target_include_directories(dcp-pkg-extract-tests PRIVATE ${PROJECT_SOURCE_DIR}/android/native)
target_link_libraries(dcp-pkg-extract-tests PRIVATE dcp_launcher_core)
set_target_properties(dcp-pkg-extract-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(dcp-pkg-extract-tests PRIVATE -Wall -Wextra)
