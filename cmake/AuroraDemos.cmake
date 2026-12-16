# ============================================================
# AuroraDemos.cmake — 示例 demo 目标（examples/demos/ 下每组件一个可运行窗口）
# ------------------------------------------------------------
# 从主 CMakeLists.txt 抽出的独立模块，避免主文件被 60+ 可执行目标的样板污染。
# 依赖（均在主文件更早就绪）：aurora 主库、aurora_setup_consumer_target（AuroraUtils）、aurora_inspector_server。
# ⚠️ 本模块须在主文件 include(AuroraTools) 之后 include：全部 demo 统一条件链接
# aurora_inspector_server（见下方 hook），该目标此时必须已存在。
# ============================================================

# 每个 demo_<组件>.cpp 独立成可执行程序，通过共享头 demos/demo_common.h 复用
# 调色板与窗口启动器（run_demo）。顶层 examples/*.cpp 的聚合/重复 demo 已清理，
# 统一收敛到 examples/demos/ 的 1:1 结构。
# demo 目标不进默认构建（EXCLUDE_FROM_ALL）：日常 `cmake --build build` 不再连带
# 编译链接全部 60+ demo；按名构建单个（--target demo_lazy_list）或聚合全建
# （--target demos）。关闭 AURORA_BUILD_DEMOS 则连目标都不定义。
aurora_option(AURORA_BUILD_DEMOS
        "Define the per-widget runnable demo targets (built on demand, not in ALL)"
        OFF REASON "build product: irrelevant to framework consumers, this repo turns it on via presets/CI")
if (AURORA_BUILD_DEMOS)
    file(GLOB AURORA_DEMO_SOURCES CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/demos/*.cpp")
    add_custom_target(demos COMMENT "Building all Aurora demos")
    foreach (demo_src ${AURORA_DEMO_SOURCES})
        get_filename_component(demo_name ${demo_src} NAME_WE)
        get_filename_component(demo_dir ${demo_src} DIRECTORY)
        add_executable(${demo_name} EXCLUDE_FROM_ALL ${demo_src})
        # 统一配置：链接 aurora + C++20 + 复用消费者 PCH + 告警标志 + 私有 include。
        # demo 通过链接 aurora 自动获得其 PUBLIC 导出的 AURORA_ENABLE_DEBUG 等宏（Widget 布局依赖，须同值）。
        # include 含 examples/demos（共享头 demo_common.h）与 demo 自身所在目录（demos/ 下的私有头）。
        aurora_setup_consumer_target(${demo_name}
                "${CMAKE_CURRENT_SOURCE_DIR}/examples/demos"
                "${demo_dir}")
        add_dependencies(demos ${demo_name})
    endforeach ()

    # ------------------------------------------------------------
    # 冒烟选集（demos-smoke）：CI 部分腿只编这一小撮 demo，省下 80+ 个消费者 TU
    # 各解析一遍伞头的成本。`demos` 仍是全量、语义不变；未入选的 demo 仍按名可建
    # （--target demo_xxx），只是不进这个聚合目标。
    # 选型判据（选型变了要在 PR 里写明「新增 demo 归哪一族、为什么不进 smoke」）：
    #   ① 控件族覆盖：基础控件与布局（button / text / form）、图表绘制（line_chart）、
    #      动画与时钟（animation）；
    #   ② 能力面覆盖：i18n 外部词表（demo_i18n 是唯一走 aurora_i18n_generate 的 leg）、
    #      图像解码（image_view 覆盖 JPEG/WebP/PNG 三引擎的公共面）、Inspector 远程检视；
    #   ③ 装配面覆盖：多窗口与窗口壳（multi_window）、锚定浮层（command_palette）。
    # 后端不参与选型：每条腿编哪种后端由 cmake 旗标决定，demo 源码与后端无关。
    # 名字必须是 examples/demos/<stem>.cpp 的 stem；写错即 configure 期报错。
    set(AURORA_DEMO_SMOKE
            "demo_button;demo_text;demo_form;demo_line_chart;demo_animation;demo_i18n;demo_image_view;demo_multi_window;demo_command_palette;demo_inspector"
            CACHE STRING
            "Demo stems built by the demos-smoke aggregate target (selection rules above)")
    add_custom_target(demos-smoke COMMENT "Building the Aurora demo smoke selection")
    foreach (smoke_demo ${AURORA_DEMO_SMOKE})
        if (TARGET ${smoke_demo})
            add_dependencies(demos-smoke ${smoke_demo})
        else ()
            aurora_error("AURORA_DEMO_SMOKE names an undefined target '${smoke_demo}' (expected examples/demos/${smoke_demo}.cpp)")
        endif ()
    endforeach ()

    # demo_i18n 的外部词表走构建期生成（cmake/AuroraI18n.cmake 的唯一 in-tree 消费 leg，
    # 亦为其用法示范）：强类型 Id / 具名形参构造函数出自 examples/demos/i18n/*.json，
    # 译文不落源码（check_no_cjk_literals 口径：demo 词条全走外部数据）。
    # demo_asset_gallery 走完整资产管线：scan 产物作为目录源，构建期 pack + embed
    # 生成的头供发布形态 EmbeddedSource 消费（两者共用同一套加载代码）。
    if (TARGET demo_asset_gallery AND TARGET aurora_assets)
        aurora_add_asset_pack(demo_asset_gallery_pack
                EXCLUDE_FROM_ALL
                ROOT "${CMAKE_CURRENT_SOURCE_DIR}/examples/demos/assets/asset_gallery")
        aurora_embed_asset_pack(demo_asset_gallery_embed
                EXCLUDE_FROM_ALL
                PACK "${demo_asset_gallery_pack_OUTPUT}"
                OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/asset_gallery_pack.hpp"
                SYMBOL "asset_gallery_pack")
        add_dependencies(demo_asset_gallery_embed demo_asset_gallery_pack)
        add_dependencies(demo_asset_gallery demo_asset_gallery_embed)
        target_include_directories(demo_asset_gallery PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
        target_compile_definitions(demo_asset_gallery PRIVATE
                "AURORA_DEMO_ASSET_GALLERY_ROOT=\"${CMAKE_CURRENT_SOURCE_DIR}/examples/demos/assets/asset_gallery\"")
    endif ()

    if (TARGET demo_i18n)
        aurora_i18n_generate(TARGET demo_i18n
                NAMESPACE demo_i18n::msg
                BASE "${CMAKE_CURRENT_SOURCE_DIR}/examples/demos/i18n/messages_en.json"
                LOCALES "${CMAKE_CURRENT_SOURCE_DIR}/examples/demos/i18n/messages_zh-Hans-CN.json"
                OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/demo_i18n_i18n")
    endif ()

    aurora_log("Aurora demos enabled (on-demand: --target <demo_name> | --target demos)")
else ()
    aurora_log("Aurora demos disabled (set AURORA_BUILD_DEMOS=ON to define them)")
endif ()

# 接入 InspectorServer 远程检视的 demo：主文件已保证本模块在 include(AuroraTools) 之后引入，
# 此时 aurora_inspector_server 目标（AURORA_BUILD_INSPECTOR_SERVER=ON 时定义，跨平台）已存在。
# 其 PUBLIC 导出的 AURORA_BUILD_INSPECTOR_SERVER 宏随链接注入 demo，启用 demo 内 HTTP 远程检视代码；
# Release / 未开选项时该目标不存在 → 跳过，demo 内 InspectorServer 分支整编译剔除，零链接依赖。
# hook 覆盖**全部** demo（E2E 驱动任意 demo 的前提）：run_demo 为所有 demo 共用的启动器，
# 其 opt-in 启动块要求同一宏口径——只给个别 demo 链接会让共享头在不同 demo 下编译出不同形态。
# 运行期是否启动由环境变量 AURORA_INSPECTOR_PORT 决定（demo_common.h run_demo），未设置不启动。
if (AURORA_BUILD_DEMOS AND TARGET aurora_inspector_server)
    foreach (inspector_demo_src ${AURORA_DEMO_SOURCES})
        get_filename_component(inspector_demo ${inspector_demo_src} NAME_WE)
        target_link_libraries(${inspector_demo} PRIVATE aurora_inspector_server)
    endforeach ()
endif ()
