# ============================================================
# AuroraGNUTargets.cmake — GNU 家族（GCC / MinGW）专用目标设置
# ------------------------------------------------------------
# 由根 CMakeLists.txt 在 add_library(aurora) 之后 include；实现函数供 AuroraCompiler.cmake
# 的分发函数调用（CMake 函数体在执行期解析）。
# ============================================================

# 消费者目标的 MinGW 专属处置（原 aurora_setup_consumer_target 内的分支）。
function(aurora_gnu_consumer_mingw_options _tgt)
    # MinGW 的 COFF 目标文件默认段数上限（65535）会被超大消费者 TU 在 Debug（-g + 大量
    # 模板/内联实体的 header-only 控件）下击穿，汇编器报 "too many sections" / "file too big"
    #（实测最大的消费者 TU 达 33614 段——此前为已退役的应用级 demo）。
    # -Wa,-mbig-obj 把上限放宽到 2^32 段，对象仍是标准 COFF，对链接器与其他平台透明。
    # 与 coverage 构建的 GCC 分支同口径（见 AuroraInstrumentation），此处覆盖 demo / 测试 /
    # 工具全部消费者目标；MSVC / clang-cl 的汇编器无此限制，不加。
    target_compile_options(${_tgt} PRIVATE -Wa,-mbig-obj)
endfunction()

# 消费者目标的 MinGW 专属链接选项（调用点保持在 aurora_setup_consumer_target 原有位置，
# 以免链接命令行中的旗标顺序发生变化）。
function(aurora_gnu_consumer_mingw_link_options _tgt)
    # 静态链接 GCC runtime（libgcc / libstdc++）与 winpthread，使开发工具自包含、双击即跑。
    # MinGW 默认动态链接 libgcc_s_seh-1.dll / libstdc++-6.dll / libwinpthread-1.dll，这些 DLL
    # 不在 exe 同目录、也不在普通终端（双击 / 裸 cmd / PowerShell）的 PATH 上，导致运行时报
    # 「无法定位程序输入点 _gthr_win32_self」。
    # 仅 MinGW 生效（GCC 或 clang 的 MinGW 目标，链接的是 GCC runtime 与 winpthread）。
    # clang-cl / MSVC 模式链接 MSVCRT 且 lld-link 无 winpthread.lib，命中会「could not open
    # 'winpthread.lib'」；MSVC 与其他平台亦忽略。故以 MINGW 为门禁而非「Clang + WIN32」。
    target_link_options(${_tgt} PRIVATE
            -static-libgcc -static-libstdc++
            -Wl,-Bstatic -lwinpthread -Wl,-Bdynamic)
endfunction()
