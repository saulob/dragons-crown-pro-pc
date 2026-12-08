# Shared by the desktop video core and android/native/gpu.cmake. Needs GLSLANG_COMPILER; defines SHADER_INCLUDE
# and the host_shaders target.
# Host shaders -> headers (shadPS4's host_shaders scheme).
set(SHADER_SRC ${CMAKE_CURRENT_LIST_DIR}/shadps4/video_core/host_shaders)
set(SHADER_INCLUDE ${CMAKE_CURRENT_BINARY_DIR}/include)
set(SHADER_DIR ${SHADER_INCLUDE}/video_core/host_shaders)
set(SHADER_HEADERS "")
file(GLOB SHADER_INCLUDES CONFIGURE_DEPENDS ${SHADER_SRC}/*.glsl ${SHADER_SRC}/fsr/*.h ${SHADER_SRC}/smaa/*.hlsl)
function(add_host_shader FILENAME SHADER_NAME)
    set(OUT ${SHADER_DIR}/${SHADER_NAME}.h)
    set(OUT_COMPAT ${SHADER_DIR}/${SHADER_NAME}_compat.h)
    string(TOUPPER ${SHADER_NAME} SYMBOL)
    set(DEFINES ${ARGN})
    list(TRANSFORM DEFINES PREPEND "-D")
    # Each header also holds <SYMBOL>_COMPAT, the Vulkan 1.1 (SPIR-V 1.3) build the compatibility profiles load.
    add_custom_command(OUTPUT ${OUT} ${OUT_COMPAT}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${SHADER_DIR}
        COMMAND ${GLSLANG_COMPILER} --target-env vulkan1.1 -o ${OUT_COMPAT} --vn ${SYMBOL}_COMPAT ${DEFINES} ${SHADER_SRC}/${FILENAME}
        COMMAND ${CMAKE_COMMAND} "-DHEADER_FILE=${OUT_COMPAT}" -P ${SHADER_SRC}/AddShaderHeaderInclude.cmake
        COMMAND ${GLSLANG_COMPILER} --target-env vulkan1.3 -o ${OUT} --vn ${SYMBOL} ${DEFINES} ${SHADER_SRC}/${FILENAME}
        COMMAND ${CMAKE_COMMAND} "-DHEADER_FILE=${OUT}" "-DCOMPAT_HEADER=${SHADER_NAME}_compat.h" -P ${SHADER_SRC}/AddShaderHeaderInclude.cmake
        DEPENDS ${SHADER_SRC}/${FILENAME} ${SHADER_INCLUDES} ${SHADER_SRC}/AddShaderHeaderInclude.cmake VERBATIM)
    set(SHADER_HEADERS ${SHADER_HEADERS} ${OUT} ${OUT_COMPAT} PARENT_SCOPE)
endfunction()
add_host_shader(color_to_ms_depth.frag color_to_ms_depth_frag)
add_host_shader(ms_image_blit.frag ms_image_blit_frag)
add_host_shader(ms_image_blit.frag ms_image_blit_msaa_frag SRC_MSAA=1)
add_host_shader(fault_buffer_process.comp fault_buffer_process_comp)
add_host_shader(fs_tri.vert fs_tri_vert)
add_host_shader(character_highlight_outline.frag character_highlight_outline_frag)
add_host_shader(fsr.comp fsr_easu_comp SAMPLE_EASU=1)
add_host_shader(fsr.comp fsr_rcas_comp SAMPLE_RCAS=1)
add_host_shader(post_process.frag post_process_frag)
add_host_shader(smaa.vert smaa_edges_vert SMAA_PASS=0)
add_host_shader(smaa.frag smaa_edges_frag SMAA_PASS=0)
add_host_shader(smaa.vert smaa_weights_vert SMAA_PASS=1)
add_host_shader(smaa.frag smaa_weights_frag SMAA_PASS=1)
add_host_shader(smaa.vert smaa_blend_vert SMAA_PASS=2)
add_host_shader(smaa.frag smaa_blend_frag SMAA_PASS=2)
add_host_shader(buffer_multi_copy.comp buffer_multi_copy_comp)
add_host_shader(depth_resample.frag depth_resample_frag)
add_host_shader(depth_resample.frag depth_stencil_resample_frag HAS_STENCIL=1)
add_host_shader(depth_resample.frag depth_stencil_bits_frag STENCIL_BITS=1)
foreach(BPP IN ITEMS 8 16 32 64 96 128)
    add_host_shader(tiling.comp tiling_micro_${BPP}_comp BITS_PER_PIXEL=${BPP} IS_MACRO_TILED=0)
    add_host_shader(tiling.comp tiling_macro_${BPP}_comp BITS_PER_PIXEL=${BPP} IS_MACRO_TILED=1)
endforeach()
add_custom_target(host_shaders DEPENDS ${SHADER_HEADERS})
