# ============================================================================
# aurora_gen_api_json_merge.cmake — shared helpers for configure-phase API JSON generators
# ----------------------------------------------------------------------------
# Included by cmake/aurora_gen_error_codes.cmake and cmake/aurora_gen_debug_api.cmake.
# Mirrors tools/include/toml_lines.h (trim / unquote) and tools/include/api_json_merge.h
# (merge-only, abort on corruption so existing sections are never truncated).
#
# Callers set _AURORA_GEN_TAG before include() to control the diagnostic prefix.
# ============================================================================

function(_aurora_fail _msg)
    message(FATAL_ERROR "[${_AURORA_GEN_TAG}] ${_msg}")
endfunction()

# trim / unquote mirror tools/include/toml_lines.h.
function(_aurora_trim _in _out)
    set(_s "${_in}")
    string(REGEX REPLACE "^[ \t\r\n]+" "" _s "${_s}")
    string(REGEX REPLACE "[ \t\r\n]+$" "" _s "${_s}")
    set(${_out} "${_s}" PARENT_SCOPE)
endfunction()

function(_aurora_unquote _in _out)
    set(_s "${_in}")
    string(LENGTH "${_s}" _n)
    if(_n GREATER_EQUAL 2)
        string(SUBSTRING "${_s}" 0 1 _first)
        math(EXPR _last_pos "${_n} - 1")
        string(SUBSTRING "${_s}" ${_last_pos} 1 _last)
        if(_first STREQUAL "\"" AND _last STREQUAL "\"")
            math(EXPR _inner "${_n} - 2")
            string(SUBSTRING "${_s}" 1 ${_inner} _s)
        endif()
    endif()
    set(${_out} "${_s}" PARENT_SCOPE)
endfunction()

# JSON string escape matching aurora::json::detail::write_string(ensure_ascii=false).
function(_aurora_json_string _in _out)
    string(ASCII 8 _bs)
    string(ASCII 12 _ff)
    set(_s "${_in}")
    string(REPLACE "\\" "\\\\" _s "${_s}")
    string(REPLACE "\"" "\\\"" _s "${_s}")
    string(REPLACE "${_bs}" "\\b" _s "${_s}")
    string(REPLACE "${_ff}" "\\f" _s "${_s}")
    string(REPLACE "\n" "\\n" _s "${_s}")
    string(REPLACE "\r" "\\r" _s "${_s}")
    string(REPLACE "\t" "\\t" _s "${_s}")
    set(${_out} "\"${_s}\"" PARENT_SCOPE)
endfunction()

# Percent-encode characters that would collide with our printable separators
# ('^' / '~'), CMake's ';'-separated lists, or CMake bracket arguments ('[' / ']').
function(_aurora_encode _in _out)
    set(_s "${_in}")
    string(REPLACE "%" "%25" _s "${_s}")
    string(REPLACE "#" "%23" _s "${_s}")
    string(REPLACE ";" "%3B" _s "${_s}")
    string(REPLACE "~" "%7E" _s "${_s}")
    string(REPLACE "^" "%5E" _s "${_s}")
    string(REPLACE "[" "%5B" _s "${_s}")
    string(REPLACE "]" "%5D" _s "${_s}")
    set(${_out} "${_s}" PARENT_SCOPE)
endfunction()

function(_aurora_decode _in _out)
    set(_s "${_in}")
    string(REPLACE "%5D" "]" _s "${_s}")
    string(REPLACE "%5B" "[" _s "${_s}")
    string(REPLACE "%5E" "^" _s "${_s}")
    string(REPLACE "%7E" "~" _s "${_s}")
    string(REPLACE "%3B" ";" _s "${_s}")
    string(REPLACE "%23" "#" _s "${_s}")
    string(REPLACE "%25" "%" _s "${_s}")
    set(${_out} "${_s}" PARENT_SCOPE)
endfunction()

# Read one field out of a parsed TOML entry (fields joined by _AURORA_FIELD,
# literal ';' / '~' / '^' in values protected by _aurora_encode).
function(_aurora_get_field _entry _key _out)
    string(REPLACE "${_AURORA_FIELD}" ";" _fields "${_entry}")
    string(REGEX MATCH "(^|;)${_key}=([^;]*)" _m "${_fields}")
    set(_v "${CMAKE_MATCH_2}")
    _aurora_decode("${_v}" _v)
    set(${_out} "${_v}" PARENT_SCOPE)
endfunction()

# Pop the first '^'-delimited record from _text without using CMake lists.
function(_aurora_pop_entry _text _entry_var _rest_var)
    string(FIND "${_text}" "${_AURORA_SEP}" _p)
    if(_p EQUAL -1)
        set(${_entry_var} "${_text}" PARENT_SCOPE)
        set(${_rest_var} "" PARENT_SCOPE)
    else()
        string(SUBSTRING "${_text}" 0 ${_p} _e)
        math(EXPR _q "${_p} + 1")
        string(SUBSTRING "${_text}" ${_q} -1 _r)
        set(${_entry_var} "${_e}" PARENT_SCOPE)
        set(${_rest_var} "${_r}" PARENT_SCOPE)
    endif()
endfunction()

# Merge one JSON array section into an aurora_api.json raw text using the exact
# formatting of aurora::json::dump(indent=2): two-space key indent, four-space
# object fields, "key": value, closing "\n  ]". Preserves every other section.
#
# _api_raw must already be validated as a JSON OBJECT by the caller (or "{}" when
# the file does not exist). The merged result is validated again before returning.
function(_aurora_merge_api_json_section _section _array_json _api_raw _api_input _out_var)
    # Match the key token itself so both indented dump(indent=2) output and compact
    # single-line JSON are handled; the original indentation lives in _prefix.
    set(_marker "\"${_section}\":")
    string(FIND "${_api_raw}" "${_marker}" _sec_start)
    if(NOT _sec_start EQUAL -1)
        string(LENGTH "${_marker}" _marker_len)
        math(EXPR _scan_from "${_sec_start} + ${_marker_len}")
        string(SUBSTRING "${_api_raw}" ${_scan_from} -1 _tail)
        if(_tail MATCHES "^[ \t\r\n]*\\[[ \t\r\n]*\\]")
            # Compact empty array (e.g. "debug": []): replace it inline.
            string(REGEX MATCH "^[ \t\r\n]*\\[[ \t\r\n]*\\]" _compact "${_tail}")
            string(LENGTH "${_compact}" _compact_len)
            math(EXPR _sec_end "${_scan_from} + ${_compact_len}")
        else()
            # Indented multi-line array as emitted by aurora::json::dump(indent=2).
            string(FIND "${_tail}" "\n  ]" _rel_end)
            if(_rel_end EQUAL -1)
                _aurora_fail("unterminated ${_section} section in ${_api_input}")
            endif()
            math(EXPR _sec_end "${_scan_from} + ${_rel_end} + 4")
        endif()
        string(SUBSTRING "${_api_raw}" 0 ${_sec_start} _prefix)
        string(SUBSTRING "${_api_raw}" ${_sec_end} -1 _suffix)
        set(_api_merged "${_prefix}${_marker} ${_array_json}${_suffix}")
    else()
        # No existing section: append as the last top-level key.
        string(STRIP "${_api_raw}" _trimmed)
        if(_trimmed STREQUAL "{}")
            set(_api_merged "{\n  \"${_section}\": ${_array_json}\n}\n")
        else()
            string(FIND "${_api_raw}" "\n}" _close_pos REVERSE)
            if(_close_pos EQUAL -1)
                _aurora_fail("cannot locate object end in ${_api_input}")
            endif()
            string(SUBSTRING "${_api_raw}" 0 ${_close_pos} _prefix)
            string(SUBSTRING "${_api_raw}" ${_close_pos} -1 _suffix)
            set(_api_merged "${_prefix},\n  \"${_section}\": ${_array_json}${_suffix}")
        endif()
    endif()

    string(JSON _merged_type ERROR_VARIABLE _merge_err TYPE "${_api_merged}")
    if(NOT _merged_type STREQUAL "OBJECT")
        _aurora_fail("merged aurora_api.json is invalid; refusing to write (${_merge_err})")
    endif()
    set(${_out_var} "${_api_merged}" PARENT_SCOPE)
endfunction()
