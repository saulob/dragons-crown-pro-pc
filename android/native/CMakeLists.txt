# libdcp_android.so: the native side of the experimental Android package (android/app). Entered from the top-level
# CMakeLists.txt when Gradle configures it with the NDK toolchain; the desktop targets are not part of it.
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(DCP_FEX_SOURCE_DIR "" CACHE PATH "FEX source tree at the pinned commit with android/fex/patches applied")
set(DCP_FEX_BUILD_DIR "" CACHE PATH "FEXCore build directory (tools/build-android.ps1 -Fex)")
set(DCP_FEX_COMMIT "" CACHE STRING "The FEX commit the build directory was made from")
set(DCP_FEX_FINGERPRINT "" CACHE STRING "Toolchain and patch fingerprint of the FEXCore build directory (tools/build-android.ps1 -Fex)")

set(root ${CMAKE_SOURCE_DIR})
add_library(dcp_android SHARED
    dcp_adpf_android.cpp
    dcp_android_log.c
    device_probe.c
    game_import.cpp
    game_storage.cpp
    jni_bridge.cpp
    vulkan_driver.cpp
    vulkan_loader.cpp
    vulkan_probe.cpp
    vulkan_smoke.cpp
    game_boot.c
    game_loader_check.c
    game_surface.cpp
    screen_aspect.c
    install_benchmark.cpp
    install_session.cpp
    runtime_android.c
    runtime_pad_android.c
    aaudio_sink.c
    game_patches_android.c
    ${root}/src/dcp_pad_owner.c
    ${root}/src/dcp_touchscreen.c
    ${root}/src/boot_tables.c
    ${root}/src/guest_selftest.c
    ${root}/src/startup_phase.c
    ${root}/src/runtime.c
    ${root}/src/runtime_audio.c
    ${root}/src/runtime_content.c
    ${root}/src/runtime_dcp.c
    ${root}/src/runtime_equeue.c
    ${root}/src/runtime_eventflag.c
    ${root}/src/runtime_fiber.c
    ${root}/src/runtime_file.c
    ${root}/src/runtime_font.c
    ${root}/src/runtime_imports.c
    ${root}/src/runtime_kernel.c
    ${root}/src/runtime_memory.c
    ${root}/src/runtime_memory_selftest.c
    ${root}/src/runtime_mutex.c
    ${root}/src/runtime_rtc.c
    ${root}/src/runtime_rwlock.c
    ${root}/src/runtime_savedata.c
    ${root}/src/runtime_sema.c
    ${root}/src/runtime_services.c
    ${root}/src/runtime_thread.c
    ${root}/src/runtime_time.c
    ${root}/src/runtime_videoout.c
    ${root}/src/trophies/trophy_data.cpp
    ${root}/src/trophies/trophy_key.cpp
    ${root}/src/trophies/trophy_pack.cpp
    ${root}/src/trophies/trophy_runtime.cpp
    ${root}/src/trophies/trophy_service.cpp
    ${root}/src/trophies/trophy_store.cpp
    ${root}/src/trophies/trophy_view.cpp
    ${root}/src/trophies/trp_archive.cpp
    ${root}/src/net/crypto.cpp
    ${root}/src/net/online_version.cpp
    ${root}/launcher/game_profile.cpp
    ${root}/launcher/localization/ui_text.cpp
    ${root}/launcher/localization/pt_br_ui_text.cpp
    # The desktop installer and what it links: package reading, preparation, boot image, readiness check.
    ${root}/launcher/atlas_signatures.cpp
    ${root}/launcher/boot_image.cpp
    ${root}/launcher/build_diagnostics.cpp
    ${root}/launcher/build_scan.cpp
    ${root}/launcher/build_scan_sites.cpp
    ${root}/launcher/cpk_patch.cpp
    ${root}/launcher/crypto_openssl.cpp
    ${root}/launcher/executable_identity.cpp
    ${root}/launcher/feature_sites.cpp
    ${root}/launcher/game_files.cpp
    ${root}/launcher/game_install.cpp
    ${root}/launcher/install_lock.cpp
    ${root}/launcher/pkg_extract.cpp
    ${root}/launcher/resolution.c
    ${root}/launcher/resolution_probe.c
    ${root}/launcher/text_languages.cpp
    # The desktop loader's patches and hooks (game_patches_android.c).
    ${root}/src/ai_cooking.c
    ${root}/src/ai_cooking_hooks.c
    ${root}/src/ai_cooking_profiles.c
    ${root}/src/ai_cooking_recipes.c
    ${root}/src/cooking_timer.c
    ${root}/src/boss_battle.c
    ${root}/src/boss_battle_campaign.c
    ${root}/src/boss_battle_hook.c
    ${root}/src/boss_battle_online.c
    ${root}/src/boss_battle_record.cpp
    ${root}/src/boss_battle_telemetry.c
    ${root}/src/boss_battle_text.c
    ${root}/src/cheat_hooks.cpp
    ${root}/src/cyrillic_glyphs.c
    ${root}/src/endgame_unlocks.c
    ${root}/src/exit_game_hook.c
    ${root}/src/exit_game_text.c
    ${root}/src/gallery_unlock.c
    ${root}/src/guest_hook.c
    ${root}/src/hydeland_town.c
    ${root}/src/inn_layout.c
    ${root}/src/item_attack_cap.c
    ${root}/src/kraken_fix.c
    ${root}/src/latin_glyphs.c
    ${root}/src/menu_buttons.c
    ${root}/src/native_frames.c
    ${root}/src/network_access.c
    ${root}/src/network_hint.c
    ${root}/src/online_prompt.c
    ${root}/src/runtime_cheats.cpp
    ${root}/src/skip_intro.c
    ${root}/src/skip_offers.c
    ${root}/src/startup_save_hook.c
    ${root}/src/title_layout.c
    ${root}/src/touch_absolute.c)
# Online play, Combat Statistics, the statistics services and the appearance store: the desktop dcp_net, runtime_online and
# the launcher models they read. Game services, built with the video core only (gpu.cmake): the package without it
# cannot start a game.
set(dcp_android_game_services
    ${root}/src/net/addr.cpp
    ${root}/src/net/connection_test.cpp
    ${root}/src/net/identity.cpp
    ${root}/src/net/json.cpp
    ${root}/src/net/lobby_link.cpp
    ${root}/src/net/online_config.cpp
    ${root}/src/net/peer_socket.cpp
    ${root}/src/net/relay_ends.cpp
    ${root}/src/net/relay_frame.cpp
    ${root}/src/net/session_watch.cpp
    ${root}/src/net/stun.cpp
    ${root}/src/net/upnp.cpp
    ${root}/src/net/websocket.cpp
    ${root}/src/net/websocket_posix.cpp
    ${root}/src/runtime_online.cpp
    ${root}/src/runtime_matching2.cpp
    ${root}/src/runtime_rudp.cpp
    ${root}/src/runtime_integrity.c
    ${root}/src/comms_bridge.cpp
    ${root}/src/comms_session.cpp
    ${root}/src/early_story_online.c
    ${root}/src/early_story_session.c
    ${root}/src/boss_battle_telemetry_sender.cpp
    ${root}/src/boss_battle_telemetry_service.cpp
    ${root}/src/combat_hooks.cpp
    ${root}/src/party_hook.cpp
    ${root}/src/party_pass_guard.c
    ${root}/src/system_type_hook.c
    ${root}/src/appearance_hooks.c
    ${root}/src/appearance_net.cpp
    ${root}/src/appearance_session.cpp
    ${root}/src/combat_remote.c
    ${root}/src/hp_override_hooks.c
    ${root}/src/hangul_glyphs.c
    ${root}/src/voice_hooks.c
    # The desktop launcher's settings, save, character and statistics models (dcp_launcher_core) the services read.
    ${root}/launcher/appearance_custom.cpp
    ${root}/launcher/character_integrity.cpp
    ${root}/launcher/character_sync.cpp
    ${root}/launcher/combat_records.cpp
    ${root}/launcher/controller_prompts.cpp
    ${root}/launcher/fighter_bare_head.cpp
    ${root}/launcher/fighter_horns.cpp
    ${root}/launcher/game_mbs.cpp
    ${root}/launcher/game_process.cpp
    ${root}/launcher/game_texture.cpp
    ${root}/launcher/hp_override.cpp
    ${root}/launcher/online_settings.cpp
    ${root}/launcher/online_view.cpp
    ${root}/launcher/save_backup.cpp
    ${root}/launcher/save_data.cpp
    ${root}/launcher/save_discovery.cpp
    ${root}/launcher/settings.cpp
    ${root}/launcher/voice_language_resources.cpp
    ${root}/third_party/trg-launcher/src/platform.cpp
    ${root}/third_party/trg-launcher/src/settings.cpp)
set_property(SOURCE ${root}/src/net/online_version.cpp APPEND PROPERTY COMPILE_DEFINITIONS
    DCP_PORT_VERSION="${PROJECT_VERSION}")
# Third-party: the desktop builds it as C++17 (trg_core); C++20 makes path::u8string() a std::u8string.
set_property(SOURCE ${root}/third_party/trg-launcher/src/platform.cpp ${root}/third_party/trg-launcher/src/settings.cpp
    APPEND PROPERTY COMPILE_OPTIONS -std=c++17)
# Android has no xdg-open: launcher_host_android.cpp defines trg::OpenUrl for the activity, so this file's copy is renamed.
set_property(SOURCE ${root}/third_party/trg-launcher/src/platform.cpp APPEND PROPERTY COMPILE_DEFINITIONS
    OpenUrl=OpenUrlWithXdgOpen)
target_include_directories(dcp_android PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${root}/src ${root}/launcher ${root}/gpu/shim
    ${root}/gpu ${root}/third_party/trg-launcher/include)
target_compile_definitions(dcp_android PRIVATE DCP_NO_SDL=1 DCP_AUDIO_AAUDIO=1)
target_compile_options(dcp_android PRIVATE -Wall -Wextra "$<$<COMPILE_LANGUAGE:C,CXX>:-ffile-prefix-map=${root}/=>")
# The Gradle Debug build compiles at -O0, which made package extraction crawl (the AES-XTS, inflate and hashing loops).
# Only the installer closure is optimized; the runtime, loader and Vulkan code keep their debug codegen and diagnostics.
set(DCP_ANDROID_INSTALLER_OPT "-O2" CACHE STRING "Optimization flag of the installer sources (empty keeps the build type's)")
set(installer_sources
    android/native/game_import.cpp android/native/game_storage.cpp android/native/install_benchmark.cpp
    android/native/install_session.cpp src/net/crypto.cpp
    launcher/atlas_signatures.cpp launcher/boot_image.cpp launcher/build_diagnostics.cpp launcher/build_scan.cpp
    launcher/build_scan_sites.cpp launcher/cpk_patch.cpp launcher/crypto_openssl.cpp launcher/executable_identity.cpp
    launcher/feature_sites.cpp launcher/game_files.cpp launcher/game_install.cpp launcher/game_profile.cpp
    launcher/install_lock.cpp launcher/pkg_extract.cpp launcher/resolution.c launcher/resolution_probe.c
    launcher/text_languages.cpp)
if (DCP_ANDROID_INSTALLER_OPT)
    foreach (source IN LISTS installer_sources)
        set_property(SOURCE ${root}/${source} APPEND PROPERTY COMPILE_OPTIONS ${DCP_ANDROID_INSTALLER_OPT})
    endforeach()
endif()
target_compile_definitions(dcp_android PRIVATE DCP_ANDROID_INSTALLER_OPT="${DCP_ANDROID_INSTALLER_OPT}")
# dcp_build_fingerprint.h, rewritten by tools/build-android.ps1 before each build. A fixed path rather than a Gradle
# argument: a changing argument would give AGP a new native build folder and a full rebuild every time.
set_property(SOURCE jni_bridge.cpp APPEND PROPERTY INCLUDE_DIRECTORIES ${root}/build/android/generated/${ANDROID_ABI})
message(STATUS "Android installer sources: '${DCP_ANDROID_INSTALLER_OPT}' (build type ${CMAKE_BUILD_TYPE})")
# libSceFont: the pinned FreeType of android/deps.txt and the same built-in fonts as the desktop loader.
if (NOT EXISTS "${root}/third_party/freetype/CMakeLists.txt")
    message(FATAL_ERROR "third_party/freetype is missing; tools/build-android.ps1 fetches it (android/deps.txt)")
endif()
foreach (option FT_DISABLE_ZLIB FT_DISABLE_BZIP2 FT_DISABLE_PNG FT_DISABLE_HARFBUZZ FT_DISABLE_BROTLI)
    set(${option} ON CACHE BOOL "" FORCE)
endforeach()
set(BUILD_SHARED_LIBS OFF)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
add_subdirectory(${root}/third_party/freetype ${CMAKE_CURRENT_BINARY_DIR}/freetype EXCLUDE_FROM_ALL)
unset(CMAKE_POLICY_VERSION_MINIMUM)
target_compile_options(freetype PRIVATE -O2)
set(noto ${root}/third_party/fonts)
set_source_files_properties(${root}/src/runtime_font.c PROPERTIES
    COMPILE_DEFINITIONS "DCP_NOTO_SANS_PATH=\"${noto}/NotoSans-Regular.ttf\";DCP_NOTO_SANS_TC_PATH=\"${noto}/NotoSansTC-Regular.otf\";DCP_NOTO_SANS_KR_PATH=\"${noto}/NotoSansKR-Regular.otf\""
    OBJECT_DEPENDS "${noto}/NotoSans-Regular.ttf;${noto}/NotoSansTC-Regular.otf;${noto}/NotoSansKR-Regular.otf")
# launcher/crypto.h through crypto_openssl.cpp and the online TLS client, as on Linux: OpenSSL's static libcrypto and
# libssl for this ABI. Linked privately (--exclude-libs) so they never resolve against the platform's copies, which are
# not part of the NDK API.
set(DCP_OPENSSL_DIR "" CACHE PATH "OpenSSL tree with libcrypto.a and libssl.a for this ABI (tools/build-android.ps1)")
foreach (required libcrypto.a libssl.a include/openssl/opensslv.h include/openssl/ssl.h)
    if (NOT EXISTS "${DCP_OPENSSL_DIR}/${required}")
        message(FATAL_ERROR "no OpenSSL ${required} for ${ANDROID_ABI} in '${DCP_OPENSSL_DIR}'; tools/build-android.ps1 builds it")
    endif()
endforeach()
add_library(dcp_openssl_crypto STATIC IMPORTED)
set_target_properties(dcp_openssl_crypto PROPERTIES IMPORTED_LOCATION "${DCP_OPENSSL_DIR}/libcrypto.a"
    INTERFACE_INCLUDE_DIRECTORIES "${DCP_OPENSSL_DIR}/include")
add_library(dcp_openssl_ssl STATIC IMPORTED)
set_target_properties(dcp_openssl_ssl PROPERTIES IMPORTED_LOCATION "${DCP_OPENSSL_DIR}/libssl.a"
    INTERFACE_INCLUDE_DIRECTORIES "${DCP_OPENSSL_DIR}/include" INTERFACE_LINK_LIBRARIES dcp_openssl_crypto)
# 16 KiB ELF segment alignment: required for Android 15+ devices with 16 KiB pages (the NDK defaults to it since r28).
target_link_options(dcp_android PRIVATE -Wl,-z,max-page-size=16384 -Wl,--no-undefined -Wl,--exclude-libs,ALL)
target_link_libraries(dcp_android PRIVATE dcp_openssl_ssl dcp_openssl_crypto aaudio android log dl m z freetype)

if (ANDROID_ABI STREQUAL "arm64-v8a" AND DCP_FEX_BUILD_DIR)
    if (NOT EXISTS "${DCP_FEX_SOURCE_DIR}/FEXCore/include/FEXCore/Core/Context.h")
        message(FATAL_ERROR "DCP_FEX_SOURCE_DIR does not hold a FEX source tree: ${DCP_FEX_SOURCE_DIR}")
    endif()
    set(fex_libs
        FEXCore/Source/libFEXCore.a
        Source/Common/libCommon.a
        Source/Tools/CommonTools/libCommonTools.a
        FEXCore/Source/libJemallocLibs.a
        Source/Common/cpp-optparse/libcpp-optparse.a
        External/tiny-json/libtiny-json.a
        FEXCore/Source/libFEXCore_Base.a
        External/fmt/libfmt.a
        External/xxhash/cmake_unofficial/libxxhash.a
        External/cephes/libcephes_128bit.a
        External/SoftFloat-3e/libsoftfloat_3e.a
        External/rpmalloc/librpmalloc.a)
    if (DCP_FEX_FINGERPRINT)
        set(fex_fingerprint_file "${DCP_FEX_BUILD_DIR}/dcp-fex-build.txt")
        if (NOT EXISTS "${fex_fingerprint_file}")
            message(FATAL_ERROR "${DCP_FEX_BUILD_DIR} has no dcp-fex-build.txt; run tools/build-android.ps1 -Fex")
        endif()
        file(STRINGS "${fex_fingerprint_file}" fex_fingerprint_line REGEX "^fingerprint=")
        if (NOT fex_fingerprint_line STREQUAL "fingerprint=${DCP_FEX_FINGERPRINT}")
            message(FATAL_ERROR "FEXCore build directory was made with another toolchain, flags or patches (${fex_fingerprint_line}, expected fingerprint=${DCP_FEX_FINGERPRINT}); run tools/build-android.ps1 -Fex")
        endif()
    endif()
    set(fex_paths "")
    foreach (lib IN LISTS fex_libs)
        if (NOT EXISTS "${DCP_FEX_BUILD_DIR}/${lib}")
            message(FATAL_ERROR "FEXCore build incomplete, missing ${lib}; run tools/build-android.ps1 -Fex")
        endif()
        list(APPEND fex_paths "${DCP_FEX_BUILD_DIR}/${lib}")
    endforeach()
    target_sources(dcp_android PRIVATE ${root}/src/guest_cpu_fex.cpp)
    set(fex_src ${DCP_FEX_SOURCE_DIR})
    set(fex_bin ${DCP_FEX_BUILD_DIR})
    # System headers: FEX's own warnings are not ours to fix, ours stay at -Wall -Wextra.
    include(${CMAKE_CURRENT_SOURCE_DIR}/fex_includes.cmake)
    dcp_fex_system_includes(dcp_android "${fex_src}" "${fex_bin}")
    set_property(SOURCE ${root}/src/guest_cpu_fex.cpp APPEND PROPERTY COMPILE_OPTIONS
        "-ffile-prefix-map=${fex_src}/=fex/" "-ffile-prefix-map=${fex_bin}/=fex-build/")
    set_source_files_properties(${root}/src/guest_cpu_fex.cpp PROPERTIES
        COMPILE_DEFINITIONS "ARCHITECTURE_arm64=1;FEXCORE_HAS_PRESERVE_ALL_ATTR=1;FEXCORE_PRESERVE_ALL_ATTR=__attribute__((preserve_all));FEX_HAS_PRESERVE_ALL_ATTR=1;FEX_PRESERVE_ALL_ATTR=__attribute__((preserve_all));FEX_DISABLE_TELEMETRY=1")
    target_link_libraries(dcp_android PRIVATE -Wl,--start-group ${fex_paths} -Wl,--end-group atomic)
    if (DCP_FEX_COMMIT)
        target_compile_definitions(dcp_android PRIVATE DCP_FEX_COMMIT="${DCP_FEX_COMMIT}")
    endif()
    message(STATUS "Android guest CPU: FEXCore ${DCP_FEX_COMMIT} from ${DCP_FEX_BUILD_DIR}")
elseif (ANDROID_ABI STREQUAL "x86_64")
    # x86-64 development package: guest routines run natively on the host CPU; FEXCore is never linked.
    target_sources(dcp_android PRIVATE ${root}/src/guest_cpu_native.c)
    message(STATUS "Android guest CPU: native (x86_64 development ABI)")
else()
    target_sources(dcp_android PRIVATE ${root}/src/guest_cpu_none.c)
    message(STATUS "Android guest CPU: none (FEXCore not built; tools/build-android.ps1 -Fex)")
endif()

set(DCP_ADRENOTOOLS_SOURCE_DIR "" CACHE PATH "libadrenotools source tree at the pinned commit (tools/build-android.ps1 -Gpu)")
set(DCP_ADRENOTOOLS_BUILD_DIR "" CACHE PATH "libadrenotools build directory (tools/build-android.ps1 -Gpu)")
if (DCP_ADRENOTOOLS_BUILD_DIR AND ANDROID_ABI STREQUAL "arm64-v8a")
    set(adrenotools_libs ${DCP_ADRENOTOOLS_BUILD_DIR}/libadrenotools.a
        ${DCP_ADRENOTOOLS_BUILD_DIR}/lib/linkernsbypass/liblinkernsbypass.a)
    foreach (lib IN LISTS adrenotools_libs)
        if (NOT EXISTS "${lib}")
            message(FATAL_ERROR "libadrenotools build incomplete, missing ${lib}; run tools/build-android.ps1 -Gpu")
        endif()
    endforeach()
    target_include_directories(dcp_android SYSTEM PRIVATE ${DCP_ADRENOTOOLS_SOURCE_DIR}/include
        ${DCP_ADRENOTOOLS_SOURCE_DIR}/src)
    target_compile_definitions(dcp_android PRIVATE DCP_ADRENOTOOLS=1)
    target_link_libraries(dcp_android PRIVATE ${adrenotools_libs})
    message(STATUS "Android Vulkan drivers: system and Turnip through libadrenotools (${DCP_ADRENOTOOLS_BUILD_DIR})")
else()
    message(STATUS "Android Vulkan drivers: system only (no libadrenotools)")
endif()

option(DCP_ANDROID_GPU "Compile the video core (gpu/) for Android" OFF)
if (DCP_ANDROID_GPU)
    include(${CMAKE_CURRENT_SOURCE_DIR}/gpu.cmake)
endif()
