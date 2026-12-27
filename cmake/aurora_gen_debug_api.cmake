# ============================================================================
# aurora_gen_debug_api.cmake — pure-CMake debug API generator (configure phase)
# ----------------------------------------------------------------------------
# Reads codespec/debug_api.toml (single declaration source) and merges the
# "debug" section of aurora_api.json without compiling or running any generated
# executable. Merge-only: all other sections are preserved verbatim; a corrupt
# existing JSON aborts without writing (no truncation).
#
# Usage (both paths are required):
#   cmake -P cmake/aurora_gen_debug_api.cmake \
#       -DAURORA_DEBUG_API_TOML=<debug_api.toml> \
#       -DAURORA_API_JSON=<aurora_api.json> \
#       [-DAURORA_API_JSON_INPUT=<existing aurora_api.json>] \
#       [-DAURORA_VERSION_STRING=<semver>]
#
# When AURORA_API_JSON_INPUT is given, the existing JSON is read from there and
# the merged result is written to AURORA_API_JSON (staging / copy_if_different
# flow used by the CMake configure step). Otherwise the output path is read and
# rewritten in place. Mirrors tools/gen/gen_debug_api.cpp.
# ============================================================================
cmake_minimum_required(VERSION 3.20)

set(_AURORA_GEN_TAG "gen_debug_api")
include("${CMAKE_CURRENT_LIST_DIR}/aurora_gen_api_json_merge.cmake")

set(_AURORA_SEP "^")
set(_AURORA_FIELD "~")

function(_aurora_parse_kv _line _key_var _val_var)
    string(FIND "${_line}" "=" _eq)
    if(_eq LESS_EQUAL 0)
        set(${_key_var} "" PARENT_SCOPE)
        set(${_val_var} "" PARENT_SCOPE)
        return()
    endif()
    string(SUBSTRING "${_line}" 0 ${_eq} _k)
    math(EXPR _vp "${_eq} + 1")
    string(SUBSTRING "${_line}" ${_vp} -1 _v)
    _aurora_trim("${_k}" _k)
    _aurora_trim("${_v}" _v)
    _aurora_unquote("${_v}" _v)
    set(${_key_var} "${_k}" PARENT_SCOPE)
    set(${_val_var} "${_v}" PARENT_SCOPE)
endfunction()

# ----------------------------------------------------------------------------
# 0. Arguments
# ----------------------------------------------------------------------------
foreach(_arg AURORA_DEBUG_API_TOML AURORA_API_JSON)
    if(NOT DEFINED ${_arg} OR "${${_arg}}" STREQUAL "")
        _aurora_fail("missing required argument -D${_arg}=<path>")
    endif()
endforeach()
if(DEFINED AURORA_API_JSON_INPUT AND NOT "${AURORA_API_JSON_INPUT}" STREQUAL "")
    set(_api_input "${AURORA_API_JSON_INPUT}")
else()
    set(_api_input "${AURORA_API_JSON}")
endif()

# Fallback version mirrors version.h's AURORA_VERSION_STRING when no CMake
# version string is injected (used only if a [[function]] omits `since`).
if(NOT DEFINED AURORA_VERSION_STRING OR "${AURORA_VERSION_STRING}" STREQUAL "")
    set(_version_h "${CMAKE_CURRENT_LIST_DIR}/../include/aurora/core/version.h")
    if(EXISTS "${_version_h}")
        file(READ "${_version_h}" _vh)
        string(REGEX MATCH "#define AURORA_VERSION_MAJOR ([0-9]+)" _m "${_vh}")
        set(_vmaj "${CMAKE_MATCH_1}")
        string(REGEX MATCH "#define AURORA_VERSION_MINOR ([0-9]+)" _m "${_vh}")
        set(_vmin "${CMAKE_MATCH_1}")
        string(REGEX MATCH "#define AURORA_VERSION_PATCH ([0-9]+)" _m "${_vh}")
        set(_vpat "${CMAKE_MATCH_1}")
        string(REGEX MATCH "#define AURORA_HAS_VERSION_SUFFIX ([01])" _m "${_vh}")
        set(_vhas "${CMAKE_MATCH_1}")
        string(REGEX MATCH "#define AURORA_VERSION_SUFFIX_STR \"([^\"]*)\"" _m "${_vh}")
        set(_vsuf "${CMAKE_MATCH_1}")
        if(_vhas STREQUAL "1" AND NOT _vsuf STREQUAL "")
            set(AURORA_VERSION_STRING "${_vmaj}.${_vmin}.${_vpat}-${_vsuf}")
        else()
            set(AURORA_VERSION_STRING "${_vmaj}.${_vmin}.${_vpat}")
        endif()
    else()
        _aurora_fail("cannot read ${_version_h} to derive AURORA_VERSION_STRING")
    endif()
endif()

# ----------------------------------------------------------------------------
# 1. Parse debug_api.toml (line-oriented TOML, same grammar as toml_lines.h)
# ----------------------------------------------------------------------------
if(NOT EXISTS "${AURORA_DEBUG_API_TOML}")
    _aurora_fail("cannot open input file: ${AURORA_DEBUG_API_TOML}")
endif()
file(READ "${AURORA_DEBUG_API_TOML}" _toml_rest)
string(REPLACE "\r\n" "\n" _toml_rest "${_toml_rest}")

set(_entries_text "")
set(_cur "")
set(_cur_active FALSE)
set(_entry_count 0)
while(TRUE)
    string(FIND "${_toml_rest}" "\n" _nl)
    if(_nl EQUAL -1)
        set(_raw_line "${_toml_rest}")
        set(_toml_rest "")
    else()
        string(SUBSTRING "${_toml_rest}" 0 ${_nl} _raw_line)
        math(EXPR _next "${_nl} + 1")
        string(SUBSTRING "${_toml_rest}" ${_next} -1 _toml_rest)
    endif()

    _aurora_trim("${_raw_line}" _line)
    if(NOT _line STREQUAL "" AND NOT _line MATCHES "^#")
        if(_line STREQUAL "[[function]]")
            if(_cur_active)
                set(_entries_text "${_entries_text}${_cur}${_AURORA_SEP}")
                math(EXPR _entry_count "${_entry_count} + 1")
            endif()
            set(_cur "")
            set(_cur_active TRUE)
        elseif(_line MATCHES "^\\[")
            # Top-level table header: ignored, same as gen_debug_api.cpp.
            if(_cur_active)
                set(_entries_text "${_entries_text}${_cur}${_AURORA_SEP}")
                math(EXPR _entry_count "${_entry_count} + 1")
            endif()
            set(_cur "")
            set(_cur_active FALSE)
        elseif(_cur_active)
            _aurora_parse_kv("${_line}" _k _v)
            if(NOT _k STREQUAL "")
                _aurora_encode("${_v}" _v_enc)
                string(APPEND _cur "${_k}=${_v_enc}${_AURORA_FIELD}")
            endif()
        endif()
    endif()
    if(_nl EQUAL -1)
        break()
    endif()
endwhile()
if(_cur_active)
    set(_entries_text "${_entries_text}${_cur}${_AURORA_SEP}")
    math(EXPR _entry_count "${_entry_count} + 1")
endif()
if(_entry_count EQUAL 0)
    _aurora_fail("parse failed or empty")
endif()

# ----------------------------------------------------------------------------
# 2. Emit the "debug" JSON array with aurora::json::dump(indent=2) formatting
# ----------------------------------------------------------------------------
set(_debug_json "[\n")
set(_scan "${_entries_text}")
set(_i 0)
while(NOT _scan STREQUAL "")
    _aurora_pop_entry("${_scan}" _entry _scan)
    if(_entry STREQUAL "")
        continue()
    endif()
    foreach(_k name since gated signature summary header)
        _aurora_get_field("${_entry}" "${_k}" _f_${_k})
    endforeach()
    if(_f_name STREQUAL "" OR _f_signature STREQUAL "")
        _aurora_fail("debug function entry missing name/signature")
    endif()
    if(_f_since STREQUAL "")
        set(_f_since "${AURORA_VERSION_STRING}")
    endif()
    if(_f_gated STREQUAL "")
        set(_f_gated "AURORA_ENABLE_DEBUG")
    endif()
    foreach(_k name since gated signature summary header)
        _aurora_json_string("${_f_${_k}}" _j_${_k})
    endforeach()
    if(NOT _i EQUAL 0)
        string(APPEND _debug_json ",\n")
    endif()
    string(APPEND _debug_json "    {\n")
    string(APPEND _debug_json "      \"name\": ${_j_name},\n")
    string(APPEND _debug_json "      \"since\": ${_j_since},\n")
    string(APPEND _debug_json "      \"gated\": ${_j_gated},\n")
    string(APPEND _debug_json "      \"signature\": ${_j_signature},\n")
    string(APPEND _debug_json "      \"summary\": ${_j_summary}")
    if(NOT _f_header STREQUAL "")
        string(APPEND _debug_json ",\n      \"header\": ${_j_header}\n")
    else()
        string(APPEND _debug_json "\n")
    endif()
    string(APPEND _debug_json "    }")
    math(EXPR _i "${_i} + 1")
endwhile()
string(APPEND _debug_json "\n  ]")

# ----------------------------------------------------------------------------
# 3. Merge the "debug" section into aurora_api.json (merge-only)
# ----------------------------------------------------------------------------
if(EXISTS "${_api_input}")
    file(READ "${_api_input}" _api_raw)
    string(JSON _api_type ERROR_VARIABLE _api_err TYPE "${_api_raw}")
    if(NOT _api_type STREQUAL "OBJECT")
        _aurora_fail("failed to parse ${_api_input} (suspected corrupt); aborting to avoid truncating other sections")
    endif()
else()
    set(_api_raw "{}")
endif()

_aurora_merge_api_json_section("debug" "${_debug_json}" "${_api_raw}" "${_api_input}" _api_merged)
file(CONFIGURE OUTPUT "${AURORA_API_JSON}" CONTENT "${_api_merged}" NEWLINE_STYLE LF @ONLY)

message(STATUS "[gen_debug_api] generation complete: ${_i} debug APIs (${AURORA_API_JSON})")
