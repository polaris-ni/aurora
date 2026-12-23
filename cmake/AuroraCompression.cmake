# AuroraCompression.cmake
# ---------------------------------------------------------------------------
# core 级通用解压能力（src/aurora/core/compression.cpp）的构建接线。
#
# 实现对三方件 wuffs（third_party/wuffs）的复用：wuffs 单文件 C 库提供
# gzip / zlib / deflate 三族解码器（无编码器，压缩方向只设计不实现）。
# 压缩能力恒编入：内置 wuffs 解码器是 HTTP 语义完整性件（缺这些即语义不完整），
# 不再提供构建开关；注册表恒注册三族内置实现，应用仍可按格式 ID 覆盖或新增实现。
# OBJECT 库 aurora_wuffs 由本模块统一持有，恒创建——图片 PNG 编解码与压缩能力
# 共享同一份编译产物，避免双份符号链接冲突。
# ---------------------------------------------------------------------------

# ---- wuffs 单文件 C 库（图片 PNG 编解码与压缩能力共用一份 OBJECT 产物）----
# ⚠️ 本块须在 `AURORA_ENABLE_IMAGE_PNG` 声明之后执行（顶层已把 include(AuroraImageCodecs)
# 提到本模块之前）：PNG codec 不再自建 OBJECT 库，改由此处创建后直接链入 aurora。
set(_WUFFS_C ${AURORA_SOURCE_DIR}/third_party/wuffs/release/c/wuffs-v0.3.c)
add_library(aurora_wuffs OBJECT ${_WUFFS_C})
set_source_files_properties(${_WUFFS_C} PROPERTIES LANGUAGE C)
# 只编本仓用到的 wuffs 模块（base + 校验 + 压缩三族 + PNG/GIF 及其 LZW 依赖），
# 通过 WUFFS_CONFIG__MODULES 关闭 BMP/BZIP2/CBOR/JSON/NIE/TGA/WBMP 与 aux 层，
# 减少单文件大库的编译量与产物体积。
target_compile_definitions(aurora_wuffs PRIVATE
        WUFFS_IMPLEMENTATION
        WUFFS_CONFIG__MODULES
        WUFFS_CONFIG__MODULE__BASE
        WUFFS_CONFIG__MODULE__ADLER32
        WUFFS_CONFIG__MODULE__CRC32
        WUFFS_CONFIG__MODULE__DEFLATE
        WUFFS_CONFIG__MODULE__LZW
        WUFFS_CONFIG__MODULE__GIF
        WUFFS_CONFIG__MODULE__GZIP
        WUFFS_CONFIG__MODULE__ZLIB
        WUFFS_CONFIG__MODULE__PNG)
# 编译器旗标归拢到 cmake/AuroraCompiler.cmake：MSVC 用默认 C 标准 + /w，
# GCC 风格编译器钉 -std=c99 + -w。
aurora_compiler_c_standard(aurora_wuffs)
aurora_compiler_suppress_third_party_warnings(aurora_wuffs)
target_include_directories(aurora_wuffs PRIVATE ${AURORA_SOURCE_DIR}/third_party/wuffs/release/c)
# compression.cpp 与图片 codec 均以 "wuffs/release/c/wuffs-v0.3.c" 声明式包含
# （wuffs 官方单文件集成约定：整份 .c 当头包含取声明，WUFFS_IMPLEMENTATION 由
# 本 OBJECT 库在唯一 TU 定义），故 aurora 需要 third_party 根作为搜索路径。
target_include_directories(aurora PRIVATE ${AURORA_SOURCE_DIR}/third_party)
target_link_libraries(aurora PRIVATE aurora_wuffs)
