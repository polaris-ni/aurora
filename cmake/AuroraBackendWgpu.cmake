# ============================================================
# AuroraBackendWgpu.cmake — wgpu-native GPU RHI 后端装配（由 AuroraBackends.cmake 在原有位置 include）
# ------------------------------------------------------------
# include() 不创建新作用域：父模块的变量、函数与目标在此直接可见；
# 本文件的内容按原顺序整段拆出，include 顺序即原定义顺序。
# ============================================================

# ---- GPU WGPU（wgpu-native RHI 后端，跨平台 GPU 主力：Vulkan/D3D12/Metal/GL 自动选择；默认 OFF） ----
# 依赖来源：仓库内置 third_party/wgpu-native（Rust，gfx-rs v29.0.1.1，源码保持上游原样、
# 不做本地修改）经 cargo 构建为静态库（staticlib）链接——对齐「静态交付、消费者无额外 DLL」
# 口径。与 freetype/harfbuzz 的差异：Rust crate 依赖图按平台/工具链三元组而异，**不做
# cargo vendor 入库**，首次构建由 cargo 在线自 crates.io 拉取（国内可配 rsproxy 镜像，见
# codespec/BUILD_OPTIONS.md）；拉取成功后 cargo 本地缓存即支持断网增量构建。
# 构建机前提：rustup 工具链（host 三元组须与 C++ 编译器 ABI 一致：MinGW↔windows-gnu、
# MSVC↔windows-msvc、Linux↔gnu），缺失或不匹配时 configure 阶段 FATAL 并给出安装指引。
# 默认值刻意保持 OFF（不做依赖探测自动开）：cargo 源码构建要在线拉 crates.io 依赖图、
# 冷构建数分钟，且要求 rustup 工具链的 host 三元组与 C++ 编译器 ABI 一致——「装了 Rust 就
# 自动跑一遍 cargo 构建」对任何一台机器都是意外成本。需要时显式 -D 打开。
aurora_option(AURORA_BACKEND_GPU_WGPU "Build wgpu-native GPU RHI backend (WgpuRhi; requires Rust toolchain)"
        OFF REASON "kept off: cargo source build is expensive, enable explicitly")
if (AURORA_BACKEND_GPU_WGPU)
    set(_wgpu_src "${CMAKE_CURRENT_SOURCE_DIR}/third_party/wgpu-native")
    if (NOT EXISTS "${_wgpu_src}/Cargo.toml" OR NOT EXISTS "${_wgpu_src}/ffi/wgpu.h"
            OR NOT EXISTS "${_wgpu_src}/ffi/webgpu-headers/webgpu.h")
        aurora_error("AURORA_BACKEND_GPU_WGPU=ON but third_party/wgpu-native sources are missing"
                " (expected Cargo.toml, ffi/wgpu.h and ffi/webgpu-headers/webgpu.h; the webgpu-headers"
                " submodule must be populated: git submodule update --init under third_party/wgpu-native).")
    endif ()

    # Rust 工具链探测：cargo 必须存在（rustup 安装）。
    find_program(AURORA_CARGO_EXECUTABLE cargo)
    if (NOT AURORA_CARGO_EXECUTABLE)
        if (WIN32)
            aurora_error("AURORA_BACKEND_GPU_WGPU=ON but 'cargo' was not found on PATH."
                    " Install the Rust toolchain first, e.g.: winget install --id Rustlang.Rustup -e;"
                    " then a toolchain whose host triple matches the C++ ABI - on Windows with MinGW:"
                    " rustup toolchain install stable-x86_64-pc-windows-gnu"
                    " && rustup default stable-x86_64-pc-windows-gnu.")
        else ()
            aurora_error("AURORA_BACKEND_GPU_WGPU=ON but 'cargo' was not found on PATH."
                    " Install the Rust toolchain first, e.g.:"
                    " curl --proto '=https' --tlsv1.2 -sSf https://sh.rustup.rs | sh -s -- -y;"
                    " then make sure ~/.cargo/bin is on PATH.")
        endif ()
    endif ()

    # host 三元组 + 完整工具链 id 探测（在 wgpu-native 目录之外执行，避开上游
    # rust-toolchain.toml 钉版触发的一次性工具链下载）。⚠️ 不能用裸 "stable" 覆盖
    # RUSTUP_TOOLCHAIN——rustup 对通道别名按「通道+宿主启发」解析（可能命中非默认宿主
    # 的损坏工具链）；必须注入 active toolchain 的完整 id（如 stable-x86_64-pc-windows-gnu）。
    find_program(AURORA_RUSTUP_EXECUTABLE rustup)
    if (AURORA_RUSTUP_EXECUTABLE)
        execute_process(COMMAND "${AURORA_RUSTUP_EXECUTABLE}" show active-toolchain
                WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                OUTPUT_VARIABLE _rust_active OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        string(REGEX MATCH "^[^ \t]+" AURORA_RUST_TOOLCHAIN_ID "${_rust_active}")
    endif ()
    # host 三元组探测：用 `rustc -vV` 而非 `cargo rustc -vV`——后者是「编译」子命令，
    # 在无 Cargo.toml 的目录（仓库根）直接报错。同样在 wgpu-native 之外执行，避开钉版文件。
    find_program(AURORA_RUSTC_EXECUTABLE rustc)
    if (NOT AURORA_RUSTC_EXECUTABLE)
        aurora_error("AURORA_BACKEND_GPU_WGPU=ON but 'rustc' was not found on PATH"
                " (rustup's cargo found without rustc is abnormal - try: rustup self update).")
    endif ()
    execute_process(COMMAND "${AURORA_RUSTC_EXECUTABLE}" -vV
            OUTPUT_VARIABLE _rust_vv OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    string(REGEX MATCH "host: ([A-Za-z0-9_.-]+)" _rust_host_match "${_rust_vv}")
    set(AURORA_RUST_HOST_TRIPLE "${CMAKE_MATCH_1}")
    if (NOT AURORA_RUST_HOST_TRIPLE)
        aurora_error("AURORA_BACKEND_GPU_WGPU=ON but the Rust host triple could not be determined"
                " ('cargo rustc -vV' failed - the default toolchain may be corrupted;"
                " repair with: rustup toolchain install stable && rustup default stable).")
    endif ()
    # C++ 编译器实际 target 三元组探测：ABI 守卫必须按「编译器真正产出的目标」判定，
    # 不能只看 MSVC 变量——clang++ 在 Windows 上驱动名为 GNU 风格（MSVC 变量为假），
    # 默认 target 却是 x86_64-pc-windows-msvc（CMAKE_CXX_SIMULATE_ID 为 MSVC），
    # 仅凭 MSVC 变量会放行 windows-gnu 的 Rust 库，链接期才报 _Unwind_* 未定义。
    # cl.exe / clang-cl 不认 -dumpmachine，按 MSVC / SIMULATE_ID 兜底。
    set(_cxx_target_triple "")
    if (NOT MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "^(Clang|GNU|AppleClang)$")
        execute_process(COMMAND "${CMAKE_CXX_COMPILER}" -dumpmachine
                OUTPUT_VARIABLE _cxx_target_triple OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    endif ()
    if (NOT _cxx_target_triple AND (MSVC OR CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC"))
        set(_cxx_target_triple "x86_64-pc-windows-msvc")
    endif ()
    # C++ ABI 族：msvc / gnu / other。Windows 上按 target 精确判；拿不到 target 时按
    # MSVC 变量兜底（不放宽——宁可 FATAL 给修复命令，也不放到链接期失败）。
    set(_cxx_abi_family "other")
    if (_cxx_target_triple MATCHES "-windows-msvc$")
        set(_cxx_abi_family "msvc")
    elseif (_cxx_target_triple MATCHES "(-windows-gnu|-mingw32|-mingw64)$")
        set(_cxx_abi_family "gnu")
    elseif (WIN32 AND CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
        set(_cxx_abi_family "msvc")
    elseif (WIN32 AND NOT MSVC)
        set(_cxx_abi_family "gnu")
    endif ()

    # ABI 守卫：Windows 上 Rust host 与 C++ 编译器实际 target 必须同族（静态库跨 ABI
    # 不可链接）。诊断文案带出 C++ target，便于区分 clang++ / cl.exe / g++ 三种来源。
    if (WIN32 AND _cxx_abi_family STREQUAL "msvc"
            AND NOT AURORA_RUST_HOST_TRIPLE MATCHES "-windows-msvc$")
        aurora_error("AURORA_BACKEND_GPU_WGPU: C++ compiler target '${_cxx_target_triple}' is MSVC-family but the active Rust toolchain host is '${AURORA_RUST_HOST_TRIPLE}' (ABI-incompatible static libs). Fix with: rustup default stable-x86_64-pc-windows-msvc.")
    endif ()
    if (WIN32 AND _cxx_abi_family STREQUAL "gnu"
            AND NOT AURORA_RUST_HOST_TRIPLE MATCHES "-windows-gnu$")
        aurora_error("AURORA_BACKEND_GPU_WGPU: C++ compiler target '${_cxx_target_triple}' is GNU/MinGW-family but the active Rust toolchain host is '${AURORA_RUST_HOST_TRIPLE}' (ABI-incompatible static libs). Install & select the gnu host: rustup toolchain install stable-x86_64-pc-windows-gnu && rustup default stable-x86_64-pc-windows-gnu.")
    endif ()
    if (UNIX AND NOT APPLE AND NOT CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC"
            AND NOT AURORA_RUST_HOST_TRIPLE MATCHES "-linux-(gnu|musl)$")
        aurora_error("AURORA_BACKEND_GPU_WGPU: C++ compiler is GNU (Linux) but the default Rust toolchain is"
                " '${AURORA_RUST_HOST_TRIPLE}' (ABI-incompatible static libs). Expecting a"
                " *-linux-gnu (or explicitly *-linux-musl) host; fix with:"
                " rustup toolchain install stable-<triple> && rustup default stable-<triple>.")
    endif ()

    # libclang 探测：wgpu-native 的 build.rs 经 bindgen 从 webgpu.h 生成 FFI 头，构建期硬
    # 依赖 libclang 共享库。
    # ⚠️ 本文件**不得出现任何本机安装路径**（盘符 / 用户目录一律禁止写死——换机即失效、
    # 且污染他人构建）。定位按「显式传入优先、自动探测兜底」四级：
    #   1) -DAURORA_LIBCLANG_DIR=<目录>：显式旋钮（与 AURORA_LLD_DIR 同口径，推荐）
    #   2) 环境变量 LIBCLANG_PATH：bindgen/LLVM 生态标准变量
    #   3) PATH 上的 clang 可执行旁目录
    #   4) 平台通用默认位（相对量，不含盘符）：Windows 查 LLVM 安装器写入的注册表键与
    #      %ProgramFiles%；类 Unix 查 /usr/lib/llvm-*
    set(AURORA_LIBCLANG_DIR "" CACHE PATH "Directory containing libclang (set explicitly when it is not on PATH)")
    set(_wgpu_libclang_dir "")
    set(_wgpu_libclang_explicit FALSE)
    if (AURORA_LIBCLANG_DIR)
        set(_wgpu_libclang_dir "${AURORA_LIBCLANG_DIR}")
        set(_wgpu_libclang_explicit TRUE)
    elseif (DEFINED ENV{LIBCLANG_PATH} AND NOT "$ENV{LIBCLANG_PATH}" STREQUAL "")
        set(_wgpu_libclang_dir "$ENV{LIBCLANG_PATH}")
        set(_wgpu_libclang_explicit TRUE)
    endif ()
    # 显式传入即按契约校验：路径写错时立刻失败，而不是等到 cargo/bindgen 阶段报无头绪的错。
    if (_wgpu_libclang_explicit AND NOT EXISTS "${_wgpu_libclang_dir}")
        aurora_error("AURORA_BACKEND_GPU_WGPU: the libclang directory '${_wgpu_libclang_dir}' does not exist"
                " (passed via -DAURORA_LIBCLANG_DIR or the LIBCLANG_PATH environment variable).")
    endif ()
    if (NOT _wgpu_libclang_dir)
        find_program(AURORA_CLANG_EXECUTABLE clang)
        if (AURORA_CLANG_EXECUTABLE)
            get_filename_component(_wgpu_libclang_dir "${AURORA_CLANG_EXECUTABLE}" DIRECTORY)
            # clang 旁目录不一定带 libclang 共享库：Ubuntu 的 clang 驱动在 /usr/bin，而
            # libclang 在 /usr/lib/llvm-*/lib（Windows 的 LLVM 发行则两者同在 bin/）。
            # 探到即验货，无共享库时清空继续走下面的通用默认位，否则 bindgen 会在
            # cargo 阶段才报「Unable to find libclang」，与 configure 的成功假象相悖。
            file(GLOB _wgpu_clang_side_libs "${_wgpu_libclang_dir}/libclang*.so*"
                    "${_wgpu_libclang_dir}/libclang*.dylib" "${_wgpu_libclang_dir}/libclang.dll")
            if (NOT _wgpu_clang_side_libs)
                set(_wgpu_libclang_dir "")
            endif ()
        endif ()
    endif ()
    if (NOT _wgpu_libclang_dir AND WIN32)
        # 注册表键由 LLVM 官方安装器写入；ProgramFiles/ProgramW6432 双查覆盖 32 位 CMake
        # 跑在 64 位系统时的变量差异。两者都是相对量，不含盘符。
        foreach (_cand "[HKEY_LOCAL_MACHINE\\SOFTWARE\\LLVM\\LLVM;]"
                "$ENV{ProgramFiles}/LLVM/bin" "$ENV{ProgramW6432}/LLVM/bin")
            if (_cand AND EXISTS "${_cand}/libclang.dll")
                set(_wgpu_libclang_dir "${_cand}")
                break ()
            endif ()
        endforeach ()
    endif ()
    if (NOT _wgpu_libclang_dir AND UNIX)
        # Ubuntu/Debian 的 libclang 实际文件名为 libclang-XX.so(.1)，dev 包装为
        # /usr/lib/llvm-XX/lib/libclang.so 符号链接——多模式 GLOB 后按版本号取最高
        # （字典序会把 llvm-9 排在 llvm-19 前）。
        file(GLOB _wgpu_libclang_cands "/usr/lib/llvm-*/lib/libclang.so*" "/usr/lib/*/libclang*.so*"
                "/usr/lib/libclang*.so*")
        set(_wgpu_libclang_so "")
        set(_wgpu_libclang_ver "0")
        foreach (_cand IN LISTS _wgpu_libclang_cands)
            set(_cand_ver "0")
            if (_cand MATCHES "libclang-([0-9]+(\\.[0-9]+)*)\\.so")
                set(_cand_ver "${CMAKE_MATCH_1}")
            elseif (_cand MATCHES "llvm-([0-9]+)")
                set(_cand_ver "${CMAKE_MATCH_1}")
            endif ()
            if (_wgpu_libclang_so STREQUAL "" OR _cand_ver VERSION_GREATER _wgpu_libclang_ver)
                set(_wgpu_libclang_so "${_cand}")
                set(_wgpu_libclang_ver "${_cand_ver}")
            endif ()
        endforeach ()
        if (_wgpu_libclang_so)
            get_filename_component(_wgpu_libclang_dir "${_wgpu_libclang_so}" DIRECTORY)
        endif ()
    endif ()
    if (NOT _wgpu_libclang_dir)
        aurora_error("AURORA_BACKEND_GPU_WGPU=ON but no libclang shared library was found (required by"
                " wgpu-native's bindgen build script). Pass its directory explicitly:"
                " -DAURORA_LIBCLANG_DIR=<LLVM bin directory>, or set the LIBCLANG_PATH"
                " environment variable; putting clang on PATH lets this module probe for it.")
    endif ()

    # cargo 构建：--target 显式指定 host 三元组，产物路径确定为 target/<triple>/release，
    # 不受「有无 --target」的目录布局差异影响。产物名按平台：gnu/类 Unix 为
    # libwgpu_native.a，MSVC 为 wgpu_native.lib。产物拷贝进 build 目录供 IMPORTED 引用
    # （cargo target 树本身不入库，见 .gitignore）。
    # 产物名由 Rust target 决定（cargo 对 windows-msvc 产 .lib、其余产 .a），
    # 与 C++ 编译器族无关——不能用 MSVC 变量判定，否则 clang++ 场景取错文件名。
    if (AURORA_RUST_HOST_TRIPLE MATCHES "-windows-msvc$")
        set(_wgpu_staticlib_name "wgpu_native.lib")
    else ()
        set(_wgpu_staticlib_name "libwgpu_native.a")
    endif ()
    set(_wgpu_artifact "${_wgpu_src}/target/${AURORA_RUST_HOST_TRIPLE}/release/${_wgpu_staticlib_name}")
    set(_wgpu_out "${CMAKE_BINARY_DIR}/wgpu-native/${_wgpu_staticlib_name}")
    # 上游冻结源码：configure 期 GLOB 一次即可（本仓库不编辑 .rs 文件）。
    file(GLOB _wgpu_rs_sources "${_wgpu_src}/src/*.rs" "${_wgpu_src}/build.rs")
    # 注入的环境：LIBCLANG_PATH 指向探测到的 libclang 目录；有 rustup 时以 active
    # toolchain 完整 id 覆盖上游 rust-toolchain.toml 的 1.93 一次性钉版（纯 cargo 安装
    # 无 rustup 时该文件本就不生效，不注入）。add_custom_command 无 ENVIRONMENT 参数，
    # 经 cmake -E env 注入。
    set(_wgpu_env "LIBCLANG_PATH=${_wgpu_libclang_dir}")
    if (AURORA_RUST_TOOLCHAIN_ID)
        list(APPEND _wgpu_env "RUSTUP_TOOLCHAIN=${AURORA_RUST_TOOLCHAIN_ID}")
    endif ()
    add_custom_command(OUTPUT "${_wgpu_out}"
            COMMAND "${CMAKE_COMMAND}" -E env ${_wgpu_env}
            "${AURORA_CARGO_EXECUTABLE}" build --release --target "${AURORA_RUST_HOST_TRIPLE}"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_wgpu_artifact}" "${_wgpu_out}"
            DEPENDS "${_wgpu_src}/Cargo.toml" "${_wgpu_src}/Cargo.lock"
            "${_wgpu_src}/ffi/wgpu.h" "${_wgpu_src}/ffi/webgpu-headers/webgpu.h"
            ${_wgpu_rs_sources}
            WORKING_DIRECTORY "${_wgpu_src}"
            VERBATIM
            COMMENT "cargo build --release wgpu-native (${AURORA_RUST_HOST_TRIPLE})")
    add_custom_target(wgpu_native_build DEPENDS "${_wgpu_out}")

    add_library(wgpu_native STATIC IMPORTED GLOBAL)
    set_target_properties(wgpu_native PROPERTIES
            IMPORTED_LOCATION "${_wgpu_out}"
            IMPORTED_NO_SONAME TRUE)
    add_dependencies(wgpu_native wgpu_native_build)

    aurora_define_feature(AURORA_BACKEND_GPU_WGPU EXPORT)
    # wgpu.h / webgpu.h 只给库内实现 TU（wgpu_rhi.*）用——公共头 pimpl 隔离，不外泄三方头。
    target_include_directories(aurora PRIVATE "${_wgpu_src}/ffi" "${_wgpu_src}/ffi/webgpu-headers")
    # Rust staticlib 的系统库依赖：windows crate 族引入的 WinAPI 库 + 运行时；
    # Linux 侧 Vulkan/EGL 均运行期 dlopen（ash/khronos-egl dynamic feature），仅需
    # dl/pthread/m（Rust std 的 libm 符号，缺则 pow/fmod 未定义）。
    if (WIN32)
        target_link_libraries(aurora PUBLIC wgpu_native ws2_32 userenv bcrypt advapi32 oleaut32 ntdll)
    elseif (APPLE)
        # wgpu-native 的 Metal 后端（metal-rs）把框架依赖经 Rust 链接元数据带入静态库，
        # C++ 侧链静态库时必须显式补 -framework 标志，否则 MTLCopyAllDevices 等 Metal 符号
        # 在最终链接期 undefined。下列为 Metal 后端在 macOS 上的既定系统框架集。
        target_link_libraries(aurora PUBLIC wgpu_native
                "-framework Metal" "-framework Foundation" "-framework QuartzCore"
                "-framework CoreFoundation" "-framework IOKit" "-framework Security"
                "-framework SystemConfiguration" "-framework CoreGraphics")
    elseif (UNIX)
        target_link_libraries(aurora PUBLIC wgpu_native ${CMAKE_DL_LIBS} pthread m)
    else ()
        target_link_libraries(aurora PUBLIC wgpu_native)
    endif ()
    aurora_log("wgpu GPU RHI enabled (wgpu-native source build, host=${AURORA_RUST_HOST_TRIPLE},"
            " libclang=${_wgpu_libclang_dir})")
endif ()
