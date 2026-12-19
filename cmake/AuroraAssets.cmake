# ============================================================================
# AuroraAssets.cmake — 资产管理工具与构建下游助手（CHG-171）
# ----------------------------------------------------------------------------
# 目标：
#   aurora_assets  tools/asset/aurora_assets.cpp（scan / pack / embed / verify /
#                  list / extract / watch；默认构建产物，供 CI 与本地门禁调用）。
#
# 助手函数（均需在 AuroraTools 之后 include 本模块）：
#   aurora_add_asset_pack(<target>
#       ROOT <dir>
#       [MANIFEST <name>]       缺省 aurora.assets.json
#       [OUTPUT <file.aupak>]   缺省 ${CMAKE_CURRENT_BINARY_DIR}/<target>.aupak
#       [ARGS <extra...>])      透传给 `aurora_assets pack`
#     生成确定性 AUPK v1 资产包；输出路径通过 PARENT_SCOPE 变量
#     `<target>_OUTPUT` 回传，并创建以 <target> 为名的 ALL 目标。
#
#   aurora_embed_asset_pack(<target>
#       PACK <file.aupak>
#       OUTPUT <header.hpp>
#       SYMBOL <identifier>)
#     把包字节嵌入为生成 C++ 头（命名空间 aurora::asset::generated）；
#     输出路径通过 PARENT_SCOPE 变量 `<target>_OUTPUT` 回传。
# ============================================================================

if (TARGET aurora_assets)
    return()
endif ()

aurora_add_tool(aurora_assets tools/asset/aurora_assets.cpp)
# 工具内部复用 src/aurora/asset/sha256.* 的单一实现（不复制一份散落的哈希代码）。
target_include_directories(aurora_assets PRIVATE "${AURORA_SOURCE_DIR}/src")

function(aurora_add_asset_pack _target)
    cmake_parse_arguments(_arg "EXCLUDE_FROM_ALL" "ROOT;MANIFEST;OUTPUT" "ARGS" ${ARGN})
    if (NOT _arg_ROOT)
        message(FATAL_ERROR "aurora_add_asset_pack(${_target}): ROOT is required")
    endif ()
    if (NOT _arg_MANIFEST)
        set(_arg_MANIFEST "aurora.assets.json")
    endif ()
    if (NOT _arg_OUTPUT)
        set(_arg_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${_target}.aupak")
    endif ()
    set(_root_abs "${_arg_ROOT}")
    if (NOT IS_ABSOLUTE "${_root_abs}")
        set(_root_abs "${CMAKE_CURRENT_SOURCE_DIR}/${_root_abs}")
    endif ()
    set(_output_abs "${_arg_OUTPUT}")
    if (NOT IS_ABSOLUTE "${_output_abs}")
        set(_output_abs "${CMAKE_CURRENT_BINARY_DIR}/${_output_abs}")
    endif ()
    file(GLOB_RECURSE _pack_inputs CONFIGURE_DEPENDS "${_root_abs}/*")
    add_custom_command(
            OUTPUT "${_output_abs}"
            COMMAND "$<TARGET_FILE:aurora_assets>" pack "${_root_abs}"
                    --manifest "${_arg_MANIFEST}" --output "${_output_abs}" ${_arg_ARGS}
            DEPENDS aurora_assets ${_pack_inputs}
            COMMENT "Packing Aurora asset pack ${_target}"
            VERBATIM)
    add_custom_target(${_target} DEPENDS "${_output_abs}")
    if (_arg_EXCLUDE_FROM_ALL)
        set_target_properties(${_target} PROPERTIES EXCLUDE_FROM_ALL TRUE)
    endif ()
    set(${_target}_OUTPUT "${_output_abs}" PARENT_SCOPE)
endfunction()

function(aurora_embed_asset_pack _target)
    cmake_parse_arguments(_arg "EXCLUDE_FROM_ALL" "PACK;OUTPUT;SYMBOL" "" ${ARGN})
    if (NOT _arg_PACK OR NOT _arg_OUTPUT OR NOT _arg_SYMBOL)
        message(FATAL_ERROR "aurora_embed_asset_pack(${_target}): PACK, OUTPUT and SYMBOL are required")
    endif ()
    set(_pack_abs "${_arg_PACK}")
    if (NOT IS_ABSOLUTE "${_pack_abs}")
        set(_pack_abs "${CMAKE_CURRENT_SOURCE_DIR}/${_pack_abs}")
    endif ()
    set(_output_abs "${_arg_OUTPUT}")
    if (NOT IS_ABSOLUTE "${_output_abs}")
        set(_output_abs "${CMAKE_CURRENT_BINARY_DIR}/${_output_abs}")
    endif ()
    add_custom_command(
            OUTPUT "${_output_abs}"
            COMMAND "$<TARGET_FILE:aurora_assets>" embed "${_pack_abs}"
                    --output "${_output_abs}" --symbol "${_arg_SYMBOL}"
            DEPENDS aurora_assets "${_pack_abs}"
            COMMENT "Embedding Aurora asset pack ${_target}"
            VERBATIM)
    add_custom_target(${_target} DEPENDS "${_output_abs}")
    if (_arg_EXCLUDE_FROM_ALL)
        set_target_properties(${_target} PROPERTIES EXCLUDE_FROM_ALL TRUE)
    endif ()
    set(${_target}_OUTPUT "${_output_abs}" PARENT_SCOPE)
endfunction()