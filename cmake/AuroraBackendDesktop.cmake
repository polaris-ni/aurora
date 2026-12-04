# ============================================================
# AuroraBackendDesktop.cmake — Win32 / D3D11 / GLFW 图形后端装配（由 AuroraBackends.cmake 在原有位置 include）
# ------------------------------------------------------------
# include() 不创建新作用域：父模块的变量、函数与目标在此直接可见；
# 本文件的内容按原顺序整段拆出，include 顺序即原定义顺序。
# ============================================================

# ---- Win32/GDI（Windows 默认 ON，否则 OFF） ----
if (WIN32)
    set(_aurora_win32_default ON)
    set(_aurora_win32_reason "platform: WIN32")
else ()
    set(_aurora_win32_default OFF)
    set(_aurora_win32_reason "platform: not WIN32")
endif ()
aurora_option(AURORA_BACKEND_WIN32 "Build Win32/GDI Surface backend"
        ${_aurora_win32_default} REASON "${_aurora_win32_reason}")
unset(_aurora_win32_default)
unset(_aurora_win32_reason)
if (AURORA_BACKEND_WIN32)
    aurora_define_feature(AURORA_BACKEND_WIN32 EXPORT)
    if (WIN32)
        # user32/gdi32：窗口与 GDI；shell32/ole32：Shell_NotifyIcon 与 COM 文件对话框；
        # uuid：CLSID/IID 常量（IFileOpenDialog 等）；imm32：IMM32 组合输入桥
        # （ImmGetContext / ImmGetCompositionStringW / ImmSetCandidateWindow，见 window/detail/win32_ime.*）；
        # dwmapi：DWM composition 探测与帧扩展（DwmIsCompositionEnabled /
        # DwmExtendFrameIntoClientArea，见 window/detail/win32_dwm.h，CSD 投影/圆角能力判据）。
        # advapi32：注册表（HKCU 下的 URL 方案 / 文件关联 / 登录项，见 app/detail/win32_shell_integration.cpp）；
        # shlwapi：AssocQueryStringW；winspool：EnumPrintersW / GetDefaultPrinterW 与打印后台会话。
        target_link_libraries(aurora PUBLIC user32 gdi32 shell32 ole32 uuid imm32 dwmapi advapi32 shlwapi winspool)
    endif ()
endif ()

# ---- D3D11（GPU 增量上屏后端，需 d3d11/dxgi/d3dcompiler） ----
# 默认值 = 「本平台是 Windows」且三枚系统库**真的能链接**。这里不用 find_library：三枚库随
# Windows SDK / MinGW 运行时分发，find_library 默认不搜 SDK 的 lib 目录（实测在本机 clang 上
# 三枚全 NOTFOUND，而链接器实际拿得到），改用一次真实的编译 + 链接探针（每次 configure 重算）。
# 显式 -D 仍优先，且开关打开后缺库照样 configure 期硬失败。
set(_aurora_d3d11_default OFF)
set(_aurora_d3d11_reason "platform: not WIN32")
if (WIN32)
    include(CheckCXXSourceCompiles)
    unset(AURORA_HAVE_D3D11_LINK CACHE)
    set(CMAKE_REQUIRED_LIBRARIES d3d11 dxgi d3dcompiler)
    check_cxx_source_compiles("#include <d3d11.h>\nint main() { return 0; }" AURORA_HAVE_D3D11_LINK)
    unset(CMAKE_REQUIRED_LIBRARIES)
    if (AURORA_HAVE_D3D11_LINK)
        set(_aurora_d3d11_default ON)
        set(_aurora_d3d11_reason "platform: WIN32, d3d11 + dxgi + d3dcompiler link check passed")
    else ()
        set(_aurora_d3d11_reason "platform: WIN32 but d3d11/dxgi/d3dcompiler link check failed")
    endif ()
endif ()
aurora_option(AURORA_BACKEND_D3D11 "Build D3D11 (GPU incremental present) Surface backend"
        ${_aurora_d3d11_default} REASON "${_aurora_d3d11_reason}")
unset(_aurora_d3d11_default)
unset(_aurora_d3d11_reason)
if (AURORA_BACKEND_D3D11)
    aurora_define_feature(AURORA_BACKEND_D3D11 EXPORT)
    if (WIN32)
        target_link_libraries(aurora PUBLIC d3d11 dxgi d3dcompiler)
    endif ()
endif ()

# ---- GLFW + OpenGL（跨平台真实窗口） ----
# 依赖来源：仓库内置 third_party/glfw（GLFW 3.5.1）源码构建，与 FreeType/HarfBuzz 同口径
# ——源码进仓库、断网可构建、版本确定；仅保留核心库（关 examples/tests/docs/install），
# 静态链接无 DLL 依赖。源码缺失即 FATAL（无外部安装根回退，避免二进制发行版路径漂移）。
# 默认值 = 「内置源码在库」且「本平台有可链的 OpenGL」（Windows 的 opengl32 恒在，其余平台
# 走 find_package(OpenGL QUIET)）；探测不到即默认关并把缺失项写进日志。
# Emscripten 目标下桌面窗口后端不适用，探测恒 OFF：emcc 的 GL 头会让「有可链 OpenGL」成假阳性，
# GLFW 自己的 CMake 又会在该目标平台索要 wayland-scanner / pkg-config 模块，configure 直接炸。
set(_aurora_glfw_default OFF)
set(_aurora_glfw_reason "third_party/glfw sources missing")
if (EMSCRIPTEN)
    set(_aurora_glfw_reason "platform: EMSCRIPTEN (browser surface is WASM; GLFW not applicable)")
elseif (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/glfw/CMakeLists.txt")
    if (WIN32)
        set(_aurora_glfw_default ON)
        set(_aurora_glfw_reason "third_party/glfw present, opengl32 always available on WIN32")
    else ()
        find_package(OpenGL QUIET)
        if (OPENGL_FOUND)
            set(_aurora_glfw_default ON)
            set(_aurora_glfw_reason "third_party/glfw present; OpenGL found")
        else ()
            set(_aurora_glfw_reason "third_party/glfw present but no OpenGL on this platform")
        endif ()
    endif ()
endif ()
aurora_option(AURORA_BACKEND_GLFW "Build GLFW platform Surface backend"
        ${_aurora_glfw_default} REASON "${_aurora_glfw_reason}")
unset(_aurora_glfw_default)
unset(_aurora_glfw_reason)
if (AURORA_BACKEND_GLFW)
    if (NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/glfw/CMakeLists.txt")
        aurora_error("AURORA_BACKEND_GLFW=ON but third_party/glfw sources are missing"
                " (expected CMakeLists.txt and include/GLFW/glfw3.h).")
    endif ()
    set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
    set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
    # EXCLUDE_FROM_ALL：仅当 aurora 链接时连带构建，不进 `cmake --build build` 默认目标。
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/third_party/glfw
            ${CMAKE_BINARY_DIR}/third_party/glfw EXCLUDE_FROM_ALL)
    if (NOT TARGET glfw)
        aurora_error("GLFW source build did not produce the 'glfw' target; check third_party/glfw.")
    endif ()
    # 三方源码显式压制告警（与 Wayland 生成胶水 -w、harfbuzz 告警豁免同口径）；
    # aurora 目标级 -Wall 不再全局注入，此处 -w 仅为双保险。编译器旗标归拢到
    # cmake/AuroraCompiler.cmake 的 aurora_compiler_suppress_third_party_warnings。
    aurora_compiler_suppress_third_party_warnings(glfw)
    aurora_define_feature(AURORA_BACKEND_GLFW EXPORT)
    # glfw 目标自带 PUBLIC include/ 路径，随链接传递给消费者，无需手动加头目录。
    # OpenGL 库名按平台区分：Windows 用系统 opengl32.lib；类 Unix（X11/Wayland）用 CMake
    # 标准导入目标 OpenGL::GL（即 libGL.so）。原代码无条件写死 opengl32，会在非 Windows 平台
    # 链接失败（cannot find -lopengl32）。
    if (WIN32)
        target_link_libraries(aurora PUBLIC glfw opengl32)
    else ()
        find_package(OpenGL REQUIRED)
        target_link_libraries(aurora PUBLIC glfw OpenGL::GL)
    endif ()
    # GL 上下文创建 / swapBuffers 呈现由 GlfwSurface 承担；「DisplayList → GL 批渲染」
    # （自写最小函数表 loader，无 GLAD/gl3w 三方依赖）随 GLFW 后端恒编入，无独立开关。
    # 初始化失败（驱动过老/无 GL）运行期自动回退软件纹理上传路径，不抛异常；
    # 运行期是否走 GPU 栅格由 `GlfwOptions::gpu` / `Surface::gpu_backend()` 表达。
    aurora_log("GLFW backend enabled (source build under third_party/glfw, including GPU GL raster)")
endif ()
