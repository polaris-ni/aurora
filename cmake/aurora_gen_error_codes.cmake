# ============================================================================
# aurora_gen_error_codes.cmake — pure-CMake error-code generator (configure phase)
# ----------------------------------------------------------------------------
# Reads codespec/errors.toml (single declaration source) and produces, without
# compiling or running any generated executable:
#   1) include/aurora/core/error_codes.gen.h  (enum + ErrorMeta table + lookup functions)
#   2) codespec/ERROR_CATALOG.md              (human-readable catalog, auto-generated)
#   3) the "error_codes" section of aurora_api.json (machine-readable contract)
#
# Usage (all four paths are required):
#   cmake -P cmake/aurora_gen_error_codes.cmake \
#       -DAURORA_ERRORS_TOML=<errors.toml> \
#       -DAURORA_ERROR_CODES_GEN_H=<error_codes.gen.h> \
#       -DAURORA_ERROR_CATALOG_MD=<ERROR_CATALOG.md> \
#       -DAURORA_API_JSON=<aurora_api.json> \
#       [-DAURORA_API_JSON_INPUT=<existing aurora_api.json>]
#
# When AURORA_API_JSON_INPUT is given, the existing JSON is read from there and
# the merged result is written to AURORA_API_JSON (staging / copy_if_different
# flow used by the CMake configure step). Otherwise the output path is read and
# rewritten in place (merge-only, abort on corruption).
#
# The emitter is a fixed point of the repo .clang-format (ColumnLimit 120),
# so a missing clang-format does not change the checked-in header byte-for-byte.
# ============================================================================
cmake_minimum_required(VERSION 3.20)

# Internal printable separators and value encoding. Control characters in CMake
# variable values get escaped unpredictably by list/string operations, so keep
# every intermediate representation printable ASCII.
#   '^' record separator: wrapped string chunks / entries
#   '~' field separator:  fields inside one parsed [[error]] entry
#   ';' etc.:           escaped characters inside TOML values
set(_AURORA_SEP "^")
set(_AURORA_FIELD "~")
string(ASCII 8 _AURORA_BS)
string(ASCII 12 _AURORA_FF)

# ----------------------------------------------------------------------------
# Closed value sets — kept in lockstep with the C++ generator's declaration order.
# domain / kind are orthogonal; declaration order fixes the enum values and the
# kind classification priority.
# ----------------------------------------------------------------------------
set(_AURORA_DOMAINS
        general layout widget render navigation validation generation runtime io json
        compression storage i18n prefs icon platform window dialog clipboard drag menu
        notification recent-documents webview audio cli net http ws asset)
set(_AURORA_DOMAIN_NAMES
        General Layout Widget Render Navigation Validation Generation Runtime Io Json
        Compression Storage I18n Prefs Icon Platform Window Dialog Clipboard Drag Menu
        Notification RecentDocuments Webview Audio Cli Net Http Ws Asset)
set(_AURORA_DOMAIN_DOC
        "cross-module fallback%3B no specific subsystem owns the error"
        "layout measurement and constraint errors"
        "widget contract and property errors"
        "painter, font and bitmap rendering errors"
        "page stack and routing errors"
        "input and configuration validation errors"
        "UI generation (generate_ui) errors"
        "runtime environment and lifecycle state errors"
        "file and byte-stream read/write errors (generic domain)"
        "JSON parsing and serialization errors"
        "compression codec encode/decode errors"
        "key-value storage backend and record errors"
        "localization message catalog errors"
        "preference persistence errors"
        "icon resource errors (semantic name, glyph, SVG)"
        "platform backend and OS integration errors (generic domain)"
        "window lifecycle errors (surface and device)"
        "platform dialog creation errors"
        "system clipboard errors"
        "system drag-and-drop errors"
        "native menu bar errors"
        "system notification errors"
        "system recent-documents projection errors"
        "native web view interaction and snapshot errors"
        "audio graph and device errors"
        "command line argument parsing errors"
        "network socket layer errors"
        "HTTP client errors"
        "WebSocket errors"
        "asset path, manifest, source, loader and cache errors")

set(_AURORA_KINDS
        invalid not-found unsupported unavailable denied conflict exhausted timeout cancelled corrupt io internal)
set(_AURORA_KIND_NAMES
        Invalid NotFound Unsupported Unavailable Denied Conflict Exhausted Timeout Cancelled Corrupt IO Internal)
set(_AURORA_KIND_DOC
        "argument or declaration is syntactically invalid or out of range"
        "name is well formed but the registry, catalog or route table has no such entry"
        "this build, platform or implementation lacks the capability or format"
        "a dependency exists but is not usable right now (not ready, closed, removed, degraded fallback)"
        "permission, policy or credential was refused"
        "two individually valid declarations or states are mutually exclusive (cycle, duplicate name, replay)"
        "a limit, capacity, depth, queue or chain length was reached"
        "the operation did not complete within its deadline"
        "the caller or the owner cancelled the operation"
        "input or peer bytes do not match expected shape (parse, magic, version, truncation, protocol)"
        "a low-level primitive action failed (write, send, recv, connect, listen, bind, system call)"
        "an invariant broke, an unexpected exception escaped, or no other kind fits")

set(_AURORA_SEVERITIES info warning error fatal)
set(_AURORA_SEVERITY_DOC
        "reserved level%3B no codespec/errors.toml entry declares it"
        "degraded condition, logged as LogLevel::Warn"
        "failed operation, logged as LogLevel::Error"
        "reserved level%3B no codespec/errors.toml entry declares it")

set(_AURORA_COLUMN_LIMIT 120)

# ----------------------------------------------------------------------------
# Helpers
# ----------------------------------------------------------------------------
function(_aurora_fail _msg)
    message(FATAL_ERROR "[gen_error_codes] ${_msg}")
endfunction()

# trim / parse_kv / unquote mirror tools/include/toml_lines.h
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

# cpp_escape: reproduce the C++ string escaping used by the generated header
function(_aurora_cpp_escape _in _out)
    set(_s "${_in}")
    string(REPLACE "\\" "\\\\" _s "${_s}")
    string(REPLACE "\"" "\\\"" _s "${_s}")
    string(REPLACE "\n" "\\n" _s "${_s}")
    string(REPLACE "\t" "\\t" _s "${_s}")
    string(REPLACE "\r" "\\r" _s "${_s}")
    set(${_out} "${_s}" PARENT_SCOPE)
endfunction()

# JSON string escape matching aurora::json::detail::write_string(ensure_ascii=false)
function(_aurora_json_string _in _out)
    set(_s "${_in}")
    string(REPLACE "\\" "\\\\" _s "${_s}")
    string(REPLACE "\"" "\\\"" _s "${_s}")
    string(REPLACE "${_AURORA_BS}" "\\b" _s "${_s}")
    string(REPLACE "${_AURORA_FF}" "\\f" _s "${_s}")
    string(REPLACE "\n" "\\n" _s "${_s}")
    string(REPLACE "\r" "\\r" _s "${_s}")
    string(REPLACE "\t" "\\t" _s "${_s}")
    set(${_out} "\"${_s}\"" PARENT_SCOPE)
endfunction()

function(_aurora_capitalize _in _out)
    string(SUBSTRING "${_in}" 0 1 _first)
    string(SUBSTRING "${_in}" 1 -1 _rest)
    string(TOUPPER "${_first}" _first)
    set(${_out} "${_first}${_rest}" PARENT_SCOPE)
endfunction()

# Percent-encode characters that would collide with our printable separators
# ('^' / '~'), CMake's ';'-separated lists, or CMake bracket arguments ('[' / ']').
# Encoded values never contain '^', '~' or ';', so the intermediate entry string
# can be split safely even when the original TOML value contains any of them.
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

# Read one field out of a parsed [[error]] entry (fields joined by _AURORA_FIELD,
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

function(_aurora_list_index _needle _list _out)
    set(_i 0)
    foreach(_item IN LISTS _list)
        if(_item STREQUAL _needle)
            set(${_out} ${_i} PARENT_SCOPE)
            return()
        endif()
        math(EXPR _i "${_i} + 1")
    endforeach()
    set(${_out} -1 PARENT_SCOPE)
endfunction()

# wrap_string_chunks: split `value` into adjacent string literals so that each
# escaped line fits `budget`, breaking after spaces (and at UTF-8 boundaries for
# overlong tokens). Returns a CMake list of chunks with embedded ';' escaped.
function(_aurora_wrap_string_chunks _value _budget _out)
    set(_chunks "")
    set(_current "")
    string(LENGTH "${_value}" _vlen)

    macro(_aurora_flush_chunk)
        if(NOT _current STREQUAL "")
            string(REPLACE ";" "\\;" _chunk_esc "${_current}")
            list(APPEND _chunks "${_chunk_esc}")
            set(_current "")
        endif()
    endmacro()

    set(_pos 0)
    while(_pos LESS _vlen)
        math(EXPR _rem "${_vlen} - ${_pos}")
        string(SUBSTRING "${_value}" ${_pos} ${_rem} _rest)
        string(FIND "${_rest}" " " _sp)
        if(_sp EQUAL -1)
            set(_end ${_vlen})
        else()
            math(EXPR _end "${_pos} + ${_sp} + 1")
        endif()
        math(EXPR _tlen "${_end} - ${_pos}")
        string(SUBSTRING "${_value}" ${_pos} ${_tlen} _token)
        set(_pos ${_end})

        while(NOT _token STREQUAL "")
            _aurora_cpp_escape("${_current}${_token}" _escaped_join)
            string(LENGTH "${_escaped_join}" _join_width)
            if(_join_width LESS_EQUAL _budget)
                break()
            endif()
            if(NOT _current STREQUAL "")
                _aurora_flush_chunk()
                continue()
            endif()
            # A single token longer than the budget: take the longest UTF-8 prefix
            # that fits, then step back over continuation bytes.
            string(LENGTH "${_token}" _tok_len)
            set(_take 0)
            while(_take LESS _tok_len)
                math(EXPR _next_take "${_take} + 1")
                string(SUBSTRING "${_token}" 0 ${_next_take} _prefix)
                _aurora_cpp_escape("${_prefix}" _escaped_prefix)
                string(LENGTH "${_escaped_prefix}" _prefix_width)
                if(_prefix_width GREATER _budget)
                    break()
                endif()
                set(_take ${_next_take})
            endwhile()
            if(_take EQUAL 0)
                set(_take 1)
            endif()
            while(_take GREATER 0 AND _take LESS _tok_len)
                string(SUBSTRING "${_token}" ${_take} 1 _byte)
                string(HEX _hex "${_byte}")
                string(SUBSTRING "${_hex}" 0 1 _hi)
                if(_hi MATCHES "^[89ab]$")
                    math(EXPR _take "${_take} - 1")
                else()
                    break()
                endif()
            endwhile()
            if(_take GREATER 0)
                string(SUBSTRING "${_token}" 0 ${_take} _head)
                math(EXPR _tail_len "${_tok_len} - ${_take}")
                string(SUBSTRING "${_token}" ${_take} ${_tail_len} _token)
                set(_current "${_head}")
            else()
                set(_current "")
            endif()
            _aurora_flush_chunk()
        endwhile()
        string(APPEND _current "${_token}")
    endwhile()
    _aurora_flush_chunk()

    # Trailing comma budget: move the last word to a new chunk if needed.
    while(TRUE)
        list(LENGTH _chunks _chunk_count)
        if(_chunk_count EQUAL 0)
            break()
        endif()
        list(GET _chunks -1 _last)
        string(REPLACE "\\;" ";" _last "${_last}")
        _aurora_cpp_escape("${_last}" _escaped_last)
        string(LENGTH "${_escaped_last}" _last_width)
        math(EXPR _last_with_comma "${_last_width} + 1")
        if(_last_with_comma LESS_EQUAL _budget)
            break()
        endif()
        string(LENGTH "${_last}" _last_len)
        set(_last_ch "")
        if(_last_len GREATER 0)
            math(EXPR _last_idx "${_last_len} - 1")
            string(SUBSTRING "${_last}" ${_last_idx} 1 _last_ch)
        endif()
        if(_last_ch STREQUAL " ")
            if(_last_len GREATER 1)
                math(EXPR _search_len "${_last_len} - 1")
                string(SUBSTRING "${_last}" 0 ${_search_len} _search_str)
                string(FIND "${_search_str}" " " _split REVERSE)
            else()
                set(_split -1)
            endif()
        else()
            string(FIND "${_last}" " " _split REVERSE)
        endif()
        math(EXPR _split_next "${_split} + 1")
        if(_split EQUAL -1 OR _split_next GREATER_EQUAL _last_len)
            break()
        endif()
        string(SUBSTRING "${_last}" 0 ${_split_next} _kept)
        string(SUBSTRING "${_last}" ${_split_next} -1 _moved)
        list(POP_BACK _chunks _discarded)
        string(REPLACE ";" "\\;" _kept_esc "${_kept}")
        string(REPLACE ";" "\\;" _moved_esc "${_moved}")
        list(APPEND _chunks "${_kept_esc}" "${_moved_esc}")
    endwhile()

    set(${_out} "${_chunks}" PARENT_SCOPE)
endfunction()

# Emit an enum member; long documentation comments wrap the same way clang-format does.
function(_aurora_emit_enum_member _name _value _doc _out)
    set(_line "    ${_name} = ${_value},  ///< ${_doc}")
    string(LENGTH "${_line}" _len)
    if(_len LESS_EQUAL _AURORA_COLUMN_LIMIT)
        string(APPEND ${_out} "${_line}\n")
    else()
        string(APPEND ${_out} "    ${_name} =\n        ${_value},  ///< ${_doc}\n")
    endif()
    set(${_out} "${${_out}}" PARENT_SCOPE)
endfunction()

# Emit a designated string field wrapped into adjacent string literals.
function(_aurora_emit_wrapped_field _field _value _out)
    set(_inline_prefix "            .${_field} = ")
    set(_eq_prefix "                ")
    string(LENGTH "${_inline_prefix}" _inline_prefix_len)
    string(LENGTH "${_eq_prefix}" _eq_prefix_len)
    math(EXPR _inline_budget "${_AURORA_COLUMN_LIMIT} - ${_inline_prefix_len} - 2")
    math(EXPR _eq_budget "${_AURORA_COLUMN_LIMIT} - ${_eq_prefix_len} - 2")
    _aurora_wrap_string_chunks("${_value}" ${_inline_budget} _inline_list)
    list(LENGTH _inline_list _inline_count)
    _aurora_wrap_string_chunks("${_value}" ${_eq_budget} _eq_list)
    list(LENGTH _eq_list _eq_count)
    math(EXPR _eq_lines "1 + ${_eq_count}")
    set(_eq_break FALSE)
    if(_eq_lines LESS_EQUAL _inline_count)
        set(_eq_break TRUE)
    endif()

    if(_eq_break)
        string(APPEND ${_out} "            .${_field} =\n")
        set(_chunks "${_eq_list}")
    else()
        set(_chunks "${_inline_list}")
    endif()
    set(_continuation "")
    string(LENGTH "${_inline_prefix}" _cont_len)
    while(_cont_len GREATER 0)
        string(APPEND _continuation " ")
        math(EXPR _cont_len "${_cont_len} - 1")
    endwhile()

    list(LENGTH _chunks _count)
    set(_i 0)
    foreach(_chunk IN LISTS _chunks)
        string(REPLACE "\\;" ";" _chunk "${_chunk}")
        _aurora_cpp_escape("${_chunk}" _chunk)
        math(EXPR _last_idx "${_count} - 1")
        set(_tail ",\n")
        if(NOT _i EQUAL _last_idx)
            set(_tail "\n")
        endif()
        if(NOT _eq_break AND _i EQUAL 0)
            string(APPEND ${_out} "${_inline_prefix}\"${_chunk}\"${_tail}")
        else()
            if(_eq_break)
                string(APPEND ${_out} "${_eq_prefix}\"${_chunk}\"${_tail}")
            else()
                string(APPEND ${_out} "${_continuation}\"${_chunk}\"${_tail}")
            endif()
        endif()
        math(EXPR _i "${_i} + 1")
    endforeach()
    set(${_out} "${${_out}}" PARENT_SCOPE)
endfunction()

# Emit simple table accessor as one line when it fits clang-format's ColumnLimit.
function(_aurora_emit_accessor _name _ret_type _field _out)
    set(_body "AURORA_ERROR_TABLE.at(static_cast<std::size_t>(c)).${_field};")
    set(_one_line "constexpr auto ${_name}(ErrorCode c) -> ${_ret_type} { return ${_body} }")
    string(LENGTH "${_one_line}" _len)
    if(_len LESS_EQUAL _AURORA_COLUMN_LIMIT)
        string(APPEND ${_out} "${_one_line}\n")
    else()
        string(APPEND ${_out} "constexpr auto ${_name}(ErrorCode c) -> ${_ret_type} {\n    return ${_body}\n}\n")
    endif()
    set(${_out} "${${_out}}" PARENT_SCOPE)
endfunction()

# emit_slug_order: balanced column grid clang-format uses for numeric initializer lists.
function(_aurora_emit_slug_order _order_list _out)
    list(LENGTH _order_list _n)
    if(_n EQUAL 0)
        set(${_out} "${${_out}}" PARENT_SCOPE)
        return()
    endif()
    set(_max_value 0)
    foreach(_item IN LISTS _order_list)
        string(LENGTH "${_item}" _digits)
        if(_digits GREATER _max_value)
            set(_max_value ${_digits})
        endif()
    endforeach()
    # _max_value here is max digits; cell_width = digits + 2
    math(EXPR _cell_width "${_max_value} + 2")
    set(_indent 4)
    math(EXPR _max_columns "(${_AURORA_COLUMN_LIMIT} - ${_indent} + 1) / ${_cell_width}")
    if(_max_columns LESS 1)
        set(_max_columns 1)
    endif()
    math(EXPR _rows "(${_n} + ${_max_columns} - 1) / ${_max_columns}")
    math(EXPR _columns "(${_n} + ${_rows} - 1) / ${_rows}")
    set(_row 0)
    while(_row LESS _rows)
        math(EXPR _begin "${_row} * ${_columns}")
        math(EXPR _end "${_begin} + ${_columns}")
        if(_end GREATER _n)
            set(_end ${_n})
        endif()
        string(APPEND ${_out} "    ")
        set(_i ${_begin})
        while(_i LESS _end)
            list(GET _order_list ${_i} _number)
            string(APPEND ${_out} "${_number},")
            math(EXPR _next "${_i} + 1")
            if(_next LESS _end)
                string(LENGTH "${_number}" _num_len)
                math(EXPR _pad "${_cell_width} - ${_num_len} - 1")
                while(_pad GREATER 0)
                    string(APPEND ${_out} " ")
                    math(EXPR _pad "${_pad} - 1")
                endwhile()
            endif()
            math(EXPR _i "${_i} + 1")
        endwhile()
        string(APPEND ${_out} "\n")
        math(EXPR _row "${_row} + 1")
    endwhile()
    set(${_out} "${${_out}}" PARENT_SCOPE)
endfunction()

# ----------------------------------------------------------------------------
# 0. Arguments
# ----------------------------------------------------------------------------
foreach(_arg AURORA_ERRORS_TOML AURORA_ERROR_CODES_GEN_H AURORA_ERROR_CATALOG_MD AURORA_API_JSON)
    if(NOT DEFINED ${_arg} OR "${${_arg}}" STREQUAL "")
        _aurora_fail("missing required argument -D${_arg}=<path>")
    endif()
endforeach()
if(DEFINED AURORA_API_JSON_INPUT AND NOT "${AURORA_API_JSON_INPUT}" STREQUAL "")
    set(_api_input "${AURORA_API_JSON_INPUT}")
else()
    set(_api_input "${AURORA_API_JSON}")
endif()

# ----------------------------------------------------------------------------
# 1. Parse errors.toml (minimal line-oriented TOML, same grammar as toml_lines.h)
# ----------------------------------------------------------------------------
if(NOT EXISTS "${AURORA_ERRORS_TOML}")
    _aurora_fail("cannot open input file: ${AURORA_ERRORS_TOML}")
endif()
file(READ "${AURORA_ERRORS_TOML}" _toml_rest)
string(REPLACE "\r\n" "\n" _toml_rest "${_toml_rest}")

# Entries are accumulated in one plain string (_entries_text, records separated
# by _AURORA_SEP) rather than a CMake list: repeated list(POP_BACK)/list(APPEND)
# with control-char-bearing fields can silently merge adjacent elements. Convert
# to a list once parsing is finished.
set(_entries_text "")
set(_cur "")
set(_cur_committed "")
set(_entry_count 0)
# Split lines by scanning instead of building a CMake list: file(STRINGS) and
# string(REPLACE "\n" ";") both break on lines containing ';' (error hints do).
while(TRUE)
    string(FIND "${_toml_rest}" "\n" _nl)
    if(_nl EQUAL -1)
        set(_raw_line "${_toml_rest}")
        set(_toml_rest "")
        set(_last_line TRUE)
    else()
        string(SUBSTRING "${_toml_rest}" 0 ${_nl} _raw_line)
        math(EXPR _next "${_nl} + 1")
        string(SUBSTRING "${_toml_rest}" ${_next} -1 _toml_rest)
        set(_last_line FALSE)
    endif()

    _aurora_trim("${_raw_line}" _line)
    if(NOT _line STREQUAL "" AND NOT _line MATCHES "^#")
        if(_line STREQUAL "[[error]]")
            set(_cur "${_AURORA_FIELD}enum=${_AURORA_FIELD}slug=${_AURORA_FIELD}domain=${_AURORA_FIELD}kind=${_AURORA_FIELD}severity=${_AURORA_FIELD}retryable=false${_AURORA_FIELD}message=${_AURORA_FIELD}hint=")
            string(APPEND _entries_text "${_AURORA_SEP}${_cur}")
            set(_cur_committed "${_cur}")
            math(EXPR _entry_count "${_entry_count} + 1")
        elseif(_line MATCHES "^\\[")
            set(_cur "")
        elseif(NOT _cur STREQUAL "")
            string(FIND "${_line}" "=" _eq)
            if(NOT _eq EQUAL -1)
                math(EXPR _key_end "${_eq} - 1")
                math(EXPR _val_start "${_eq} + 1")
                if(_key_end GREATER_EQUAL 0)
                    string(SUBSTRING "${_line}" 0 ${_key_end} _key)
                else()
                    set(_key "")
                endif()
                string(SUBSTRING "${_line}" ${_val_start} -1 _val)
                _aurora_trim("${_key}" _key)
                _aurora_trim("${_val}" _val)
                if(NOT _key STREQUAL "")
                    string(REPLACE "${_AURORA_FIELD}" ";" _cur_list "${_cur}")
                    if(_key STREQUAL "retryable" OR _key MATCHES "^(enum|slug|domain|kind|severity|message|hint)$")
                        if(_key STREQUAL "retryable")
                            set(_v_safe "${_val}")
                        else()
                            _aurora_unquote("${_val}" _v)
                            _aurora_encode("${_v}" _v_safe)
                        endif()
                        set(_updated "")
                        foreach(_field IN LISTS _cur_list)
                            if(_field MATCHES "^${_key}=")
                                list(APPEND _updated "${_key}=${_v_safe}")
                            else()
                                list(APPEND _updated "${_field}")
                            endif()
                        endforeach()
                        set(_cur_list "${_updated}")
                    endif()
                    string(REPLACE ";" "${_AURORA_FIELD}" _cur "${_cur_list}")
                    # Replace the last committed record in _entries_text.
                    string(LENGTH "${_entries_text}" _text_len)
                    string(LENGTH "${_cur_committed}" _committed_len)
                    math(EXPR _keep "${_text_len} - ${_committed_len} - 1")
                    string(SUBSTRING "${_entries_text}" 0 ${_keep} _entries_text)
                    string(APPEND _entries_text "${_AURORA_SEP}${_cur}")
                    set(_cur_committed "${_cur}")
                endif()
            endif()
        endif()
    endif()
    if(_last_line)
        break()
    endif()
endwhile()

string(SUBSTRING "${_entries_text}" 1 -1 _entries_text)
if(_entry_count EQUAL 0)
    _aurora_fail("parse failed or empty")
endif()

# ----------------------------------------------------------------------------
# 2. Validation (mirrors tools/include/toml_lines.h + the original generator's checks)
# ----------------------------------------------------------------------------
set(_seen_slug "")
set(_seen_enum "")
set(_i 0)
set(_scan "${_entries_text}")
while(NOT _scan STREQUAL "")
    _aurora_pop_entry("${_scan}" _entry _scan)
    foreach(_k enum slug domain kind severity retryable message hint)
        _aurora_get_field("${_entry}" "${_k}" _f_${_k})
    endforeach()

    if(_f_enum STREQUAL "" OR _f_slug STREQUAL "")
        _aurora_fail("error entry missing enum/slug")
    endif()
    if(_f_domain STREQUAL "" OR _f_kind STREQUAL "")
        _aurora_fail("error entry missing domain/kind: ${_f_slug}")
    endif()
    _aurora_list_index("${_f_domain}" "${_AURORA_DOMAINS}" _domain_idx)
    if(_domain_idx EQUAL -1)
        _aurora_fail("error domain is outside the declared list: ${_f_domain} (entry ${_f_slug})")
    endif()
    _aurora_list_index("${_f_kind}" "${_AURORA_KINDS}" _kind_idx)
    if(_kind_idx EQUAL -1)
        _aurora_fail("error kind is outside the declared list: ${_f_kind} (entry ${_f_slug})")
    endif()
    if(_f_severity STREQUAL "")
        set(_f_severity "error")
    endif()

    if(";${_seen_slug};" MATCHES ";${_f_slug};")
        _aurora_fail("duplicate error slug (frozen contract must be unique): ${_f_slug}")
    endif()
    if(";${_seen_enum};" MATCHES ";${_f_enum};")
        _aurora_fail("duplicate error enum identifier: ${_f_enum}")
    endif()
    string(APPEND _seen_slug ";${_f_slug}")
    string(APPEND _seen_enum ";${_f_enum}")

    math(EXPR _i "${_i} + 1")
endwhile()

_aurora_pop_entry("${_entries_text}" _first_entry _unused)
_aurora_get_field("${_first_entry}" "enum" _first_enum)
_aurora_get_field("${_first_entry}" "slug" _first_slug)
if(NOT _first_enum STREQUAL "GeneralUnknown" OR NOT _first_slug STREQUAL "general-unknown")
    _aurora_fail("first entry must be GeneralUnknown / general-unknown (ErrorCode{} is the default sentinel)")
endif()

# ----------------------------------------------------------------------------
# 3. Emit error_codes.gen.h
# ----------------------------------------------------------------------------
set(_header "")
string(APPEND _header [=[// ============================================================================
// This file is auto-generated by cmake/aurora_gen_error_codes.cmake; do not edit by hand.
// To change it, edit codespec/errors.toml and re-run CMake configure.
// ============================================================================
/// @brief C++ mirror of codespec/errors.toml: error enums, the ErrorMeta table and lookup helpers.
/// @file
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

#include "aurora/core/aurora_assert.h"

namespace aurora {

/// @brief key-value table of error args (message template {key} rendered from it)
using ErrorParams = std::unordered_map<std::string, std::string>;

]=])

list(LENGTH _AURORA_DOMAINS _domain_count)
list(LENGTH _AURORA_KINDS _kind_count)
list(LENGTH _AURORA_SEVERITIES _severity_count)

string(APPEND _header [=[/// @brief subsystem an error belongs to; answers "where do I go look". The declaration order is the
///        underlying value order and the codespec/errors.toml entry order.
enum class ErrorDomain : std::uint8_t {
]=])
set(_i 0)
while(_i LESS _domain_count)
    list(GET _AURORA_DOMAIN_NAMES ${_i} _name)
    list(GET _AURORA_DOMAIN_DOC ${_i} _doc)
    _aurora_decode("${_doc}" _doc)
    _aurora_emit_enum_member("${_name}" "${_i}" "${_doc}" _header)
    math(EXPR _i "${_i} + 1")
endwhile()
string(APPEND _header [=[};

/// @brief failure nature of an error; answers "which layer broke and what action follows". Orthogonal to
///        ErrorDomain: one domain spreads over several kinds and vice versa. The declaration order doubles
///        as the classification priority -- the first kind whose description matches owns the entry, with
///        Internal last as the fallback -- so a borderline call lands on a fixed rule rather than on the
///        judgement of whoever added the row.
enum class ErrorKind : std::uint8_t {
]=])
set(_i 0)
while(_i LESS _kind_count)
    list(GET _AURORA_KIND_NAMES ${_i} _name)
    list(GET _AURORA_KIND_DOC ${_i} _doc)
    _aurora_decode("${_doc}" _doc)
    _aurora_emit_enum_member("${_name}" "${_i}" "${_doc}" _header)
    math(EXPR _i "${_i} + 1")
endwhile()
string(APPEND _header [=[};

/// @brief severity as declared in codespec/errors.toml (diagnostics logs Error verbatim, everything else as Warn).
enum class ErrorSeverity : std::uint8_t {
]=])
set(_i 0)
while(_i LESS _severity_count)
    list(GET _AURORA_SEVERITIES ${_i} _sev)
    list(GET _AURORA_SEVERITY_DOC ${_i} _doc)
    _aurora_decode("${_doc}" _doc)
    _aurora_capitalize("${_sev}" _sev_name)
    _aurora_emit_enum_member("${_sev_name}" "${_i}" "${_doc}" _header)
    math(EXPR _i "${_i} + 1")
endwhile()
string(APPEND _header [=[};

/// @brief one enumerator per entry of codespec/errors.toml; the numeric value is the row index in AURORA_ERROR_TABLE.
enum class ErrorCode : std::uint16_t {  // NOLINT(*-enum-size)
]=])
set(_i 0)
set(_scan "${_entries_text}")
while(NOT _scan STREQUAL "")
    _aurora_pop_entry("${_scan}" _entry _scan)
    _aurora_get_field("${_entry}" "enum" _enum)
    _aurora_get_field("${_entry}" "slug" _slug)
    _aurora_get_field("${_entry}" "message" _msg)
    set(_head "    ${_enum} = ${_i},  ///< ")
    set(_note "${_slug}: ${_msg}")
    string(LENGTH "${_head}" _head_len)
    string(LENGTH "${_note}" _note_len)
    math(EXPR _full "${_head_len} + ${_note_len}")
    if(_full GREATER 118)
        set(_note "${_slug}")
    endif()
    _aurora_cpp_escape("${_note}" _note_esc)
    string(APPEND _header "${_head}${_note_esc}\n")
    math(EXPR _i "${_i} + 1")
endwhile()
string(APPEND _header [=[};

/// @brief static metadata row of one error code (everything the catalog knows about it).
struct ErrorMeta {
    ErrorCode code;  ///< enumerator of this row
    std::string_view ident;  ///< C++ identifier, e.g. "NavDepthExceeded" (debug use)
    std::string_view slug;  ///< frozen external code, e.g. "nav-depth-exceeded"
    ErrorDomain domain;  ///< subsystem to look in
    ErrorKind kind;  ///< nature of the failure
    ErrorSeverity severity;  ///< declared severity
    bool retryable;  ///< whether re-running the operation may succeed
    std::string_view message_tpl;  ///< contains {placeholder}
    std::string_view hint;  ///< remediation advice, empty when none is declared
};

/// @brief one ErrorMeta row per codespec/errors.toml entry, indexed by ErrorCode's underlying value.
inline constexpr std::array<ErrorMeta, ]=] "${_entry_count}" [=[> AURORA_ERROR_TABLE = {
    {
]=])

set(_slug_pairs "")
set(_i 0)
set(_scan "${_entries_text}")
while(NOT _scan STREQUAL "")
    _aurora_pop_entry("${_scan}" _entry _scan)
    foreach(_k enum slug domain kind severity retryable message hint)
        _aurora_get_field("${_entry}" "${_k}" _f_${_k})
    endforeach()
    _aurora_list_index("${_f_domain}" "${_AURORA_DOMAINS}" _domain_idx)
    list(GET _AURORA_DOMAIN_NAMES ${_domain_idx} _domain_name)
    _aurora_list_index("${_f_kind}" "${_AURORA_KINDS}" _kind_idx)
    list(GET _AURORA_KIND_NAMES ${_kind_idx} _kind_name)
    _aurora_capitalize("${_f_severity}" _severity_name)
    if(_f_retryable STREQUAL "true")
        set(_retryable "true")
    else()
        set(_retryable "false")
    endif()

    _aurora_cpp_escape("${_f_enum}" _ident_esc)
    _aurora_cpp_escape("${_f_slug}" _slug_esc)
    string(APPEND _header "        {\n")
    string(APPEND _header "            .code = ErrorCode::${_f_enum},\n")
    string(APPEND _header "            .ident = \"${_ident_esc}\",\n")
    string(APPEND _header "            .slug = \"${_slug_esc}\",\n")
    string(APPEND _header "            .domain = ErrorDomain::${_domain_name},\n")
    string(APPEND _header "            .kind = ErrorKind::${_kind_name},\n")
    string(APPEND _header "            .severity = ErrorSeverity::${_severity_name},\n")
    string(APPEND _header "            .retryable = ${_retryable},\n")
    _aurora_emit_wrapped_field("message_tpl" "${_f_message}" _header)
    _aurora_emit_wrapped_field("hint" "${_f_hint}" _header)
    string(APPEND _header "        },\n")
    list(APPEND _slug_pairs "${_f_slug}|${_i}")
    math(EXPR _i "${_i} + 1")
endwhile()
string(APPEND _header [=[    },
};

namespace detail {

/// @brief AURORA_ERROR_TABLE indices sorted ascending by frozen slug for binary-search lookup.
inline constexpr std::array<std::size_t, ]=] "${_entry_count}" [=[> AURORA_ERROR_SLUG_ORDER = {
]=])
list(SORT _slug_pairs)
set(_slug_order "")
foreach(_pair IN LISTS _slug_pairs)
    string(REGEX REPLACE "^.*\\|" "" _idx "${_pair}")
    list(APPEND _slug_order "${_idx}")
endforeach()
_aurora_emit_slug_order("${_slug_order}" _header)
string(APPEND _header [=[};

}  // namespace detail

/// @brief number of declared error codes.
/// @return rows in AURORA_ERROR_TABLE.
constexpr auto error_count() -> std::size_t { return std::size(AURORA_ERROR_TABLE); }

/// @brief look up the metadata row of a frozen external slug.
/// @param[in] slug frozen external error code as declared in errors.toml.
/// @return pointer to the matching row in AURORA_ERROR_TABLE, or nullptr when the slug is unknown.
[[nodiscard]] constexpr auto find_error_by_slug(std::string_view slug) -> const ErrorMeta * {
    std::size_t lo = 0;
    std::size_t hi = detail::AURORA_ERROR_SLUG_ORDER.size();
    while (lo < hi) {
        const std::size_t mid = lo + ((hi - lo) / 2);
        const auto &row = AURORA_ERROR_TABLE.at(detail::AURORA_ERROR_SLUG_ORDER.at(mid));
        if (row.slug < slug) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo < detail::AURORA_ERROR_SLUG_ORDER.size()) {
        const auto &row = AURORA_ERROR_TABLE.at(detail::AURORA_ERROR_SLUG_ORDER.at(lo));
        if (row.slug == slug) {
            return &row;
        }
    }
    return nullptr;
}

/// @brief frozen external code of an error.
/// @param[in] c error code to look up.
/// @return slug as declared in errors.toml.
]=])
_aurora_emit_accessor("slug" "std::string_view" "slug" _header)
string(APPEND _header [=[/// @brief subsystem an error code belongs to.
/// @param[in] c error code to look up.
/// @return declared domain.
]=])
_aurora_emit_accessor("domain" "ErrorDomain" "domain" _header)
string(APPEND _header [=[/// @brief failure nature of an error code.
/// @param[in] c error code to look up.
/// @return declared kind.
]=])
_aurora_emit_accessor("kind" "ErrorKind" "kind" _header)
string(APPEND _header [=[/// @brief declared severity of an error code.
/// @param[in] c error code to look up.
/// @return declared severity.
]=])
_aurora_emit_accessor("severity" "ErrorSeverity" "severity" _header)
string(APPEND _header [=[/// @brief whether re-running the failed operation may succeed.
/// @param[in] c error code to look up.
/// @return declared retryable flag.
]=])
_aurora_emit_accessor("retryable" "bool" "retryable" _header)
string(APPEND _header [=[/// @brief remediation advice of an error code.
/// @param[in] c error code to look up.
/// @return hint text, empty when none is declared.
]=])
_aurora_emit_accessor("hint_of" "std::string_view" "hint" _header)
string(APPEND _header [=[/// @brief debug-only textual identifier of an error code.
/// @param[in] c error code to look up.
/// @return C++ identifier; it may change on rename, so it is not an external contract.
]=])
_aurora_emit_accessor("to_string" "std::string_view" "ident" _header)
string(APPEND _header [=[

/// @brief kebab-case name of an error domain.
/// @param[in] d domain to render.
/// @return declared domain name, "unknown" for a value outside the enum.
constexpr auto to_string(ErrorDomain d) -> std::string_view {
    switch (d) {
]=])
set(_i 0)
foreach(_domain IN LISTS _AURORA_DOMAINS)
    list(GET _AURORA_DOMAIN_NAMES ${_i} _name)
    string(APPEND _header "        case ErrorDomain::${_name}:\n            return \"${_domain}\";\n")
    math(EXPR _i "${_i} + 1")
endforeach()
string(APPEND _header [=[    }
    return "unknown";
}

/// @brief kebab-case name of an error kind.
/// @param[in] k kind to render.
/// @return declared kind name, "unknown" for a value outside the enum.
constexpr auto to_string(ErrorKind k) -> std::string_view {
    switch (k) {
]=])
set(_i 0)
foreach(_kind IN LISTS _AURORA_KINDS)
    list(GET _AURORA_KIND_NAMES ${_i} _name)
    string(APPEND _header "        case ErrorKind::${_name}:\n            return \"${_kind}\";\n")
    math(EXPR _i "${_i} + 1")
endforeach()
string(APPEND _header [=[    }
    return "unknown";
}

/// @brief kebab-case name of a severity level.
/// @param[in] s severity to render.
/// @return declared severity name, "error" for a value outside the enum.
constexpr auto to_string(ErrorSeverity s) -> std::string_view {
    switch (s) {
]=])
set(_i 0)
foreach(_sev IN LISTS _AURORA_SEVERITIES)
    _aurora_capitalize("${_sev}" _sev_name)
    string(APPEND _header "        case ErrorSeverity::${_sev_name}:\n            return \"${_sev}\";\n")
    math(EXPR _i "${_i} + 1")
endforeach()
string(APPEND _header [=[    }
    return "error";
}

/// @brief render a message template, substituting {key} occurrences from params.
/// @param[in] tpl message template as declared in errors.toml.
/// @param[in] params key-value table supplying the substitutions.
/// @return rendered text; a {key} missing from params triggers AURORA_ASSERT in debug builds and is kept
///         verbatim in release builds.
inline auto format_message(std::string_view tpl, const ErrorParams &params) -> std::string {
    std::string out;
    out.reserve(tpl.size());
    for (std::size_t i = 0; i < tpl.size(); ++i) {
        if (tpl[i] == '{') {
            const std::size_t j = tpl.find('}', i);
            if (j != std::string_view::npos) {
                std::string_view key = tpl.substr(i + 1, j - i - 1);
                auto it = params.find(std::string(key));
                AURORA_ASSERT(it != params.end(),
                              std::string("format_message: missing placeholder param '") + std::string(key) + "'");
                if (it != params.end()) {
                    out += it->second;
                    i = j;
                    continue;
                }
            }
        }
        out += tpl[i];
    }
    return out;
}

}  // namespace aurora
]=])

# file(CONFIGURE ... NEWLINE_STYLE LF) keeps LF endings on Windows (file(WRITE) would
# translate to CRLF) and only touches mtime when the content actually changes.
file(CONFIGURE OUTPUT "${AURORA_ERROR_CODES_GEN_H}" CONTENT "${_header}" NEWLINE_STYLE LF @ONLY)

# ----------------------------------------------------------------------------
# 4. Emit ERROR_CATALOG.md
# ----------------------------------------------------------------------------
set(_catalog [=[# Aurora Error Code Catalog (auto-generated)

> Generated by `cmake/aurora_gen_error_codes.cmake` from `codespec/errors.toml`; **do not edit by hand**.
> `slug` is the frozen external contract — cross-language/JSON/log consumers must use it; `enum` is the C++ identifier and may be renamed freely.
> `domain` says which subsystem owns the code, `kind` says what broke there; the two columns are orthogonal, so read them as a pair (`storage` + `io` means a failed low-level primitive inside the storage domain).

| # | enum | slug | domain | kind | severity | retryable | message | hint |
|---|------|------|--------|------|----------|-----------|---------|------|
]=])
set(_i 0)
set(_scan "${_entries_text}")
while(NOT _scan STREQUAL "")
    _aurora_pop_entry("${_scan}" _entry _scan)
    foreach(_k enum slug domain kind severity retryable message hint)
        _aurora_get_field("${_entry}" "${_k}" _f_${_k})
    endforeach()
    if(_f_retryable STREQUAL "true")
        set(_retryable "true")
    else()
        set(_retryable "false")
    endif()
    string(APPEND _catalog "| ${_i} | \`${_f_enum}\` | \`${_f_slug}\` | ${_f_domain} | ${_f_kind} | "
                           "${_f_severity} | ${_retryable} | ${_f_message} | ${_f_hint} |\n")
    math(EXPR _i "${_i} + 1")
endwhile()
string(APPEND _catalog "\n<!-- count: total ${_entry_count} error codes -->\n")
file(CONFIGURE OUTPUT "${AURORA_ERROR_CATALOG_MD}" CONTENT "${_catalog}" NEWLINE_STYLE LF @ONLY)

# ----------------------------------------------------------------------------
# 5. Merge the "error_codes" section into aurora_api.json (merge-only)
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

# Build the error_codes array with aurora::json::dump(indent=2) formatting.
set(_error_codes_json "[\n")
set(_i 0)
set(_scan "${_entries_text}")
while(NOT _scan STREQUAL "")
    _aurora_pop_entry("${_scan}" _entry _scan)
    foreach(_k enum slug domain kind severity retryable message hint)
        _aurora_get_field("${_entry}" "${_k}" _f_${_k})
    endforeach()
    if(_f_retryable STREQUAL "true")
        set(_retryable "true")
    else()
        set(_retryable "false")
    endif()
    _aurora_json_string("${_f_enum}" _j_enum)
    _aurora_json_string("${_f_slug}" _j_slug)
    _aurora_json_string("${_f_domain}" _j_domain)
    _aurora_json_string("${_f_kind}" _j_kind)
    _aurora_json_string("${_f_severity}" _j_severity)
    _aurora_json_string("${_f_message}" _j_message)
    _aurora_json_string("${_f_hint}" _j_hint)
    if(NOT _i EQUAL 0)
        string(APPEND _error_codes_json ",\n")
    endif()
    string(APPEND _error_codes_json "    {\n")
    string(APPEND _error_codes_json "      \"enum\": ${_j_enum},\n")
    string(APPEND _error_codes_json "      \"slug\": ${_j_slug},\n")
    string(APPEND _error_codes_json "      \"domain\": ${_j_domain},\n")
    string(APPEND _error_codes_json "      \"kind\": ${_j_kind},\n")
    string(APPEND _error_codes_json "      \"severity\": ${_j_severity},\n")
    string(APPEND _error_codes_json "      \"retryable\": ${_retryable},\n")
    string(APPEND _error_codes_json "      \"message\": ${_j_message},\n")
    string(APPEND _error_codes_json "      \"hint\": ${_j_hint}\n")
    string(APPEND _error_codes_json "    }")
    math(EXPR _i "${_i} + 1")
endwhile()
string(APPEND _error_codes_json "\n  ]")

set(_marker "  \"error_codes\":")
string(FIND "${_api_raw}" "${_marker}" _sec_start)
if(NOT _sec_start EQUAL -1)
    string(LENGTH "${_marker}" _marker_len)
    math(EXPR _scan_from "${_sec_start} + ${_marker_len}")
    string(SUBSTRING "${_api_raw}" ${_scan_from} -1 _tail)
    if(_tail MATCHES "^[ \t\r\n]*\\[[ \t\r\n]*\\]")
        # Compact empty array (e.g. "error_codes": []): replace it inline.
        string(REGEX MATCH "^[ \t\r\n]*\\[[ \t\r\n]*\\]" _compact "${_tail}")
        string(LENGTH "${_compact}" _compact_len)
        math(EXPR _sec_end "${_scan_from} + ${_compact_len}")
    else()
        # Indented multi-line array as emitted by aurora::json::dump(indent=2).
        string(FIND "${_tail}" "\n  ]" _rel_end)
        if(_rel_end EQUAL -1)
            _aurora_fail("unterminated error_codes section in ${_api_input}")
        endif()
        math(EXPR _sec_end "${_scan_from} + ${_rel_end} + 4")
    endif()
    string(SUBSTRING "${_api_raw}" 0 ${_sec_start} _prefix)
    string(SUBSTRING "${_api_raw}" ${_sec_end} -1 _suffix)
    set(_api_merged "${_prefix}${_marker} ${_error_codes_json}${_suffix}")
else()
    # No existing error_codes section: append as the last top-level key.
    string(STRIP "${_api_raw}" _trimmed)
    if(_trimmed STREQUAL "{}")
        set(_api_merged "{\n  \"error_codes\": ${_error_codes_json}\n}\n")
    else()
        string(FIND "${_api_raw}" "\n}" _close_pos REVERSE)
        if(_close_pos EQUAL -1)
            _aurora_fail("cannot locate object end in ${_api_input}")
        endif()
        string(SUBSTRING "${_api_raw}" 0 ${_close_pos} _prefix)
        string(SUBSTRING "${_api_raw}" ${_close_pos} -1 _suffix)
        set(_api_merged "${_prefix},\n  \"error_codes\": ${_error_codes_json}${_suffix}")
    endif()
endif()

string(JSON _merged_type ERROR_VARIABLE _merge_err TYPE "${_api_merged}")
if(NOT _merged_type STREQUAL "OBJECT")
    _aurora_fail("merged aurora_api.json is invalid; refusing to write")
endif()
file(CONFIGURE OUTPUT "${AURORA_API_JSON}" CONTENT "${_api_merged}" NEWLINE_STYLE LF @ONLY)

message(STATUS "[gen_error_codes] generation complete: ${_entry_count} error codes")
