# ============================================================
# AuroraInstall.cmake — 安装 + find_package(Aurora) 支持
# ------------------------------------------------------------
# 采用手写 AuroraConfig.cmake（不依赖 third_party 自带的 export 集），
# 以避免整图导出冲突与 ZLIB::ZLIB 等跨工程引用失效。消费者只需：
#   find_package(Aurora REQUIRED)
#   target_link_libraries(app PRIVATE Aurora::aurora)
# ⚠️ 本模块须在后端开关模块之后 include（导出的 feature 宏取各开关最终取值）。
# ============================================================

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

# 1) 收集需随安装导出的 PUBLIC 编译定义（feature 宏 + 全局宏），与编译期 aurora 目标一致。
#    feature 宏名由 AuroraBackends.cmake 累积到 AURORA_FEATURE_DEFINES（仅含已开启者），
#    直接遍历即可，避免手动列表与开关定义脱节。
set(AURORA_EXPORTED_DEFINES "")
foreach (_d ${AURORA_FEATURE_DEFINES})
    list(APPEND AURORA_EXPORTED_DEFINES ${_d})
endforeach ()
list(APPEND AURORA_EXPORTED_DEFINES NOMINMAX)

# 性能埋点宏只在**显式强制 ON** 时随安装导出：AUTO 模式依赖构建类型的生成式表达式，
# 无法静态导出，而安装产物按发布态语义应为关闭。埋点宏不改变任何类型的内存布局，
# 故库与消费者取值不一致亦不构成 ODR/ABI 问题（见 AuroraInstrumentation.cmake）。
if (AURORA_PROFILING_FORCED_ON)
    list(APPEND AURORA_EXPORTED_DEFINES AURORA_ENABLE_PROFILING)
endif ()
if (AURORA_ENABLE_TRACING)
    list(APPEND AURORA_EXPORTED_DEFINES AURORA_ENABLE_TRACING)
endif ()

# AURORA_ENABLE_DEBUG 与上述埋点宏性质不同：它在 Widget 下新增数据成员（m_debug_paint_frame），
# **改变类内存布局**，消费端必须与安装产物取同一取值，否则构造与成员偏移错位 → ODR 违规。
# 故导出面必须与**安装产物的实际取值**一致，而非无条件导出（无条件导出会让 Release 产物反向失配）：
#   强制 ON                          → 导出（对应「Release 下强制开调试能力」的安装产物）
#   强制 OFF                         → 不导出
#   AUTO + 单配置 Debug/RelWithDebInfo → 导出（安装产物即 Debug 布局）
#   AUTO + 其余（含 Release、空构建类型）→ 不导出（安装产物按发布态语义，宏为关）
#   AUTO + 多配置生成器（MSVC/Xcode）→ 不导出：安装产物由 `--config` 在安装时选定，
#       configure 期无法求值；此类产物须以「库 ABI 与消费端一致」为前提单独约定，
#       当前 CI 的安装消费端验证走单配置 Ninja，不受影响。
string(TOUPPER "${AURORA_ENABLE_DEBUG}" _aurora_install_debug_mode)
if (AURORA_DEBUG_FORCED_ON OR (_aurora_install_debug_mode STREQUAL "AUTO"
        AND NOT CMAKE_CONFIGURATION_TYPES
        AND (CMAKE_BUILD_TYPE STREQUAL "Debug" OR CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")))
    list(APPEND AURORA_EXPORTED_DEFINES AURORA_ENABLE_DEBUG)
endif ()

# 2) 安装 aurora 静态库与公共头（自包含：无随附三方头）。
install(TARGETS aurora ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY include/aurora DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

# 3) 安装 harfbuzz 静态库与公共头（harfbuzz 与 aurora 均被 aurora PUBLIC 链接）。
install(TARGETS harfbuzz ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY third_party/harfbuzz/src/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/harfbuzz
        FILES_MATCHING PATTERN "hb.h" PATTERN "hb-*.h")

# 3b) FreeType 及其两枚私有依赖归档（PNG / zlib）与 freetype2 头，全部自行安装：
#     FreeType 自带的 install(TARGETS ... EXPORT freetype-targets) 因 png_static 不在
#     任何 export set 而 generate 期互锁（见 AuroraThirdParty 的 SKIP_INSTALL_ALL 注释），
#     故整套自带安装规则被跳过，安装面在此手工补齐——普通 install(TARGETS) 不走
#     export，无互锁。freetype.a 引用 png / zlib 的符号（FT_CONFIG_OPTION_USE_PNG 解
#     CBDT 内嵌 PNG、压缩字体表走 zlib），静态链接的消费者必须拿到同一批归档才能完成
#     最终链接；AuroraConfig 按带前缀产物名（aurora_png / aurora_z）定位。
install(TARGETS freetype png_static zlibstatic ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
# 源码仓库的头布局是 include/freetype（含 ft2build.h），安装面按 FreeType 发行包惯例
# 折进 include/freetype2——与 AuroraConfig 给导入目标声明的头目录一致。
install(DIRECTORY third_party/freetype/include/freetype DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/freetype2)
install(FILES third_party/freetype/include/ft2build.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/freetype2)

# 4) 生成并安装包配置文件。
set(_aurora_cfg_out "${CMAKE_CURRENT_BINARY_DIR}/cmake")
configure_package_config_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/AuroraConfig.cmake.in"
        "${_aurora_cfg_out}/AuroraConfig.cmake"
        INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Aurora
        PATH_VARS CMAKE_INSTALL_LIBDIR CMAKE_INSTALL_INCLUDEDIR)
write_basic_package_version_file(
        "${_aurora_cfg_out}/AuroraConfigVersion.cmake"
        VERSION ${PROJECT_VERSION}
        COMPATIBILITY SameMajorVersion)
install(FILES
        "${_aurora_cfg_out}/AuroraConfig.cmake"
        "${_aurora_cfg_out}/AuroraConfigVersion.cmake"
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Aurora)
