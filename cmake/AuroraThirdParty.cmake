# ============================================================
# AuroraThirdParty.cmake — 三方字体依赖：zlib + libpng + FreeType + HarfBuzz（源码构建，third_party/ 下）
# ------------------------------------------------------------
# 从仓库内置源码编译链接，断网可构建、版本确定；不再经 FetchContent 网络拉取。
# 关闭非必要子依赖（bzip2/harfbuzz），仅保留核心 TTF/Type1 栅格与真 hinting；
# 保留 zlib/brotli 以正确解压含压缩表（.ttc/.ttf）的系统字体，避免缺字豆腐块。
# PNG 链（zlib + libpng）是彩色位图字形（CBDT/CBLC，如 Noto Color Emoji）的硬前提：
# CBDT 的彩色位图是内嵌 PNG，FreeType 需 FT_CONFIG_OPTION_USE_PNG 才能解码；
# 禁用它则 FT_LOAD_COLOR 拿不到位图，静默回退到兼容外轮廓（单色覆盖度渲染）。
# 静态链接（BUILD_SHARED_LIBS=OFF）以保证消费者无需额外 DLL。
# 顺序约束：必须 zlib → libpng → freetype → harfbuzz——libpng 的 CMakeLists 以
# find_package(ZLIB REQUIRED) 取 zlib；freetype 以 find_package(PNG) 取 libpng。
# 二者都走「真实目标先建 + 同名导入别名先建 + cache 变量预置」的接法：模块内的
# find_path/find_library 见 cache 已有合法值即跳过搜索，FindZLIB/FindPNG 创建
# ZLIB::ZLIB / PNG::PNG 导入目标前有 `if (NOT TARGET ...)` 守卫——我们先建同名
# ALIAS 指向真实静态目标，模块则只补 FOUND 语义不再造目标。链接与头目录都经
# 目标的 PUBLIC $<BUILD_INTERFACE> 传递，不需要安装树。
# harfbuzz 在 `if (TARGET freetype)` 时自动开启 HB_HAVE_FREETYPE（提供 hb-ft.h 并链接
# freetype）。aurora 直接 PUBLIC 链接 harfbuzz 做文本 shaping，故 freetype 自身保持
# FT_DISABLE_HARFBUZZ=ON（standalone，避免额外别名耦合）。
# ⚠️ 本模块须在顶层注入 -Wall 等告警选项之前 include，使三方源码不受项目告警配置影响。
# ============================================================

# ---- zlib（libpng 的唯一硬依赖；FreeType 的 FT_CONFIG_OPTION_SYSTEM_ZLIB 也复用它） ----
set(ZLIB_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(ZLIB_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(ZLIB_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(ZLIB_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib)
# 消费者不直接 include zlib.h（纯内部解压链路）：剔掉 gz* 文件 I/O、compress/uncompr
# 等未被 libpng / FreeType 引用的源文件，只留 inflate/deflate 内核与校验。
get_target_property(_zlib_srcs zlibstatic SOURCES)
if (_zlib_srcs)
    list(FILTER _zlib_srcs EXCLUDE REGEX "(^|/)(gzclose|gzlib|gzread|gzwrite|compress|uncompr)\\.c$")
    set_target_properties(zlibstatic PROPERTIES SOURCES "${_zlib_srcs}")
endif ()
unset(_zlib_srcs)
add_library(ZLIB::ZLIB ALIAS zlibstatic)
# 预置 cache：FindZLIB 的 find_path/find_library 见合法值即跳过（值为目标名时
# FPHSA 同样放行，导入目标创建又被 NOT TARGET 守卫挡住，链接按目标名解析）。
set(ZLIB_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib" CACHE PATH "" FORCE)
set(ZLIB_LIBRARY "zlibstatic" CACHE STRING "" FORCE)

# ---- libpng（CBDT 位图解码；png_static 的 PUBLIC include 顺带给 FreeType 供 png.h） ----
set(PNG_SHARED OFF CACHE BOOL "" FORCE)
set(PNG_STATIC ON CACHE BOOL "" FORCE)
set(PNG_EXECUTABLES OFF CACHE BOOL "" FORCE)
set(PNG_TOOLS OFF CACHE BOOL "" FORCE)
set(PNG_TESTS OFF CACHE BOOL "" FORCE)
set(PNG_FRAMEWORK OFF CACHE BOOL "" FORCE)
# libpng / freetype 的 install(EXPORT) 要求依赖目标也在同一 export set 里；本仓不安装
# 三方产物（纯静态内嵌），统一跳过全部安装规则规避互锁。
set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/third_party/libpng)
add_library(PNG::PNG ALIAS png_static)
set(PNG_PNG_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libpng" CACHE PATH "" FORCE)
set(PNG_LIBRARY "png_static" CACHE STRING "" FORCE)
# 随 aurora 安装的两枚依赖归档改用带前缀产物名，与系统 libpng / libz 区分，
# 消费端装配（AuroraConfig）按名在安装前缀内定位。改的是输出文件名，
# 目标名与 PNG::PNG / ZLIB::ZLIB 别名不受影响。PUBLIC_HEADER 一并清空：
# 两个上游 CMake 在目标上挂了自带头集合，install(TARGETS) 会因无 DESTINATION 报错，
# 而消费者不直接 include png.h / zlib.h（freetype2 头由 FreeType 自带规则安装）。
set_target_properties(png_static PROPERTIES OUTPUT_NAME aurora_png PUBLIC_HEADER "")
# zlib 对归档产物走的是 ARCHIVE_OUTPUT_NAME（z${zlib_static_suffix}，本机产出 libzs.a），
# 比 OUTPUT_NAME 更具体，须用同一属性覆写才生效。
set_target_properties(zlibstatic PROPERTIES ARCHIVE_OUTPUT_NAME aurora_z PUBLIC_HEADER "")

set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
set(FT_DISABLE_PNG OFF CACHE BOOL "" FORCE)
set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
# ⚠️ SKIP_INSTALL_ALL 必须覆盖 freetype：其 install(TARGETS freetype EXPORT
# freetype-targets) 把 png_static 拉进 export 集，而 libpng / zlib 已跳过安装——
# export 集含未安装目标会在 generate 期硬失败（CI 实锤）。代价是 FreeType 自带
# 安装规则整体不生效，libfreetype.a 与 freetype2 头改由 AuroraInstall.cmake 自行安装；
# 其链接的 png / zlib 归档同批装（见 AuroraInstall 第 3 段）。
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/third_party/freetype)

# Aurora 只通过 FreeType 加载 TTF/TTC/OTF（TrueType + CFF）并做灰度栅格：生成裁剪版
# 模块表 aurora_ftmodule.h 到 build include 目录，并通过 FT_CONFIG_MODULES_H 显式指向它
# （不覆盖源码 ftmodule.h 同名路径，避免 ccache 旧清单因头文件遮蔽误命中旧对象），
# 只注册所需模块；随后从 freetype 目标剔除对应遗留驱动/空壳源文件，减少编译量。
# 保留 SVG 渲染（FT_CONFIG_OPTION_SVG 默认启用，base 的 glyph 分派会直接引用其类符号）。
set(_aurora_ftmodule_content
"/* Aurora trimmed FreeType module list (TTF/TTC/OTF + grayscale raster). */
FT_USE_MODULE( FT_Module_Class, autofit_module_class )
FT_USE_MODULE( FT_Driver_ClassRec, tt_driver_class )
FT_USE_MODULE( FT_Driver_ClassRec, cff_driver_class )
FT_USE_MODULE( FT_Module_Class, psaux_module_class )
FT_USE_MODULE( FT_Module_Class, psnames_module_class )
FT_USE_MODULE( FT_Module_Class, pshinter_module_class )
FT_USE_MODULE( FT_Module_Class, sfnt_module_class )
FT_USE_MODULE( FT_Renderer_Class, ft_smooth_renderer_class )
FT_USE_MODULE( FT_Renderer_Class, ft_svg_renderer_class )
")
set(_aurora_ftmodule_file
        "${CMAKE_CURRENT_BINARY_DIR}/third_party/freetype/include/aurora_ftmodule.h")
if (EXISTS "${_aurora_ftmodule_file}")
    file(READ "${_aurora_ftmodule_file}" _aurora_ftmodule_old)
else ()
    set(_aurora_ftmodule_old "")
endif ()
if (NOT _aurora_ftmodule_old STREQUAL _aurora_ftmodule_content)
    file(WRITE "${_aurora_ftmodule_file}" "${_aurora_ftmodule_content}")
endif ()
target_compile_definitions(freetype PRIVATE "FT_CONFIG_MODULES_H=\"aurora_ftmodule.h\"")
unset(_aurora_ftmodule_old)
unset(_aurora_ftmodule_content)
unset(_aurora_ftmodule_file)

get_target_property(_ft_srcs freetype SOURCES)
if (_ft_srcs)
    # TTF/TTC/OTF 不需要的遗留驱动与渲染器（BDF/PCF/PFR/Type1/Type42/CID/WinFNT/HVF/
    # SDF/raster1）；bzip2 源保留为未启用桩（公开 FT_Stream_OpenBzip2 符号）。
    list(FILTER _ft_srcs EXCLUDE REGEX
            "(^|/)(bdf/bdf|pcf/pcf|pfr/pfr|type1/type1|type42/type42|cid/type1cid|winfonts/winfnt|hvf/hvf|sdf/sdf|raster/raster)\\.c$")
    # FreeType 在 WIN32 下无条件 enable_language(RC) 并把 src/base/ftver.rc（仅一个
    # VERSIONINFO 版本资源，与静态链接无关）加入 freetype 目标。MinGW 的 windres 自带
    # windows.h 可编过；但 LLVM/Clang 工具链下 CMake 会选 Windows SDK 的 rc.exe，它不会
    # 自动带 SDK 的 INCLUDE 路径，导致 RC1015: cannot open include file 'windows.h'。
    # 该资源对静态库无关紧要，全部 WIN32 工具链都剔除源文件，避免硬编码 SDK 路径与空编译。
    if (WIN32)
        list(FILTER _ft_srcs EXCLUDE REGEX "(^|/)ftver\\.rc$")
    endif ()
    set_target_properties(freetype PROPERTIES SOURCES "${_ft_srcs}")
endif ()
unset(_ft_srcs)

# 仅保留核心 harfbuzz 库（shape 仅需核心 + hb-ft），关闭 subset/raster/vector/gpu/utils 缩短构建。
set(HB_BUILD_SUBSET OFF CACHE BOOL "" FORCE)
set(HB_BUILD_RASTER OFF CACHE BOOL "" FORCE)
set(HB_BUILD_VECTOR OFF CACHE BOOL "" FORCE)
set(HB_BUILD_GPU OFF CACHE BOOL "" FORCE)
set(HB_BUILD_UTILS OFF CACHE BOOL "" FORCE)
set(HB_BUILD_GPU_DEMO OFF CACHE STRING "" FORCE)
# 显式关闭全部平台/外部绑定后端：Aurora 以 hb-ft + OpenType shaper 统一跨平台 shaping，
# 不引入系统 shaper / glib / graphite / icu / wasm 依赖，也避免 macOS 默认启用的 CoreText
# 后端造成跨平台字形差异。
set(HB_HAVE_CORETEXT OFF CACHE BOOL "" FORCE)
set(HB_HAVE_DIRECTWRITE OFF CACHE BOOL "" FORCE)
set(HB_HAVE_GDI OFF CACHE BOOL "" FORCE)
set(HB_HAVE_UNISCRIBE OFF CACHE BOOL "" FORCE)
set(HB_HAVE_GLIB OFF CACHE BOOL "" FORCE)
set(HB_HAVE_GRAPHITE2 OFF CACHE BOOL "" FORCE)
set(HB_HAVE_ICU OFF CACHE BOOL "" FORCE)
set(HB_HAVE_CAIRO OFF CACHE BOOL "" FORCE)
set(HB_HAVE_GOBJECT OFF CACHE BOOL "" FORCE)
set(HB_HAVE_INTROSPECTION OFF CACHE BOOL "" FORCE)
# 作用域内收窄 configure 输出：harfbuzz 的 CMakeLists 会打印社区维护声明（message WARNING）
# 与特性检测 STATUS——三方配置噪音不进本项目 configure 日志；ERROR 及以上仍正常显示。
set(CMAKE_MESSAGE_LOG_LEVEL ERROR)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/third_party/harfbuzz)
unset(CMAKE_MESSAGE_LOG_LEVEL)

# harfbuzz 的 CMake 源表把上述 HAVE_* 后端桩文件无条件列出（文件体由 #ifdef HAVE_*
# 整体包裹，关闭时只是空 TU）；从目标中剔除它们，69 个 TU 降到 57 个（Windows 口径）。
get_target_property(_hb_srcs harfbuzz SOURCES)
if (_hb_srcs)
    list(FILTER _hb_srcs EXCLUDE REGEX
            "(^|/)(hb-coretext(-font|-shape)?|hb-directwrite(-font|-shape)?|hb-gdi|hb-uniscribe|hb-glib|hb-graphite2|hb-wasm-api|hb-wasm-shape)\\.cc$")
    set_target_properties(harfbuzz PROPERTIES SOURCES "${_hb_srcs}")
endif ()
unset(_hb_srcs)

# harfbuzz 顶层 CMakeLists 给每个 TU 都加 `-I${PROJECT_BINARY_DIR}/src`（生成头落点，
# 默认配置下是真空目录，只在构建 harfbuzz 目标时物化）。lint 类作业只 configure 不构建，
# clang-tidy 的 Emscripten 编译库校验会因该目录不存在整片拒跑（塌覆盖保护）——故在
# configure 期显式建出，与 `<build>/generated` 一类生成目录同一处理口径。
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/third_party/harfbuzz/src")

# 三方源码静音：harfbuzz 自身代码（如 hb-algs.hh 的 memcmp 边界分析）的编译告警不属
# 本项目修复范围（上游官方构建是 Meson，CMake 构建为社区维护），统一 -w 关闭其全部告警。
if (CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(harfbuzz PRIVATE -w)
endif ()

if (NOT TARGET freetype OR NOT TARGET harfbuzz)
    aurora_error("FreeType/HarfBuzz source build did not produce the 'freetype'/'harfbuzz' targets,"
            " check third_party/freetype and third_party/harfbuzz.")
endif ()
aurora_log("Aurora font engine: FreeType + HarfBuzz (source build under third_party/)")
