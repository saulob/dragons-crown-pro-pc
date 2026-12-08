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
set(platform gpu_features_android.c gpu_png_android.cpp gpu_sdl_android.cpp gpu_window_android.cpp
    ${root}/src/character_highlight.cpp ${root}/src/comms_text.c ${root}/src/cyrillic_glyphs.c
    ${root}/src/latin_glyphs.c ${root}/src/dcp_keys.c ${root}/src/dcp_mouse.c ${root}/src/dcp_pointer_motion.c)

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
target_link_libraries(dcp_android PRIVATE dcpgpu_android jnigraphics)
message(STATUS "Android video core: dcpgpu_android linked into libdcp_android.so")
