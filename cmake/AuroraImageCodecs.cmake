# AuroraImageCodecs.cmake
# ---------------------------------------------------------------------------
# 统一图片编解码 API 的外部编解码器接入。
#
# 注册表内核（src/aurora/image/{registry,api}.cpp）与基础编解码器
# （stb/bmp/svg/png-write，GLOB 自动收集）始终构建；本模块仅负责
# 「外部库编解码器」：libjpeg-turbo (JPEG)、libwebp (WebP)、wuffs (PNG/GIF)。
#
# 三个开关的默认值按依赖探测取（见下方声明处），不再是「一律 OFF」。
# 启用任一开关时，对应 third_party 源码被编译为 OBJECT 库并链接进 aurora；
# 各 codec .cpp（src/aurora/image/codecs/*_codec.cpp）内部以
# `#ifdef AURORA_ENABLE_IMAGE_*` 包裹，OFF 时该 TU 为空，不会引入悬空引用。
# ---------------------------------------------------------------------------

# 三个开关的默认值按**依赖探测**取：对应 third_party 源码在库即默认开（编解码能力是
# 图片加载的语义完整性件，不该默认缺席），缺源码即默认关并把缺失项写进日志。
# 显式 -D 仍优先；开关打开后的既有装配与硬失败一字不动。
set(_aurora_jpeg_default OFF)
set(_aurora_jpeg_reason "third_party/libjpeg-turbo sources missing")
if (EXISTS "${AURORA_SOURCE_DIR}/third_party/libjpeg-turbo/src/jconfig.h.in")
    set(_aurora_jpeg_default ON)
    set(_aurora_jpeg_reason "third_party/libjpeg-turbo sources present")
endif ()
aurora_option(AURORA_ENABLE_IMAGE_JPEG "Build JPEG codec via libjpeg-turbo"
        ${_aurora_jpeg_default} REASON "${_aurora_jpeg_reason}")
unset(_aurora_jpeg_default)
unset(_aurora_jpeg_reason)

set(_aurora_webp_default OFF)
set(_aurora_webp_reason "third_party/libwebp sources missing")
if (EXISTS "${AURORA_SOURCE_DIR}/third_party/libwebp/src" AND EXISTS "${AURORA_SOURCE_DIR}/third_party/libwebp/sharpyuv")
    set(_aurora_webp_default ON)
    set(_aurora_webp_reason "third_party/libwebp sources present")
endif ()
aurora_option(AURORA_ENABLE_IMAGE_WEBP "Build WebP codec via libwebp"
        ${_aurora_webp_default} REASON "${_aurora_webp_reason}")
unset(_aurora_webp_default)
unset(_aurora_webp_reason)

set(_aurora_png_default OFF)
set(_aurora_png_reason "third_party/wuffs sources missing")
if (EXISTS "${AURORA_SOURCE_DIR}/third_party/wuffs/release/c/wuffs-v0.3.c")
    set(_aurora_png_default ON)
    set(_aurora_png_reason "third_party/wuffs sources present")
endif ()
aurora_option(AURORA_ENABLE_IMAGE_PNG "Build PNG/GIF codec via wuffs"
        ${_aurora_png_default} REASON "${_aurora_png_reason}")
unset(_aurora_png_default)
unset(_aurora_png_reason)

# ---------------------------------------------------------------------------
# JPEG (libjpeg-turbo)
# 注意：libjpeg-turbo 的 CMakeLists.txt 显式禁止 add_subdirectory，故从源码
# 直接编译为 OBJECT 库，并生成 jconfig.h。
# ---------------------------------------------------------------------------
if (AURORA_ENABLE_IMAGE_JPEG)
    # PRIVATE 注入且不导出：编解码能力属库内部，消费者与安装后口径一致（无该宏）。
    aurora_define_feature(AURORA_ENABLE_IMAGE_JPEG SCOPE PRIVATE)

    set(_JPEG_SRC ${AURORA_SOURCE_DIR}/third_party/libjpeg-turbo)
    # jpeg_turbo_codec.cpp 以 <jpeglib.h> 引用 libjpeg-turbo 头，需要把其 src 目录
    # 加入 aurora 目标的私有 include 路径（jconfig.h/jconfigint.h/jversion.h 由上方
    # configure_file 生成到 gen/jpeg，同样需加入）。
    target_include_directories(aurora PRIVATE
            ${_JPEG_SRC}/src
            ${CMAKE_BINARY_DIR}/gen/jpeg)
    # MSVC 的 /EHsc 内含 /EHs，其文档化语义是「假设 extern "C" 函数不抛异常」。JPEG 解码
    # 错误恢复回调（error_exit）正是在 libjpeg 的 extern "C" 帧里抛出 C++ 异常：/O2 下
    # 优化器落实该假设后，异常会绕过 decode()/encode() 的 catch 直接终止进程（Debug 的
    # /Od 侥幸可用，/O2 实锤 abort）。该 TU 单独改 /EHa（异步模型，允许异常穿越
    # extern "C" 帧，最小复现实验确认 /O2 下 catch 恢复正常）；GCC/Clang 无此假设，不动。
    # clang-cl（Clang + MSVC 前端）同样吃 /EHsc：其对 /EHc 的落实比 MSVC 激进——MSVC 下
    # 该假设仅作用于优化器，clang-cl（实测 23.1.6）把 extern "C" 帧按 noexcept 区域处理，
    # 异常穿越时跳过本该匹配的 catch 直接外逸（实测 5 个图像测试报 unexpected non-standard
    # exception；最小复现：两 TU + extern "C" 中间帧，/EHsc 终止、/EHa 恢复），Debug /Od
    # 亦不复存在侥幸。故门控取「MSVC 前端」而非仅 MSVC 编译器。
    if (MSVC OR (CMAKE_CXX_COMPILER_ID STREQUAL "Clang"
                 AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC"))
        # 该 TU 用 /EHa 而目标 PCH 按 /EHsc 预编，二者并存会报 C4652（选项与预编译头不一致），
        # /WX 下即成 C2220；跳过本 TU 的 PCH 即可结构性消除（少一次伞头预编，单 TU 代价可忽略）。
        # 命令行提示 D9025（/EHs 被 /EHa 重写）仍会出现：/wd 只接受 C 告警号（9025 被判无效、
        # 回落 5999），无抑制手段；它是驱动层提示而非编译告警，/WX 不会将其升为错误。
        set_source_files_properties(
                "${AURORA_SOURCE_DIR}/src/aurora/image/codecs/jpeg_turbo_codec.cpp"
                PROPERTIES COMPILE_OPTIONS "/EHa"
                SKIP_PRECOMPILE_HEADERS ON)
    endif ()
    # 由模板生成 jconfig.h / jconfigint.h（MinGW/Windows 默认值）。
    # 仅编译 src/*.c（不含 simd/），故 WITH_SIMD / 算术编码一律关闭；
    # 下方临时设置与模板占位同名的变量供 @ONLY 替换，#cmakedefine 行在无对应变量时
    # 自动展开为 #undef。生成后立即 unset，避免污染外层作用域。
    # JPEG_LIB_VERSION=80 对应 libjpeg v8 ABI（libjpeg-turbo 默认）。
    set(JPEG_LIB_VERSION "80")
    set(VERSION "3.2.1")
    set(LIBJPEG_TURBO_VERSION_NUMBER "3020001")
    set(COPYRIGHT_YEAR "2026")
    set(BUILD "")
    set(HIDDEN "")
    set(INLINE "inline")
    set(THREAD_LOCAL "__thread")
    set(SIZE_T "${CMAKE_SIZEOF_VOID_P}")
    set(SIMD_ARCHITECTURE "0")
    configure_file(
            ${_JPEG_SRC}/src/jconfig.h.in
            ${CMAKE_BINARY_DIR}/gen/jpeg/jconfig.h
            @ONLY)
    configure_file(
            ${_JPEG_SRC}/src/jconfigint.h.in
            ${CMAKE_BINARY_DIR}/gen/jpeg/jconfigint.h
            @ONLY)
    configure_file(
            ${_JPEG_SRC}/src/jversion.h.in
            ${CMAKE_BINARY_DIR}/gen/jpeg/jversion.h
            @ONLY)
    unset(JPEG_LIB_VERSION)
    unset(VERSION)
    unset(LIBJPEG_TURBO_VERSION_NUMBER)
    unset(COPYRIGHT_YEAR)
    unset(BUILD)
    unset(HIDDEN)
    unset(INLINE)
    unset(THREAD_LOCAL)
    unset(SIZE_T)
    unset(SIMD_ARCHITECTURE)
    # Multi-precision sources compile through upstream src/wrapper/*-8/12/16.c shims
    # (they #define BITS_IN_JSAMPLE before including the real .c). jmorecfg.h defines
    # C_LOSSLESS_SUPPORTED / D_LOSSLESS_SUPPORTED unconditionally, so jcinit.c /
    # jdmaster.c reference the 12-bit and 16-bit variants too; all three precisions
    # must be present. Drop tool-only rd*/wr* I/O shims plus the arithmetic-coding
    # modules (jaricom/jcarith/jdarith), which are disabled in the generated jconfig.h
    # (C_ARITH_CODING_SUPPORTED / D_ARITH_CODING_SUPPORTED undefined) and whose call
    # sites are #ifdef-guarded. This trims the codec OBJECT library to the Huffman
    # read+write paths used by jpeg_turbo_codec.cpp.
    set(_JPEG_WRAP ${_JPEG_SRC}/src/wrapper)
    file(GLOB _JPEG_WRAP_SRCS
            ${_JPEG_WRAP}/*-8.c ${_JPEG_WRAP}/*-12.c ${_JPEG_WRAP}/*-16.c)
    list(FILTER _JPEG_WRAP_SRCS EXCLUDE REGEX
            "/(rdppm|wrppm|rdpng|wrpng|wrgif|rdcolmap)-")
    # Single-precision (8-bit) library sources have no multi-precision wrapper and are
    # compiled directly.  (src/ also contains turbojpeg / cjpeg / djpeg / jpegtran /
    # example / test sources, which are intentionally NOT part of the library.)
    add_library(aurora_jpeg OBJECT
            ${_JPEG_WRAP_SRCS}
            ${_JPEG_SRC}/src/jcapimin.c
            ${_JPEG_SRC}/src/jchuff.c ${_JPEG_SRC}/src/jcicc.c ${_JPEG_SRC}/src/jcinit.c
            ${_JPEG_SRC}/src/jclhuff.c
            ${_JPEG_SRC}/src/jcmarker.c ${_JPEG_SRC}/src/jcmaster.c ${_JPEG_SRC}/src/jcomapi.c
            ${_JPEG_SRC}/src/jcparam.c ${_JPEG_SRC}/src/jcphuff.c
            ${_JPEG_SRC}/src/jctrans.c ${_JPEG_SRC}/src/jdapimin.c
            ${_JPEG_SRC}/src/jdatadst.c ${_JPEG_SRC}/src/jdatasrc.c
            ${_JPEG_SRC}/src/jdhuff.c ${_JPEG_SRC}/src/jdicc.c ${_JPEG_SRC}/src/jdinput.c
            ${_JPEG_SRC}/src/jdlhuff.c
            ${_JPEG_SRC}/src/jdmarker.c ${_JPEG_SRC}/src/jdmaster.c
            ${_JPEG_SRC}/src/jdphuff.c
            ${_JPEG_SRC}/src/jdtrans.c ${_JPEG_SRC}/src/jerror.c ${_JPEG_SRC}/src/jfdctflt.c
            ${_JPEG_SRC}/src/jmemmgr.c ${_JPEG_SRC}/src/jmemnobs.c ${_JPEG_SRC}/src/jpeg_nbits.c)
    target_include_directories(aurora_jpeg PRIVATE
            ${_JPEG_SRC}/src
            ${CMAKE_BINARY_DIR}/gen/jpeg)
    # 抑制第三方源码告警（不参与项目 -Wall/-Wextra/-Wpedantic）；编译器旗标归拢到
    # cmake/AuroraCompiler.cmake。MSVC 不识别 GCC 的 -Wno-*（D8021/D9002），仅用 /w 全局静默。
    aurora_compiler_suppress_third_party_warnings(aurora_jpeg -Wno-implicit-function-declaration)
    target_link_libraries(aurora PRIVATE aurora_jpeg)
endif ()

# ---------------------------------------------------------------------------
# WebP (libwebp)
# ---------------------------------------------------------------------------
if (AURORA_ENABLE_IMAGE_WEBP)
    # PRIVATE 注入且不导出：编解码能力属库内部，消费者与安装后口径一致（无该宏）。
    aurora_define_feature(AURORA_ENABLE_IMAGE_WEBP SCOPE PRIVATE)
    set(_WEBP_SRC ${AURORA_SOURCE_DIR}/third_party/libwebp)
    file(GLOB_RECURSE _WEBP_C ${_WEBP_SRC}/src/*.c)
    # libwebp's enc layer references the SharpYUV RGB->YUV helpers unconditionally
    # (SharpYuvInit / SharpYuvConvert / SharpYuvGetConversionMatrix). Those live in
    # the top-level sharpyuv/ directory, which is NOT under src/, so the GLOB above
    # misses them and the link fails with undefined SharpYuv*. Keep both SIMD
    # dispatchers: their WEBP_USE_* guards select optimized code or no-op stubs
    # for each compiler target, including both slices of a universal build.
    # Dropping sharpyuv_neon.c leaves InitSharpYuvNEON undefined on ARM64, where
    # cpu.h enables NEON and the dispatcher omits the C fallback by default.
    file(GLOB _WEBP_SHARPYUV ${_WEBP_SRC}/sharpyuv/*.c)
    list(APPEND _WEBP_C ${_WEBP_SHARPYUV})
    # 裁剪未使用的文件与空架构桩：
    # - webp_codec.cpp 只用 decode/encode/demux（WebPDecodeRGBA / WebPEncode* /
    #   WebPDemux*），不链 mux（编码容器）与 demux 的便利封装 anim_decode.c；
    # - 各架构 SIMD 源在非目标架构下由 WEBP_USE_* 包裹成空桩，按目标架构剔除。
    #   通用（Apple 多架构）构建按 CMAKE_OSX_ARCHITECTURES 全部保留对应切片文件。
    list(FILTER _WEBP_C EXCLUDE REGEX "/src/mux/")
    list(FILTER _WEBP_C EXCLUDE REGEX "/src/demux/anim_decode\\.c$")
    set(_webp_arch_list "${CMAKE_SYSTEM_PROCESSOR}")
    if (APPLE AND CMAKE_OSX_ARCHITECTURES)
        set(_webp_arch_list "${CMAKE_OSX_ARCHITECTURES}")
    endif ()
    string(TOLOWER "${_webp_arch_list}" _webp_arch_lc)
    set(_webp_keep_x86 OFF)
    set(_webp_keep_arm OFF)
    if (_webp_arch_lc MATCHES "x86_64|amd64|x86|i[3-6]86")
        set(_webp_keep_x86 ON)
    endif ()
    if (_webp_arch_lc MATCHES "aarch64|arm64|armv[5-8]|arm")
        set(_webp_keep_arm ON)
    endif ()
    if (NOT _webp_keep_arm)
        list(FILTER _WEBP_C EXCLUDE REGEX "_neon\\.c$")
    endif ()
    if (NOT _webp_keep_x86)
        list(FILTER _WEBP_C EXCLUDE REGEX "(_sse2|_sse41|_avx2)\\.c$")
    endif ()
    if (NOT _webp_arch_lc MATCHES "mips|msa")
        list(FILTER _WEBP_C EXCLUDE REGEX "_(mips_dsp_r2|mips32|msa)\\.c$")
    endif ()
    add_library(aurora_webp OBJECT ${_WEBP_C})
    target_include_directories(aurora_webp PRIVATE
            ${_WEBP_SRC}
            ${_WEBP_SRC}/src
            ${_WEBP_SRC}/src/webp
            ${_WEBP_SRC}/src/dec
            ${_WEBP_SRC}/src/dsp
            ${_WEBP_SRC}/src/enc
            ${_WEBP_SRC}/src/utils
            ${_WEBP_SRC}/src/mux
            ${_WEBP_SRC}/src/demux)
    # 不得全局定义 WEBP_HAVE_SSE2（即便 =0）：dsp 调度用 `#if defined(WEBP_HAVE_SSE2)` 判断，
    # 在 ARM 等无 SSE2 目标上会引用已被按架构剔除的 SSE2 初始化桩导致链接失败；由 cpu.h 按
    # `__SSE2__` / `_MSC_VER` 自行判定即可。
    target_compile_options(aurora_webp PRIVATE -w)
    # libwebp 的 `src/dsp/cpu.h` 按 `_MSC_VER` 判定 SSE2 / SSE4.1 / AVX2 可用（MSVC 允许不带目标
    # 特性旗标直接用 intrinsics）。Windows 上的 clang（vanilla clang 与 clang-cl 都算）在 MSVC ABI
    # 下同样定义 `_MSC_VER`，却**要求显式目标特性**，于是 `*_sse41.c` / `*_avx2.c` 直接报
    # `always_inline function '_mm_shuffle_epi8' requires target feature 'ssse3'`（实测：默认开
    # WebP 解码后本机 clang 构建在此处失败）。与上游构建同口径：只给这几枚 dispatch TU 补目标
    # 特性旗标，运行期仍由 libwebp 自己的 CPU 探测决定是否调用，故不抬高库整体的指令集下限。
    # 只在「Clang 且 Windows」这一实测失败形态上生效，GCC / Linux / macOS 的既有口径不变。
    if (CMAKE_C_COMPILER_ID STREQUAL "Clang" AND WIN32)
        file(GLOB _WEBP_SSE41_SRCS ${_WEBP_SRC}/src/dsp/*_sse41.c)
        file(GLOB _WEBP_AVX2_SRCS ${_WEBP_SRC}/src/dsp/*_avx2.c)
        if (_WEBP_SSE41_SRCS)
            set_source_files_properties(${_WEBP_SSE41_SRCS} PROPERTIES COMPILE_OPTIONS "-msse4.1")
        endif ()
        if (_WEBP_AVX2_SRCS)
            set_source_files_properties(${_WEBP_AVX2_SRCS} PROPERTIES COMPILE_OPTIONS "-mavx2")
        endif ()
        aurora_log("WebP: SSE4.1 / AVX2 dispatch TUs get explicit target features (clang on Windows)")
    endif ()
    # webp_codec.cpp 以 <webp/decode.h> 引用 libwebp 公共头，需把其 src 目录加入 aurora 的 include 路径。
    target_include_directories(aurora PRIVATE ${_WEBP_SRC}/src)
    target_link_libraries(aurora PRIVATE aurora_webp)
endif ()

# ---------------------------------------------------------------------------
# PNG / GIF (wuffs) —— 单文件 C 库，最易接入
# wuffs OBJECT 库（aurora_wuffs）已上移 AuroraCompression.cmake 恒持有（压缩能力与图片
# 编解码共用同一份编译产物，避免双份符号链接冲突）；本块只保留能力宏注入，codec TU 经
# AURORA_ENABLE_IMAGE_PNG 门控，OFF 时该 TU 为空、不会引入悬空引用。
# ---------------------------------------------------------------------------
if (AURORA_ENABLE_IMAGE_PNG)
    # PRIVATE 注入且不导出：编解码能力属库内部，消费者与安装后口径一致（无该宏）。
    aurora_define_feature(AURORA_ENABLE_IMAGE_PNG SCOPE PRIVATE)
endif ()
