# Included before FEX's project() (CMAKE_PROJECT_TOP_LEVEL_INCLUDES) by tools/build-android.ps1. Adding options here
# keeps the NDK toolchain's own flags, which overriding CMAKE_CXX_FLAGS would depend on, and keeps build-host
# paths out of __FILE__ strings and debug info.
foreach(map IN LISTS DCP_FILE_PREFIX_MAPS)
    add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX,ASM>:-ffile-prefix-map=${map}>")
endforeach()
