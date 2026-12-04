# ============================================================
# AuroraVerifyWasm.cmake — WASM 浏览器真机验收探针（由 AuroraVerify.cmake 在原有位置 include）
# ------------------------------------------------------------
# include() 不创建新作用域：父模块的变量、函数与目标在此直接可见；
# 本文件的内容按原顺序整段拆出，include 顺序即原定义顺序。
# ============================================================

    # ---- WASM rAF 帧循环（浏览器）：Application::run() 经 requestAnimationFrame 真实驱动帧环，
    # 一次验收渲染上屏 / DOM 事件 / deferred 线程池帧尾排空三条接线（期望项见源文件头注释）。
    # 产物为 .html+.js+.wasm，须经 HTTP 静态服务器打开（emrun 最省事）；有意**不进**聚合
    # `aurora_verify`——该目标面向本机直接运行的探针，浏览器产物不满足该语义。
    if (EMSCRIPTEN AND AURORA_BACKEND_WASM)
        aurora_add_verify_probe(aurora_verify_wasm_raf "${_aurora_verify_dir}/wasm_raf_live_probe.cpp")
        set_target_properties(aurora_verify_wasm_raf PROPERTIES SUFFIX ".html")
        # 页面壳提供 <canvas id="aurora-canvas">（WasmOptions::canvas_id 默认值）；
        # 默认 shell 的 #canvas 与上屏契约不符，present 会静默丢帧。
        target_link_options(aurora_verify_wasm_raf PRIVATE
                "--shell-file=${_aurora_verify_dir}/wasm_raf_shell.html")
        # ---- WASM 多窗口（浏览器）：document/window 级单分发器——键盘按焦点
        # Surface 路由、resize 广播全部实例、构造即接管焦点；连带验收字符折算（KeyDown
        # 另发 TextInputEvent）、`raise()` 的 DOM 序真层叠（DOM 末位 + 交叠区
        # elementFromPoint 双证）、`document.title` 的焦点窗口代表制（改名缓存/易主重播/
        # 关窗无幽灵标题）。判据由随库的 CDP 驱动 `wasm_multiwin_cdp_drive.mjs` 派发
        # （需真实浏览器 + 本地 http，故照旧不进聚合 `aurora_verify`，口径同上）。
        aurora_add_verify_probe(aurora_verify_wasm_multiwin
                "${_aurora_verify_dir}/wasm_multiwin_live_probe.cpp")
        set_target_properties(aurora_verify_wasm_multiwin PROPERTIES SUFFIX ".html")
        target_link_options(aurora_verify_wasm_multiwin PRIVATE
                "--shell-file=${_aurora_verify_dir}/wasm_multiwin_shell.html")
        # ---- WASM ARIA 镜像桥（浏览器）：隐藏镜像容器进真实无障碍树（CDP
        # `Accessibility.getFullAXTree` 可证角色/名称）、读屏反向动作经页面级队列帧尾
        # 排水回灌控件、aria-live 播报、增量 ops（首帧全量后仅 applyOps）。同为浏览器
        # 产物，不进聚合 `aurora_verify`（口径同上）。
        aurora_add_verify_probe(aurora_verify_wasm_aria "${_aurora_verify_dir}/wasm_aria_live_probe.cpp")
        set_target_properties(aurora_verify_wasm_aria PROPERTIES SUFFIX ".html")
        target_link_options(aurora_verify_wasm_aria PRIVATE
                "--shell-file=${_aurora_verify_dir}/wasm_aria_shell.html")
        # ---- WASM Web Audio 设备后端（浏览器）：真机验收「推式环形缓冲 + 主线程定泵」
        # 这套零导出接线的四条判据——① 自动播放闸门（未手势：state=0、消费恒 0、图时钟冻结），
        # ② 手势开闸后消费按墙钟推进（≈sample_rate×秒，容差 ±15%）且稳态零欠载，
        # ③ 设备时钟与图时钟同轨（差 ≤0.3s），④ 主线程长任务饿死后欠载计数上升且能自愈续播。
        # 另以 AnalyserNode RMS 证明确有信号抵达 destination（无音频设备的 headless 唯一可测口径）。
        # 探针直连库内部头（`src/aurora/media/audio_webaudio.h` 的观察口不进公共 API，
        # 口径同 WASAPI/ALSA 探针），故需 src 包含目录。判据由 `wasm_audio_cdp_drive.mjs` 派发。
        if (AURORA_ENABLE_AUDIO)
            aurora_add_verify_probe(aurora_verify_wasm_audio "${_aurora_verify_dir}/wasm_audio_live_probe.cpp")
            set_target_properties(aurora_verify_wasm_audio PROPERTIES SUFFIX ".html")
            target_include_directories(aurora_verify_wasm_audio PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
            target_link_options(aurora_verify_wasm_audio PRIVATE
                    "--shell-file=${_aurora_verify_dir}/wasm_audio_shell.html")
        endif ()
        # ---- WASM HTML5 DataTransfer 拖放桥（浏览器）：四态事件 / dropEffect 回写 /
        # 文件按 MIME 暴露字节 / dragstart 要约与 dragend 终态。判据由随库的
        # `wasm_drag_cdp_drive.mjs` 派发，浏览器产物不进聚合目标（口径同上）。
        aurora_add_verify_probe(aurora_verify_wasm_drag "${_aurora_verify_dir}/wasm_drag_live_probe.cpp")
        set_target_properties(aurora_verify_wasm_drag PROPERTIES SUFFIX ".html")
        target_link_options(aurora_verify_wasm_drag PRIVATE
                "--shell-file=${_aurora_verify_dir}/wasm_drag_shell.html")
    endif ()
