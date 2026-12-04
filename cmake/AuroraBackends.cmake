# ============================================================
# AuroraBackends.cmake — 后端代码剪裁（feature 宏 + CMake 开关）
# ------------------------------------------------------------
# 每个内置 Surface 图形后端可经 AURORA_BACKEND_* 开关整体剔除：关闭后
# 对应 Surface 子类、工厂重载与重型平台头（<windows.h> / GLFW / OpenGL）被预处理器
# 剔除，链接产物不再含该后端。音频总开关 `AURORA_ENABLE_AUDIO` 定义于
# AuroraBackendMedia.cmake，四个平台设备后端在开启时按平台推导注入（不再是独立 CMake
# 选项）。自定义注入路径（自定义 Surface 经 Application(Scene,unique_ptr<Surface>)、
# 自定义 AudioDeviceBackend 经 AudioContext 构造注入）始终可用，故「只用自定义 backend」
# 可不编译任何内置后端。feature 宏由 aurora 目标以 PUBLIC 编译定义传播给所有消费者。
# 全部开关/宏/环境变量统一列于 codespec/BUILD_OPTIONS.md（唯一权威来源）。
#
# 实现按职责拆在同前缀子模块，按下方顺序 include，定义顺序与拆分前逐字一致：
#   AuroraBackendDesktop.cmake   — Win32 / D3D11 / GLFW
#   AuroraBackendWgpu.cmake      — wgpu-native GPU RHI
#   AuroraBackendPlatforms.cmake — X11 / Wayland / macOS / WASM
#   AuroraBackendMedia.cmake     — 音频 / WebView / SQLite
# ============================================================

# 累积已开启的 feature 宏名，供 AuroraInstall 统一导出（消除手动重复列表）。
# 初始化位于 AuroraFeatures.cmake（早于本模块 include，且编解码宏等更早调用点也覆盖）。

# ---- Headless（无头内存/PNG 后端，恒编入，无开关） ----
# 测试套件与像素读回回退路径以 HeadlessSurface 为基底（大量测试 TU 直接引用），
# 关闭它不存在受支持的构建组合，故无开关、无 feature 宏：相关代码恒编入，
# 消费端无从也无需判定该能力（固定注入详见 BUILD_OPTIONS.md §6）。

include(AuroraBackendDesktop)
include(AuroraBackendWgpu)
include(AuroraBackendPlatforms)
include(AuroraBackendMedia)
