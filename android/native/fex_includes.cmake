function(dcp_fex_system_includes target fex_src fex_bin)
    target_include_directories(${target} SYSTEM PRIVATE
        ${fex_bin} ${fex_src} ${fex_src}/Source ${fex_bin}/Source ${fex_bin}/generated
        ${fex_src}/Source/Tools/CommonTools ${fex_bin}/FEXCore/Source ${fex_src}/FEXCore/include ${fex_bin}/include
        ${fex_src}/External/unordered_dense/include ${fex_src}/External/fmt/include ${fex_src}/External/xxhash
        ${fex_src}/FEXHeaderUtils ${fex_src}/CodeEmitter ${fex_src}/External/range-v3/include
        ${fex_src}/External/tiny-json)
endfunction()
