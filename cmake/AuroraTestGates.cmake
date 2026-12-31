# ============================================================
# AuroraTestGates.cmake — 静态校验 / 门禁脚本的 CTest 注册（由 AuroraTests.cmake 在原有位置 include）
# ------------------------------------------------------------
# include() 不创建新作用域：父模块的变量、函数与目标在此直接可见；
# 本文件的内容按原顺序整段拆出，include 顺序即原定义顺序。
# ============================================================

    # ---- 静态校验 / 门禁脚本（tools/check/*.py）注册为 CTest 用例 ----
    # 先于空源集 guard 注册：仓库结构类守护在重写全程持续生效，与测试源是否为空无关。
    # 跨平台 Python 解释器探测；找不到则不注册（不阻断 C++ 测试）。
    find_program(PYTHON3_EXE NAMES python3 python)
    if (PYTHON3_EXE)
        set(_check_dir "${AURORA_SOURCE_DIR}/tools/check")
        # 校验 codespec 模块映射文档中的文件引用是否仍存在于仓库。
        add_test(NAME check_arch_module_map
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_arch_module_map.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 校验 core/（基础层）公共头未反向依赖任何其他 aurora 模块（ARCHITECTURE.md §2）。
        add_test(NAME check_core_layer_boundary
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_core_layer_boundary.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 生成物依赖型门禁：须先构建生成器才能跑（CI 必须排在 build 之后）。
        # ⚠️ Emscripten 交叉构建下不注册：二者要调用**宿主可执行**的 gen_api_tools，
        #    而 wasm 产物的 gen_api_tools 是 .js（须 node 解释）。让它原生化意味着在 wasm job
        #    里再整编一遍 aurora 库（gen_api_tools 链接 aurora），成本与 linux/msvc 等原生 job
        #    完全重复。故交叉构建下交由原生 job 守护，此处不注册；错误码与 debug 段生成器为纯
        #    CMake 脚本，无此限制。
        if (NOT EMSCRIPTEN)
            # 生成器 aurora_api.json 合并不截断回归（直接调用真实生成器脚本与构建产物）。
            add_test(NAME check_gen_api_merge
                    COMMAND ${PYTHON3_EXE} "${_check_dir}/check_gen_api_merge.py" "${CMAKE_BINARY_DIR}"
                    WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
            # aurora_api.json 与代码真实 API 的漂移守护（复用 gen_api_tools 提取，零三方漂移）。
            # 同 check_gen_api_merge 前提：须先构建 gen_api_tools，故 CI 必须排在 build 之后。
            add_test(NAME check_api_schema_sync
                    COMMAND ${PYTHON3_EXE} "${_check_dir}/check_api_schema_sync.py" "${CMAKE_BINARY_DIR}"
                    WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
            # i18n 消息管线的 golden 守护（直接调用真实构建产物 gen_i18n）：生成物确定性、
            # 入库产物与词表 JSON 的逐字节一致、内置保留区同源锁、错误分类与 warn 分类不漂移。
            # 同 check_gen_api_merge 前提：须先构建 gen_i18n，故 CI 必须排在 build 之后；
            # 交叉构建下 wasm job 的 gen_i18n 是 .js，判据交给原生 job（本块整体不注册）。
            # 生成头入库形态是「生成 + 排版」两步的产物（口径同 generate_error_codes），故把
            # 排版门禁实际选中的 clang-format 一并传给它：PATH 上没有 clang-format 的构建里，
            # header 比对腿不至于静默跳过。
            aurora_find_clang_format(_i18n_gen_cf)
            if (_i18n_gen_cf)
                add_test(NAME check_i18n_gen_golden
                        COMMAND ${PYTHON3_EXE} "${_check_dir}/check_i18n_gen_golden.py"
                                "${CMAKE_BINARY_DIR}" --clang-format "${_i18n_gen_cf}"
                        WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
            else ()
                add_test(NAME check_i18n_gen_golden
                        COMMAND ${PYTHON3_EXE} "${_check_dir}/check_i18n_gen_golden.py" "${CMAKE_BINARY_DIR}"
                        WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
            endif ()
            # 色角色对比度三档门禁（specification/07-environment-modifier.md §5.1）：比值一律取自真实
            # 构建产物 gen_contrast_tools——它调库内唯一的 aurora::contrast_ratio，经 Theme::from_style
            # 与 with_accessibility 逐档实测（五个风格值 × 明暗 × 对比度两档 = 二十列），门禁判「登记表 ↔
            # 产物 ↔ 文档」三方对号：表声明的枚数与实际行数与产物读数、列面是否穷举 enum class ThemeStyle
            # × 明暗 × 对比度两档、色角色令牌表的 40 枚是否枚枚被工具读出且枚枚被审（期望集取自头内
            # AURORA_TOKENS 而非产物读数）、档位下限是否仍是 WCAG 的 4.5 / 3.0 两条 SC、
            # 逐格比值是否达标、豁免是否双向仍然成立（≥ 登记下限且仍 < 档位下限）、理由是否逐条非空 ASCII、
            # §5.1 是否与表等集、派生列是否既不享豁免又只在原生未达标时才动手。
            # 同 check_gen_api_merge 前提：交叉构建下生成器不是原生 exe，判据交给原生 job（本块不注册）。
            add_test(NAME check_theme_contrast
                    COMMAND ${PYTHON3_EXE} "${_check_dir}/check_theme_contrast.py" "${CMAKE_BINARY_DIR}"
                    WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        endif ()
        # codespec 文档内部一致性守护（断链 / 失效锚点 / 章节号 / 反引号路径 / 特性表落点）。
        add_test(NAME check_codespec_xref
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_codespec_xref.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # codespec 机器可读索引（codespec/INDEX.json 与根 llms.txt）新鲜度与结构守护：索引由
        # tools/gen/gen_codespec_index.py 生成，文档变更后须重新生成；结构保证锚点唯一、需求落点可达。
        add_test(NAME check_codespec_index
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_codespec_index.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # codespec 文档体量预算（ratchet）：新文档 <= 24 KiB；存量超限文档按基线只降不升。
        add_test(NAME check_doc_budget
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_doc_budget.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 代码注释 ↔ 文档一致性守护（架构/规格 § 引用 + 测试头部目标单元路径）。
        add_test(NAME check_code_doc_sync
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_code_doc_sync.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # Clang-Tidy runner 的记账判据自检：把「干净 / 有诊断 / 前端报错 / 崩溃 / 超时 / 起不来」
        # 六种形态的 (输出, 退出码) 注入 classify_run，断言只有「拿到结论」才计为干净且才可入缓存。
        # 这条自检守的是覆盖面本身：被杀 / OOM 的子进程一行诊断都不产出，若被归成干净，整遍门禁
        # 就是假绿（并行跑法下尤其容易命中——小 TU 先跑完报了告警，大 TU 被系统回收）。
        add_test(NAME check_lint_runner_accounting
                COMMAND ${PYTHON3_EXE} "${_check_dir}/run_clang_tidy.py" --self-test
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 根入口 AGENTS.md 的注入预算门禁：该文件是每次协作会话原样注入的单一入口，超出注入
        # 上限会被**静默从中部截断**，被丢掉的必然是文档导航与硬规则两节——恰是它唯一的职责。
        # 本仓实测 23847 字节时注入止于 11705 字节（49%），§4/§5/§6 整节从未进入上下文。
        # 故设 8 KiB 上限，超限即失败：细节下沉 codespec/，入口只留路由与硬约束。
        add_test(NAME check_agents_size
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_agents_size.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 人工测试用例（codespec/manual-test/*.md）解析契约守护：六字段名/顺序/取值域、
        # 编号升序、依赖拓扑可解、预期结果与步骤同号映射、执行记录表列格式与判定一致性。
        add_test(NAME check_manual_test_format
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_manual_test_format.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 变更提案（codespec/changes/*/proposal.md）解析契约守护：目录命名、标题形态、编号唯一
        # 与升序、元信息五字段与取值域、关联需求是否真在特性表、四节齐全与顺序、回写落点可达。
        add_test(NAME check_change_proposals
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_change_proposals.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 枚举字符串契约门禁：167 个 enum class 的登记宏同步、flags 位域、known_enums 策展键、
        # PropCodec 分布、KeyCode 键名表与已删枚举 JSON 函数/旧标识符清零。
        add_test(NAME check_enum_traits_sync
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_enum_traits_sync.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 版本一致性门禁（CHANGELOG.md 的 currentVersion 必须等于库版本；描述性口径不符仅告警）。
        add_test(NAME check_version_consistency
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_version_consistency.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 公共 API 命名一致性门禁（SPEC.API.NAMING-CONSISTENCY.001）：类型 PascalCase、属性/事件/函数 snake_case、事件 on_ 前缀。
        add_test(NAME check_naming_conventions
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_naming_conventions.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 零原生平台宏门禁（SPEC.PLATFORM.ZERO-IFDEF.001）：include/ src/ 预处理分支禁止 _WIN32/__linux__/__x86_64__ 等
        # 原生宏（platform.h 自身与 _WIN32_WINNT 等 SDK 旋钮豁免）；规范化宏密度仅报告。
        add_test(NAME check_platform_macros
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_platform_macros.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 平台后端头隔离门禁（CODING_STANDARDS.md 6.7）：Surface / 窗口宿主公共头不得含重型平台头、
        # 原生类型或内联 SDK 调用，细节收进 .cpp 的 std::unique_ptr<Impl>。WasmSurface 因守卫已限污染面
        # 且热路径 EM_ASM 外置成本高，逐文件登记豁免；豁免陈旧与空扫描集一并判红。
        add_test(NAME check_pimpl_isolation
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_pimpl_isolation.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 测试临时文件纪律：tests/ 内禁止绕过 isolation::temp_dir() 的
        # temp_directory_path() / 裸 /tmp / 写 cwd；合法例外须带 TEST_TEMP_EXEMPT 注释。
        add_test(NAME check_test_temp_hygiene
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_test_temp_hygiene.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 公共 API 体量/token 预算门禁（SPEC.PERF.API.TOKEN-EFFICIENCY.001）：aurora_api.json 估算 token 数不得超预算上限。
        add_test(NAME check_api_budget
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_api_budget.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 禁止写死本机路径门禁（CODING_STANDARDS.md §10.5 第 10 条）：受版控文件不得出现
        # 非系统盘盘符路径 / 用户主目录 / 盘符下的本机特征目录段；外部工具与库的位置一律
        # 由使用者显式传入（-D<选项>=<目录> 或环境变量），自动探测兜底不得含盘符。
        add_test(NAME check_no_hardcoded_paths
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_no_hardcoded_paths.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # Win32 DPI 换算点单源门禁（specification/08-tooling.md §8.2 的历史缺口）：宿主内 `scale`
        # 的乘除只许出现在 to_physical / to_logical，DPI 只许在 refresh_scale() 里读。这类分叉在
        # 100% DPI 的 CI 上恒不显形（scale 恒 1.0），故须静态检查在合入前拦住。
        add_test(NAME check_dpi_single_source
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_dpi_single_source.py" --root "${AURORA_SOURCE_DIR}"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # clang-tidy 豁免指令排版门禁（CODING_STANDARDS.md §5.2 规则 1/2）：紧邻式豁免与目标代码
        # 之间不得插入注释行或空行——clang-format 在 120 列折断指令后的理由，会让豁免静默失效；
        # 注释散文里也不得抄 NOLINT 令牌（它会被解析成对下一物理行的全量豁免）。
        add_test(NAME check_nolint_layout
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_nolint_layout.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 属性权威表覆盖门禁（单一声明口径的机械判据）：已迁移的 XxxProps 须「一字段一行一键」三方计数
        # 相等、回落点与必填二选一、读面每行恰一件（形状由回落点是否随作用域变决定）、写件逐行转调对号，
        # 且公共面不得出现表外名字（句柄读件 / 合成读件 / 组合便利写件 / 具名撤表态件）。未迁移的公有字段
        # 聚合体按现状放行——迁移期两种形态并存，判据不得反过来咬未迁的控件。
        add_test(NAME check_props_table_coverage
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_props_table_coverage.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 控件接线门禁：属性基类必须是**最后一个公有基类**（基类子对象先于兄弟成员移动，次序颠倒
        # 会让整体移动失联），且每枚非转调构造的尾部恰有一次 `bind(*this)`——这是单一声明口径下
        # 唯一保留的手写仪式，漏写不报错（控件照样能画，只是写入不落标脏），故必须机械钉住。
        add_test(NAME check_widget_bind_pattern
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_widget_bind_pattern.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 可空态不外泄门禁：已迁移属性面的公共签名只许裸 T 与裸句柄——`std::optional` 留在私有
        # 存储（未表态由 `present(row)` 回答）、句柄只作换源写件的实参、`PropRow` 只作 `*_row()`
        # 的返回值。判定面收窄到已迁移的属性类而非全公共头：库内有 164 处合法的非属性可空签名
        # （如基线查询返回 `std::optional<float>`），全量扫会逼无关接口一起改。
        add_test(NAME check_no_optional_in_public_signature
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_no_optional_in_public_signature.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 令牌登记表一致门禁：五组「成员指针 -> 短名」对照表（`AURORA_TOKENS`）必须与该组结构体的
        # 实际字段一一对应、短名由「theme.h 里声明的前缀 + 字段名」拼出、`value_type` 与字段真实
        # 类型同号、登记序与声明序同序，且登了表的组不得漏出 `theme_token_groups()`。这是 schema 里
        # `theme.<短名>` 反查的唯一来源：表漂了不报错，只会让默认值指向一枚不存在的令牌。
        add_test(NAME check_theme_token_registry
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_theme_token_registry.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 令牌显示串归零门禁：控件侧手抄的 `"theme.x"` 字面量（裸串 / 转义串 / raw-string 三种拼法
        # 分开计数）必须归零——发射通道齐了（`.fallback<>` / `.shows_token<>` / `theme_token_expr<>`），
        # 手抄即漂移面：同一档被抄成两种拼法，schema 里就是两种 `default_expr`，令牌改名时还编译不红。
        # 豁免只有三档且全是结构性或就地标记：登记表数组内、`theme_token_groups()` 体内、
        # `THEME-LITERAL: <理由>`（名案用例文件按名豁免，但仍只许裸串拼法）。
        add_test(NAME check_no_theme_display_literals
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_no_theme_display_literals.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 主题硬编码色清偿门禁（验收判据「主题债务清零」）：控件层（include/aurora/widget /
        # src/aurora/widget）与 CSD 预设表（include/aurora/window/title_bar_style.h）里的
        # `Color{...}` / `Color(...)` 数字构造式必须归零，只许 `tools/include/theme_literal_exemptions.h`
        # 逐条登记（文件 + 精确次数 + 理由）；同一枚脚本还判两处文档与表的一致性：
        # ① `theme_tokens.groups[].consumed` 与 07-environment-modifier.md §5.1「属性行未消费组」等集；
        # ② `theme_tokens.exemptions.files` 与登记表逐条相等（schema 过期即红）。控件层 `shaded(...)`
        # 乘算魔数一并判零——交互态改由绘制路径叠加 `roles.hover` / `roles.pressed` 承担。
        add_test(NAME check_no_theme_color_literals
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_no_theme_color_literals.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 伞头（include/aurora/aurora.h）完整性门禁。两层检查：① 文件健康——include 被行尾
        # 注释吞并 / 一行多指令 / 重复 / 路径缺失 / 编码损坏（私用区字符）/ 行结束符混用；
        # ② 覆盖契约——直连集合不得相对基线缩减，且每个 public 头必须「直连 ∨ 从直连集合可达
        # ∨ 显式豁免」，否则强制作者做分类决策。基线见 tools/check/umbrella_manifest.txt。
        add_test(NAME check_umbrella_header
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_umbrella_header.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # Doxygen 注释规范门禁（CODING_STANDARDS.md §13，DOC-R1—DOC-R8）：标记形态（/// 与 ///< 唯一、@ 前缀）、
        # // 与 /// 的归属界限（含「文档块须挂在 template 头之上」）、include/ 公共与已注释 protected 符号的
        # @brief/@param/@return/@tparam 齐全度、@brief 首行与命令行后不得续写散文、 ///< 只挂真实成员且一声明一条、
        # @param/@tparam 名必须与签名具名形参逐字对应。字符串与原始串在扫描前被掩掉，故着色器源码里的
        # @group/@binding 不误判。豁免写法 `DOC-EXEMPT: <规则> <原因>`（见 §13.7，当前基线为 0 条豁免）。
        add_test(NAME check_doc_comments
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_doc_comments.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 字面量中文门禁（CODING_STANDARDS.md §14，LIT-1/LIT-2）：include/ src/ examples/ tests/
        # tools/ 的 C++/Python **字符串字面量**、以及 cmake/ 与根 CMakeLists.txt 的引号 /
        # bracket 参数里不得出现中日韩字符——它们经 stdout/stderr、Inspector、CLI、LSP 与配置
        # 控制台抵达终端，在 GBK 等窄代码页上必成乱码。注释、Doxygen 文档块与 Python docstring
        # 不受限。功能必需的中文数据（CJK 断言素材、locale 输出、上屏 demo 文案、
        # 着色器源码注释、正则语义片段）就地用 `CJK-LITERAL: <reason>` 标记豁免；文件级白名单条目
        # 一旦不再命中任何诊断即由 LIT-2 判红灯。门禁自身输出全 ASCII（非 ASCII 转义成 \uXXXX）。
        add_test(NAME check_no_cjk_literals
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_no_cjk_literals.py"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 幽灵门禁守护：文档声明为现役的 CTest 名必须在本次构建里真实注册。以显式审定的
        # declared_gates.txt 为基准（不扫文档裸名：全量审计 21 个未注册名里 20 个是示例 /
        # 历史 / 规划 / 误抓），declared_gates_exemptions.txt 逐条写明豁免理由；清单为空、
        # 解析不到任何注册名、声明名未注册、名字同时进清单与豁免表一律硬失败。
        # 注册真值取本构建目录的 CTestTestfile.cmake，故需把构建目录作位置参数传入。
        add_test(NAME check_declared_gates
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_declared_gates.py" "${CMAKE_BINARY_DIR}"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 版本台账守护：third_party/ 全是整树 vendored、无包管理清单，包管理器与
        # dependabot 的 C++ ecosystem 都看不到它们，版本只能靠机器可读清单表达。
        # 以 codespec/third_party_versions.json 为唯一真值源，逐条按声明的正则从
        # vendored 源码解析版本并比对；清单为空、缺字段、正则 0 命中、版本漂移、
        # 覆盖不全（新增库漏登）、libjpeg-turbo 的 CMake 镜像不一致一律硬失败。
        add_test(NAME check_third_party_versions
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_third_party_versions.py" --root "${AURORA_SOURCE_DIR}"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # workflow YAML 守护：ci-matrix.yml 只在注释里写「env 折叠标量内禁 # 注释行」这条纪律，
        # 无任何强制（release.yml 的 run: | 里 # 是合法 shell 注释，不能一刀切）。此门禁把
        # 危险组合钉死：只查 env: 下折叠标量的 # 行，另做不依赖 PyYAML 的结构自检（顶层键、
        # tab 缩进、重复键、零命中守卫）；PyYAML 可用时追加 safe_load 解析。
        add_test(NAME check_workflow_yaml
                COMMAND ${PYTHON3_EXE} "${_check_dir}/check_workflow_yaml.py" --root "${AURORA_SOURCE_DIR}"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
        # 统计比较载体的注入变异自证：同码 A/A 恒定通过、确定性退化转红、重复不足判噪声不足、
        # 跳过 / 跨桶 / 基线篡改与缺失判数据缺失、显式种子可复现。属普通 CTest 用例，
        # 不进 declared_gates.txt 现役一票否决门禁声明集合。
        add_test(NAME bench_compare_selftest
                COMMAND ${PYTHON3_EXE} "${_check_dir}/bench_compare.py" selftest
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
    endif ()
