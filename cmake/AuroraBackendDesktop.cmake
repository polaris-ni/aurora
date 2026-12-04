# ============================================================
# AuroraBackendDesktop.cmake — Win32 / D3D11 / GLFW 图形后端装配（由 AuroraBackends.cmake 在原有位置 include）
# ------------------------------------------------------------
# include() 不创建新作用域：父模块的变量、函数与目标在此直接可见；
# 本文件的内容按原顺序整段拆出，include 顺序即原定义顺序。
# ============================================================

# ---- Win32/GDI（Windows 默认 ON，否则 OFF） ----
if (WIN32)
    option(AURORA_BACKEND_WIN32 "Build Win32/GDI Surface backend" ON)
else ()
    option(AURORA_BACKEND_WIN32 "Build Win32/GDI Surface backend" OFF)
endif ()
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

# ---- D3D11（GPU 增量上屏后端，需 d3d11/dxgi/d3dcompiler；默认 OFF） ----
option(AURORA_BACKEND_D3D11 "Build D3D11 (GPU incremental present) Surface backend" OFF)
if (AURORA_BACKEND_D3D11)
    aurora_define_feature(AURORA_BACKEND_D3D11 EXPORT)
    if (WIN32)
        target_link_libraries(aurora PUBLIC d3d11 dxgi d3dcompiler)
    endif ()
endif ()

# ---- GLFW + OpenGL（跨平台真实窗口，默认 OFF） ----
# 依赖来源：仓库内置 third_party/glfw（GLFW 3.5.1）源码构建，与 FreeType/HarfBuzz 同口径
# ——源码进仓库、断网可构建、版本确定；仅保留核心库（关 examples/tests/docs/install），
# 静态链接无 DLL 依赖。源码缺失即 FATAL（无外部安装根回退，避免二进制发行版路径漂移）。
option(AURORA_BACKEND_GLFW "Build GLFW platform Surface backend" OFF)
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
