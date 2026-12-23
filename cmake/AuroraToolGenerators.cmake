# ============================================================
# AuroraToolGenerators.cmake — 构建期生成器与原生工具子配置（由 AuroraTools.cmake 在原有位置 include）
# ------------------------------------------------------------
# include() 不创建新作用域：父模块的变量、函数与目标在此直接可见；
# 本文件的内容按原顺序整段拆出，include 顺序即原定义顺序。
# ============================================================

# 错误码生成器：解析 codespec/errors.toml -> error_codes.gen.h / ERROR_CATALOG.md /
# aurora_api.json 的 "error_codes" 段。独立可执行文件，**不链接 aurora**（避免鸡生蛋，
# 因为 aurora 自身包含生成的头）；JSON 容器用自研 aurora/core/json，经 aurora_json 静态库取符号。
add_executable(gen_error_codes tools/gen/gen_error_codes.cpp)
target_link_libraries(gen_error_codes PRIVATE aurora_json)
target_include_directories(gen_error_codes PRIVATE
        # toml_lines.h / api_json_merge.h 为「零 aurora 链接依赖」共享头，供本生成器复用。
        ${AURORA_SOURCE_DIR}/tools/include)
set_target_properties(gen_error_codes PROPERTIES CXX_STANDARD 20)
# 项目统一告警（含 -Werror）：生成器此前无告警旗标，补接共享函数与库目标同口径。
aurora_compiler_library_warnings(gen_error_codes)
# 静态链接 GCC runtime，与所有 aurora 工具一致（见 AuroraUtils.cmake）。
# 仅 MinGW 生效：clang-cl / MSVC 模式无 winpthread.lib，命中即链接失败。
if (MINGW)
    target_link_options(gen_error_codes PRIVATE
            -static-libgcc -static-libstdc++
            -Wl,-Bstatic -lwinpthread -Wl,-Bdynamic)
endif ()

# 从 errors.toml 重新生成头/目录/API（仅在 errors.toml 变更时触发）。
# 构建期生成器必须以**宿主原生**形态编译：Emscripten 下 .js 产物既无执行位（直接执行 exit 126），
# 且 Emscripten 3.x 已移除 NODEFS——程序内 ifstream/ofstream 落在 MEMFS 内存盘，读写不到
# 仓库真实文件（「cannot open input file」）；任何交叉编译（工具链文件 / MSVC -A ARM64 等）
# 下目标架构 exe 也无法在构建机执行（ARM64 exe 在 x64 Windows 报 incompatible / MSB8066）。
# 故 Emscripten / 交叉编译统一切到 host-tools 模式：父 configure 期完成原生子配置（清
# CMAKE_TOOLCHAIN_FILE 与 CC/CXX 环境以摆脱目标工具链，并显式选宿主生成器平台），构建期由
# ALL 目标先行产出原生 exe 再触发生成命令。
# gen_error_codes 无 aurora 链接依赖（json 实现源文件直接编入）；gen_i18n 链 aurora_json 静态库，
# 子配置里多编一个 json TU 集合，仍不含 aurora 库本体——子配置成本一次 configure + 两份工具。
# Visual Studio 以 -A 指定目标架构时 CMAKE_CROSSCOMPILING 可能仍为假，故按目标/宿主处理器
# 差异兜底判定。
set(_aurora_host_tools_required OFF)
if (EMSCRIPTEN OR CMAKE_CROSSCOMPILING)
    set(_aurora_host_tools_required ON)
endif ()
if (NOT _aurora_host_tools_required AND CMAKE_SYSTEM_PROCESSOR AND CMAKE_HOST_SYSTEM_PROCESSOR)
    string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" _aurora_target_proc)
    string(TOLOWER "${CMAKE_HOST_SYSTEM_PROCESSOR}" _aurora_host_proc)
    if (_aurora_target_proc MATCHES "^(x86_64|amd64)$")
        set(_aurora_target_proc "x64")
    elseif (_aurora_target_proc MATCHES "^(aarch64|arm64)$")
        set(_aurora_target_proc "arm64")
    endif ()
    if (_aurora_host_proc MATCHES "^(x86_64|amd64)$")
        set(_aurora_host_proc "x64")
    elseif (_aurora_host_proc MATCHES "^(aarch64|arm64)$")
        set(_aurora_host_proc "arm64")
    endif ()
    if (NOT _aurora_target_proc STREQUAL _aurora_host_proc)
        set(_aurora_host_tools_required ON)
    endif ()
    unset(_aurora_target_proc)
    unset(_aurora_host_proc)
endif ()
if (_aurora_host_tools_required)
    set(AURORA_NATIVE_TOOLS_DIR "${CMAKE_BINARY_DIR}/_native_tools")
    # 注意用 HOST 判定：交叉编译下 WIN32 可能跟随目标系统，而原生子项目跑在宿主上——
    # exe 后缀与编译器探测都必须跟随宿主平台。
    if (CMAKE_HOST_WIN32)
        set(_gen_tool_suffix ".exe")
    else ()
        set(_gen_tool_suffix "")
    endif ()
    set(_gen_error_codes_exe "${AURORA_NATIVE_TOOLS_DIR}/gen_error_codes${_gen_tool_suffix}")
    set(_gen_i18n_exe "${AURORA_NATIVE_TOOLS_DIR}/gen_i18n${_gen_tool_suffix}")
    # Visual Studio 生成器：沿用同一生成器与工具集，但平台必须钉回宿主架构，
    # 否则子配置继承 -A ARM64 / Win32 平台，产出的 exe 仍无法在构建机运行。
    set(_native_tools_generator_args -G "${CMAKE_GENERATOR}")
    if (CMAKE_GENERATOR MATCHES "^Visual Studio")
        if (CMAKE_GENERATOR_TOOLSET)
            list(APPEND _native_tools_generator_args -T "${CMAKE_GENERATOR_TOOLSET}")
        endif ()
        if (CMAKE_HOST_WIN32)
            if (CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "^(ARM64|aarch64|AARCH64)$")
                set(_native_tools_platform "ARM64")
            elseif (CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "^(x86|i[3-6]86)$")
                set(_native_tools_platform "Win32")
            else ()
                set(_native_tools_platform "x64")
            endif ()
            list(APPEND _native_tools_generator_args -A "${_native_tools_platform}")
            unset(_native_tools_platform)
        endif ()
    endif ()
    # 多配置生成器必须显式指定构建配置，且用逐配置输出目录把 exe 钉回统一路径（单配置没有
    # 配置子目录，否则按图中路径找不到产物）。
    if (CMAKE_CONFIGURATION_TYPES)
        set(_native_tools_config "Release")
        set(_native_tools_config_args --config "${_native_tools_config}")
    else ()
        if (CMAKE_BUILD_TYPE)
            set(_native_tools_config "${CMAKE_BUILD_TYPE}")
        else ()
            set(_native_tools_config "Release")
        endif ()
        set(_native_tools_config_args "")
    endif ()
    set(_native_tools_output_dirs
            -DCMAKE_RUNTIME_OUTPUT_DIRECTORY=${AURORA_NATIVE_TOOLS_DIR}
            -DCMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG=${AURORA_NATIVE_TOOLS_DIR}
            -DCMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE=${AURORA_NATIVE_TOOLS_DIR}
            -DCMAKE_RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO=${AURORA_NATIVE_TOOLS_DIR}
            -DCMAKE_RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL=${AURORA_NATIVE_TOOLS_DIR})
    # Windows 宿主且非 Visual Studio：内层自动探测会选中 PATH 上的 LLVM clang++（无 MSVC
    # 环境时链接缺 winpthread.lib 直接挂），显式优先 MinGW gcc/g++——与仓库 ninja preset 同口径。
    # Visual Studio 生成器必须走自身 MSVC 工具链，不能把 gcc 传给 -G "Visual Studio ..."。
    set(_native_tools_compilers "")
    if (CMAKE_HOST_WIN32 AND NOT CMAKE_GENERATOR MATCHES "^Visual Studio")
        # NO_CMAKE_FIND_ROOT_PATH：Emscripten 工具链把 PROGRAM 搜索根限定在 emsdk 内，
        # 常规 find_program 搜不到 PATH 上的 MinGW（静默失败回退 clang++）。
        find_program(AURORA_NATIVE_GCC NAMES gcc NO_CMAKE_FIND_ROOT_PATH)
        find_program(AURORA_NATIVE_GXX NAMES g++ NO_CMAKE_FIND_ROOT_PATH)
        if (AURORA_NATIVE_GCC AND AURORA_NATIVE_GXX)
            set(_native_tools_compilers
                    -DCMAKE_C_COMPILER=${AURORA_NATIVE_GCC}
                    -DCMAKE_CXX_COMPILER=${AURORA_NATIVE_GXX})
        endif ()
    endif ()
    # 宿主子工程只产出两枚生成器：产物类目标、桌面后端与 lint/format 一律显式关掉。
    # 不钉死就会落到「依赖探测」默认值——宿主装了 OpenGL / Wayland 开发包时
    # AURORA_BACKEND_GLFW 自动打开，third_party/glfw 随即在 configure 期要求 pkg-config 的
    # wayland-client / wayland-cursor / wayland-egl 与 xkbcommon；只装 Emscripten 依赖的
    # 作业因此在跑到生成器之前就硬失败（与本次要编的东西无关，纯宿主环境差异）。
    # 产物类开关默认本就 OFF，这里一并写明使子项目形态完全确定、不随默认值策略变化。
    # 显式值优先于探测，故一次钉死；新增探测类开关时按同一口径在此补一条。
    set(_native_tools_toggles
            -DAURORA_BUILD_TESTS=OFF
            -DAURORA_BUILD_DEMOS=OFF
            -DAURORA_BUILD_DOCS=OFF
            -DAURORA_BUILD_FUZZ=OFF
            -DAURORA_BUILD_VERIFY_TOOLS=OFF
            -DAURORA_BUILD_INSPECTOR_SERVER=OFF
            -DAURORA_BACKEND_D3D11=OFF
            -DAURORA_BACKEND_GLFW=OFF
            -DAURORA_BACKEND_GPU_WGPU=OFF
            -DAURORA_BACKEND_X11=OFF
            -DAURORA_BACKEND_WAYLAND=OFF
            -DAURORA_BACKEND_WASM=OFF
            -DAURORA_ENABLE_AUDIO=OFF
            -DAURORA_ENABLE_WEBVIEW=OFF
            -DAURORA_ENABLE_IMAGE_JPEG=OFF
            -DAURORA_ENABLE_IMAGE_PNG=OFF
            -DAURORA_ENABLE_IMAGE_WEBP=OFF
            -DAURORA_ENABLE_NET_TLS_MBEDTLS=OFF
            -DAURORA_ENABLE_STORAGE_SQLITE=OFF
            -DAURORA_ENABLE_CCACHE=OFF
            -DAURORA_ENABLE_LLD=OFF
            -DAURORA_ENABLE_CLANG_TIDY=OFF
            -DAURORA_ENABLE_CLANG_FORMAT=OFF)
    execute_process(
            COMMAND ${CMAKE_COMMAND} -E env CC= CXX=
                    ${CMAKE_COMMAND}
                    -S "${AURORA_SOURCE_DIR}"
                    -B "${AURORA_NATIVE_TOOLS_DIR}"
                    # ⚠️ 参数值内不得嵌字面引号：CMake 仅剥离「整体包裹」的引号，
                    # `-DVAR="v"` 会把引号原样写进子进程 cache（曾致导出文件名拼成
                    # `freetype-config-"release".cmake` 非法路径）。生成器名含空格，
                    # 变量作独立 argv token 传入，由子 cmake 原生解析。
                    ${_native_tools_generator_args}
                    -DCMAKE_TOOLCHAIN_FILE=
                    -DCMAKE_BUILD_TYPE=${_native_tools_config}
                    ${_native_tools_output_dirs}
                    ${_native_tools_toggles}
                    ${_native_tools_compilers}
            RESULT_VARIABLE _native_tools_cfg
            OUTPUT_QUIET ERROR_VARIABLE _native_tools_err)
    if (NOT _native_tools_cfg EQUAL 0)
        aurora_error("host generator subproject configure failed (required to run build-time tools when cross-compiling): ${_native_tools_err}")
    endif ()
    add_custom_target(native_gen_tools ALL
            COMMAND ${CMAKE_COMMAND} --build "${AURORA_NATIVE_TOOLS_DIR}" ${_native_tools_config_args}
                    --target gen_error_codes --target gen_i18n
            BYPRODUCTS "${_gen_error_codes_exe}" "${_gen_i18n_exe}"
            COMMENT "Building host gen_error_codes / gen_i18n (native tools for cross-compiling)")
    set(AURORA_GEN_I18N_EXE "${_gen_i18n_exe}")
    unset(_native_tools_toggles)
    unset(_native_tools_generator_args)
    unset(_native_tools_output_dirs)
    unset(_native_tools_config_args)
    unset(_native_tools_config)
else ()
    set(_gen_error_codes_exe $<TARGET_FILE:gen_error_codes>)
    # 下游助手 aurora_i18n_generate()（cmake/AuroraI18n.cmake）按本变量取生成器，两分支同出口。
    set(AURORA_GEN_I18N_EXE $<TARGET_FILE:gen_i18n>)
endif ()
# ⚠️ aurora_api.json 不得列入 OUTPUT/DEPNDS：它是仓库内的已提交多段数据文件（widgets/enums/
# debug/…），而本命令只能产出 error_codes 单段。一旦声明为输出，`ninja -t clean`（cmake
# --build --clean-first）会先删掉它，gen_error_codes 再按「文件缺失=首次生成」从空对象重建，
# 其余段全部丢失、API 守门全红。列 gen.h/catalog 为输出即可（二者可由 errors.toml 完整再生）；
# api 文件的 merge 在命令执行时照常进行，完整重建走 aurora_api_json 目标。
# 生成器自身按 .clang-format 输出规范形态（长字符串字段折行、枚举注释、短访问器、slug 索引矩阵均与
# clang-format 固定点一致，无 clang-format 时重新生成也不会产生格式 diff）；这里仍保留一次 clang-format
# 作为兜底，确保生成模板日后改动偏离规范时仍与门禁同口径。
# ⚠️ 该步用 AURORA_CLANG_FORMAT_STYLE（`file:<源码树>/.clang-format` 的钉死形态）而不是裸
# `-style=file`：本步格式化的是**构建目录里的暂存文件**，裸形态从「该文件所在目录」上溯找配置，
# 构建目录位于仓库外时（`cmake -B <仓外目录>` / WSL 侧仓外构建树）就寻不到配置、**静默按内置
# LLVM 风格（2 空格 / 80 列）折完再拷进源码树**——内容一字未改却把 check_doc_comments 弄红
# （实测 26 条）并把 format-check 整文件判差。细则与两侧实测见 cmake/AuroraUtils.cmake。
# ⚠️ 这一步**必须**用 aurora_find_clang_format 而不是裸 find_program：把该选项当布尔的构建读不懂
# 本仓 `.clang-format` 的枚举取值（`BinPackParameters: BinPack`；门槛是迁移后的较新 patch 构建，
# 不是主版本号 ≥ 20，实测见 cmake/AuroraUtils.cmake 的探针注释），会
# `error: invalid boolean` + 退出码 1，把**依赖该生成物的每一个作业**（native / wasm / 各 toggles /
# install / coverage / asan）一起拖红。判不到可用版本时**告警跳过而不中断构建**：仓库内已提交的 gen.h
# 本就是格式化后的形态，生成器也已按同一规范输出，缺工具不该由它决定编译成败。
aurora_find_clang_format(_gen_error_codes_cf)
set(_gen_error_codes_fmt_cmds "")
if (_gen_error_codes_cf)
    set(_gen_error_codes_fmt_cmds
            COMMAND "${_gen_error_codes_cf}" "--style=${AURORA_CLANG_FORMAT_STYLE}" -i
            "${CMAKE_BINARY_DIR}/_gen_error_codes_stage/error_codes.gen.h")
else ()
    aurora_warn("no clang-format on PATH can parse the repo .clang-format (candidates: "
                "${AURORA_CLANG_FORMAT_CANDIDATES}): generate_error_codes will use the generator's "
                "preformatted output; the format-check gate stays disabled. Install a clang-format build "
                "that parses this repo .clang-format (apt.llvm.org llvm-22 snapshot; CI uses "
                "./.github/actions/setup-clang-format). Note >= 20 alone is not enough.")
endif ()
# 生成到 build 暂存区，再 copy_if_different 落源码树：CI 每次构建都会重跑本命令
# （gen_error_codes.exe 新于 ERROR_CATALOG.md），若生成器直接改写源码树里的 error_codes.gen.h，
# 即便内容一字不变 mtime 也会被抬——consumer PCH 先建、gen.h 后被重写，所有走 consumer PCH 的
# TU 报「modified since the precompiled header was built」（run 36544883331 的 windows-llvm 实测）。
# copy_if_different 在内容不变时零触碰（不抬 mtime、PCH 保持有效）；内容真变时落盘抬 mtime，
# PCH 编译的 depfile 含该头自然触发重建。两条路径都不重新引入下方注释所述的 ninja 依赖环。
set(_gen_error_codes_stage "${CMAKE_BINARY_DIR}/_gen_error_codes_stage")
file(MAKE_DIRECTORY "${_gen_error_codes_stage}")
add_custom_command(
        # ⚠️ error_codes.gen.h 有意「不」列为 OUTPUT：它是随仓库分发的引导副本（与 aurora_api.json
        # 同口径，见上方注释）。它同时是生成器 gen_error_codes 的「输入」——gen_error_codes.cpp 经
        # props_io.h -> json.h -> result.h -> error_codes.h 传递包含它。若把它登记为 OUTPUT，ninja 会看到
        # 「error_codes.gen.h(输出) -> gen_error_codes.exe(依赖) -> gen_error_codes.cpp.obj(包含 error_codes.gen.h)」
        # 的依赖环而直接报 build.ninja: dependency cycle（任何令 gen_error_codes.exe 重链/重编的改动都会触发，
        # 例如改动 aurora_json 源）。故生成物先落 build 暂存区（见上方 copy_if_different 注释），源码树内的
        # gen.h 仅在内容真变时被更新。
        OUTPUT ${AURORA_SOURCE_DIR}/codespec/ERROR_CATALOG.md
        COMMAND "${_gen_error_codes_exe}"
        "${AURORA_SOURCE_DIR}/codespec/errors.toml"
        "${_gen_error_codes_stage}/error_codes.gen.h"
        "${AURORA_SOURCE_DIR}/codespec/ERROR_CATALOG.md"
        "${AURORA_SOURCE_DIR}/aurora_api.json"
        ${_gen_error_codes_fmt_cmds}
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${_gen_error_codes_stage}/error_codes.gen.h"
                "${AURORA_SOURCE_DIR}/include/aurora/core/error_codes.gen.h"
        DEPENDS "${_gen_error_codes_exe}" ${AURORA_SOURCE_DIR}/codespec/errors.toml
        WORKING_DIRECTORY "${AURORA_SOURCE_DIR}"
        COMMENT "Regenerating error_codes.gen.h / ERROR_CATALOG.md / aurora_api.json from errors.toml"
        VERBATIM)
add_custom_target(generate_error_codes DEPENDS
        ${AURORA_SOURCE_DIR}/include/aurora/core/error_codes.gen.h
        ${AURORA_SOURCE_DIR}/codespec/ERROR_CATALOG.md)
if (_aurora_host_tools_required)
    # 生成命令依赖宿主 exe：先于 custom command 构建子项目产物。
    add_dependencies(generate_error_codes native_gen_tools)
endif ()
add_dependencies(aurora generate_error_codes)

# 工具：反射 aurora 公共 API 生成 aurora_api.json。
aurora_add_tool(gen_api_tools tools/gen/gen_api.cpp)

# 工具：色角色对比度审计矩阵（唯一取数口，供 check_theme_contrast 门禁消费）。
# 比值一律经库内 aurora::contrast_ratio 求出——门禁、测试、库三方各写一份 WCAG 公式正是本目标要
# 消灭的形态，故本目标自身不得含任何颜色数学。运行：cmake --build build --target gen_contrast_tools
aurora_add_tool(gen_contrast_tools tools/gen/gen_contrast.cpp)

# 工具：属性面「全量类型 × 三种生成风格」矩阵的生成器。产物是 codegen_matrix.inc——每格一个函数，
# 由 tests/integration/itest_codegen_matrix.cpp 直接 include 后随测试一起编译，故「产物可编译」
# 交给编译器判定，不比字符串。类型清单取 aurora_api.json（与 check_api_schema_sync 同源）。
# 运行：cmake --build build --target gen_codegen_matrix
aurora_add_tool(gen_codegen_matrix tools/gen/gen_codegen_matrix.cpp)
if (EMSCRIPTEN)
    # 本工具**在构建期运行**（custom command 里由 CMAKE_CROSSCOMPILING_EMULATOR = node 拉起），
    # 是仓内唯一一枚交叉构建下仍需读宿主文件的任务：入参是仓库里的 aurora_api.json，产物写进
    # 构建目录。Emscripten 默认 MEMFS 两样都办不到（ifstream 打不开宿主绝对路径，产物写进内存盘
    # 随即蒸发）——wasm 腿实测「cannot read .../aurora_api.json」。NODERAWFS 让 node 直接透传
    # 宿主文件系统，与测试 runner 同一口径（见 cmake/AuroraTests.cmake 的注）。
    # 走 NODERAWFS 就须自管堆（该形态产物默认堆不可增长，本工具要解析 200KB+ 的 API JSON 并
    # 发射上万行产物，默认 16MB 初始堆不够）。按 -pthread 分叉，与测试 runner 同一口径
    # （见 cmake/AuroraTests.cmake 的注）：单线程腿开 GROWTH；-pthread 腿定容 256MB——
    # 共享内存在线程运行期增长会触发上游引擎的内存边界缺陷，宁可一次给足。
    target_link_options(gen_codegen_matrix PRIVATE -sNODERAWFS=1)
    if (AURORA_ENABLE_WASM_PTHREADS)
        target_link_options(gen_codegen_matrix PRIVATE
                -sALLOW_MEMORY_GROWTH=0
                -sINITIAL_MEMORY=268435456)
    else ()
        target_link_options(gen_codegen_matrix PRIVATE -sALLOW_MEMORY_GROWTH=1)
    endif ()
endif ()

# 可复现生成：运行 gen_api_tools 直接写 aurora_api.json（跨平台，无需 shell 重定向）。
# gen_api_tools 全量重写时保留既有 error_codes/debug 段（见 gen_api.cpp）；
# 随后 gen_debug_api 以 codespec/debug_api.toml 为准重并 debug 段——单跑本目标即得完整文件，
# 无需再手动补跑 gen_debug_api_json（否则 test 门禁 check_api_schema_sync / itest 会红）。
# error_codes 段由 gen_api_tools 的链接依赖 aurora 触发 generate_error_codes 先行并入。
# 运行：cmake --build build --target aurora_api_json
add_custom_target(aurora_api_json
        COMMAND gen_api_tools "${AURORA_SOURCE_DIR}/aurora_api.json"
        COMMAND gen_debug_api "${AURORA_SOURCE_DIR}/codespec/debug_api.toml" "${AURORA_SOURCE_DIR}/aurora_api.json"
        WORKING_DIRECTORY "${AURORA_SOURCE_DIR}"
        COMMENT "Regenerating aurora_api.json from current public API (gen_api_tools) and merging debug section (gen_debug_api)"
        VERBATIM)
add_dependencies(aurora_api_json gen_api_tools gen_debug_api)

# 配套：调试能力 API 生成器。解析 codespec/debug_api.toml -> aurora_api.json 的 "debug" 段。
# 独立可执行文件，**不链接 aurora**（与 gen_error_codes 同构），JSON 经 aurora_json 静态库取符号。
# merge-only：保留其它段，只写 debug 段。运行：cmake --build build --target gen_debug_api_json
add_executable(gen_debug_api tools/gen/gen_debug_api.cpp)
target_link_libraries(gen_debug_api PRIVATE aurora_json)
target_include_directories(gen_debug_api PRIVATE
        ${AURORA_SOURCE_DIR}/tools/include)
set_target_properties(gen_debug_api PROPERTIES CXX_STANDARD 20)
# 项目统一告警（含 -Werror）：与 gen_error_codes 同口径（此前无告警旗标，补接共享函数）。
aurora_compiler_library_warnings(gen_debug_api)
# 静态链接 GCC runtime，与所有 aurora 工具一致（见 AuroraUtils.cmake）。
# 仅 MinGW 生效：clang-cl / MSVC 模式无 winpthread.lib，命中即链接失败。
if (MINGW)
    target_link_options(gen_debug_api PRIVATE
            -static-libgcc -static-libstdc++
            -Wl,-Bstatic -lwinpthread -Wl,-Bdynamic)
endif ()
add_custom_target(gen_debug_api_json
        COMMAND gen_debug_api "${AURORA_SOURCE_DIR}/codespec/debug_api.toml" "${AURORA_SOURCE_DIR}/aurora_api.json"
        WORKING_DIRECTORY "${AURORA_SOURCE_DIR}"
        COMMENT "Regenerating aurora_api.json 'debug' section from debug_api.toml (gen_debug_api)"
        VERBATIM)
add_dependencies(gen_debug_api_json gen_debug_api)

# i18n 消息目录生成器：词表 JSON -> 薄生成头（强类型 Id + 每 key 一枚具名形参构造函数）+
# AUM1 二进制词表（运行期由 MessageCatalog::load_binary 载入）。两种模式：
#   gen_i18n <out.hpp> <out.bin> <cpp-namespace> [--id-base N] <base.json> [locale.json...]
#   gen_i18n --emit-builtin <out.hpp> <builtin.json>
# 与 gen_error_codes 同构：**不链接 aurora**（JSON 容器经 aurora_json 静态库取符号），i18n 引擎与
# 复数判定表按**源文件**编入本目标——构建期校验调的就是运行期那个解析器，「构建期判不过的模板
# 不可能在运行期判得过」由构造保证，不靠两处实现保持同步。
# src/ 入搜索路径只为内部头 aurora/i18n/detail/message_engine.h（与无头单测同口径）。
add_executable(gen_i18n
        tools/gen/gen_i18n.cpp
        src/aurora/i18n/message_engine.cpp
        src/aurora/i18n/plural.cpp
        src/aurora/i18n/plural_rules.gen.cpp)
target_link_libraries(gen_i18n PRIVATE aurora_json)
target_include_directories(gen_i18n PRIVATE "${AURORA_SOURCE_DIR}/src")
set_target_properties(gen_i18n PROPERTIES CXX_STANDARD 20)
# 项目统一告警（含 -Werror）：与 gen_error_codes 同口径（此前无告警旗标，补接共享函数）。
aurora_compiler_library_warnings(gen_i18n)
# 静态链接 GCC runtime，与所有 aurora 工具一致（见 AuroraUtils.cmake）。
# 仅 MinGW 生效：clang-cl / MSVC 模式无 winpthread.lib，命中即链接失败。
if (MINGW)
    target_link_options(gen_i18n PRIVATE
            -static-libgcc -static-libstdc++
            -Wl,-Bstatic -lwinpthread -Wl,-Bdynamic)
endif ()

# 生成物顺序边（与上方 add_dependencies(aurora generate_error_codes) 同口径）：
# generate_error_codes 会 copy_if_different 把暂存区产物落回源码树的 error_codes.gen.h。
# 链接 aurora 的工具经 cmake_object_order_depends_target_aurora 间接带上该边，但下面两个
# 独立生成器只链接 aurora_json，object 链里没有 generate_error_codes；它们的 TU 仍经
# core/json.h -> core/result.h -> core/error_codes.h 传递包含 error_codes.gen.h。全量
# --parallel 下编译与覆写撞在同一窗口时，会读到正在改写的引导副本（CI 实测 file not found）。
# 显式补边把编译排到生成之后，与调度、clang-format 是否可探测无关。
# ⚠️ gen_error_codes / aurora_json 是生成链的前置，补了会成 build.ninja 依赖环，禁止列入。
add_dependencies(gen_debug_api generate_error_codes)
add_dependencies(gen_i18n generate_error_codes)
