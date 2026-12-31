# ============================================================
# AuroraTestRunner.cmake — runner 目标、分片与用例注册（由 AuroraTests.cmake 在原有位置 include）
# ------------------------------------------------------------
# include() 不创建新作用域：父模块的变量、函数与目标在此直接可见；
# 本文件的内容按原顺序整段拆出，include 顺序即原定义顺序。
# ============================================================

    # ---- 分片（AURORA_TEST_SHARDS）：N=1 单 runner（默认，单次链接）；N>1 按 Suite 稳定散列拆 N 个 runner ----
    # 散列取自文件 stem（== Suite 名），同一 Suite 恒落同一分片；MD5 前 8 个十六进制位做桶号，
    # 稳定且与文件顺序无关。各分片 runner 均含完整框架源（各含唯一 main）。
    set(AURORA_TEST_SHARDS "1" CACHE STRING
            "Number of test runner shards; 1 = single runner, N>1 splits test sources across N runners by stable suite hash")
    if (NOT AURORA_TEST_SHARDS MATCHES "^[1-9][0-9]*$")
        aurora_error("AURORA_TEST_SHARDS must be a positive integer (got '${AURORA_TEST_SHARDS}')")
    endif ()

    # ---- 测试用例 TU 的优化级别（AURORA_TEST_OPT_LEVEL，非开关、缓存字符串）----
    # 用例是正确性校验而非性能热点：热点全在 -O3 的 aurora 库与三方文本光栅内，
    # 以构建类型默认档（Release = -O3）编译 400+ 个用例 TU，实测占全量构建 CPU
    # 时间的一半以上，而库侧一行不变。降档只改用例 TU 自身的代码生成速度，不触碰
    # 任何 ABI 相关标志（异常 / RTTI / NDEBUG / C++ 标准与库逐项一致），语义等价。
    # 取值：auto（缺省）= 优化构建（非 Debug）按 -O1 编用例、Debug 维持 -O0
    # （保住 hybrid debug「消费者目标可单步」口径；多配置生成器、MSVC 系旗标与
    # 消费者 PCH 开启下不注入，理由见 _aurora_configure_runner 内应用处）；
    # 0-3 = 显式档位（GCC/Clang: -O0..-O3；MSVC: /Od../O2，无 /O3；恒注入——
    # MSVC Debug 配置下 /O1../O2 与默认 /RTC1 并存会 D8016，需要时先摘除 /RTC1；
    # 消费者 PCH 门下不注入并发 WARNING，原因同 auto 条件④）；none = 永不覆盖。
    set(AURORA_TEST_OPT_LEVEL "auto" CACHE STRING
            "Optimization level for test-case TUs: 'auto' (default) = -O1 in optimized single-config non-MSVC builds without consumer PCH, build-type default otherwise; 0-3 = explicit (not applied under consumer PCH); 'none' = never override")
    if (NOT AURORA_TEST_OPT_LEVEL MATCHES "^(auto|none|[0-3])$")
        aurora_error("AURORA_TEST_OPT_LEVEL must be 'auto', 'none' or 0-3 (got '${AURORA_TEST_OPT_LEVEL}')")
    endif ()

    # E2E 用例的看门狗超时（ms）。runner 默认 timeout_ms=0 即不设限，而真实窗口事件循环
    # 一旦挂起就没有兜底（不设 CTest TIMEOUT 属性先例），故由下方两条 add_test 注册循环
    # 按 stem 前缀 etest_ 显式注入 --timeout；到点 runner 先写报告再以退出码 3 结束。
    set(AURORA_E2E_TIMEOUT_MS "60000" CACHE STRING
            "Watchdog timeout (ms) injected via --timeout for etest_ (real backend) cases")

    # 需看门狗兜底的非 E2E 用例清单（stem 精确匹配，分号分隔）。
    # itest_gl_golden 在 macOS GitHub runner 的 WindowServer 会话偶发不稳定时，glfwInit /
    # glfwCreateWindow 会在 AppKit 握手处无限阻塞（2026-12-22 fast-macos 实锤：同 runner
    # 上次 1.63s Passed，本次挂 2h 被 job 超时取消）；runner 默认不设限时进程级无兜底，
    # 整个 ctest 被这一个用例拖死。注入 --timeout 后 watchdog 线程到点 std::_Exit(3)，
    # 用例记超时失败（FAIL）而非挂死，job 可继续编排后续用例。
    set(AURORA_WATCHDOG_CASES "itest_gl_golden" CACHE STRING
            "Semicolon-separated itest_/utest_ stems that need runner --timeout watchdog (real-GL/GPU window init can hang on headless CI sessions)")
    # Emscripten 单线程构建没有 std::thread（TimeoutWatchdog 构造会抛 system_error 直接终止 runner），
    # 且 wasm 无真实 GLFW 窗口挂起问题，故 wasm ctest 不注入 --timeout。
    if (EMSCRIPTEN)
        set(_aurora_watchdog_cases "")
    else ()
        set(_aurora_watchdog_cases "${AURORA_WATCHDOG_CASES}")
    endif ()

    # runner 目标统一配置（分片共享）：链接 aurora + C++20 + 消费者 PCH + 告警；
    # tests/ 供框架头解析，
    # examples/demos 供 E2E 用例包含与 demo 同源的场景头（scenes/*.h）；
    # tools/include 复用 known_enums.h 等 SSOT，tests/support 为测试公共设施；
    # tools/servers 供 header-only 的工具侧客户端（inspector_client.h）被真代码单测——
    # 复制一份最小客户端只会测到副本，测不到那个「超时选项按平台不同形」的回归位。
    # src/ 让**零平台依赖**的内部折算单元（如 window/detail/ime_composition.h）可被无头单测
    # 直接断言——平台专属实现仍在后端宏门控内，测试包含不到也不会引 <windows.h>。
    # 属性面「全量类型 × 三种生成风格」编译矩阵：.inc 由 gen_codegen_matrix 按 aurora_api.json 发射，
    # 被 tests/integration/itest_codegen_matrix.cpp 直接 include——于是「产物可编译」由编译器判定，
    # 而不是字符串比对。产物当前编不过的类型登记在 tools/gen/codegen_matrix_exemptions.txt，
    # 生成器把它们写进独立的豁免表，测试断言其显式在册（不允许静默跳过）。
    # 类型清单与 check_api_schema_sync 同源（都读 aurora_api.json），故新增控件自动进矩阵。
    set(AURORA_CODEGEN_MATRIX_DIR "${CMAKE_BINARY_DIR}/generated")
    set(AURORA_CODEGEN_MATRIX_INC "${AURORA_CODEGEN_MATRIX_DIR}/codegen_matrix.inc")
    # 目录在 configure 期就建出来：上面那条 include 路径对**每个** runner TU 生效，而 lint 腿
    # 只配不编（生成目标不会跑）——目录不存在时 `run_clang_tidy.py --emscripten` 的 argv 校验会
    # 判「include dir missing」整片拒跑（实测 wasm lint 腿 458 条受影响）。生成命令自己的
    # make_directory 照旧保留：真跑生成时该目录一定在。
    file(MAKE_DIRECTORY "${AURORA_CODEGEN_MATRIX_DIR}")
    if (TARGET gen_codegen_matrix)
        add_custom_command(
                OUTPUT "${AURORA_CODEGEN_MATRIX_INC}"
                COMMAND ${CMAKE_COMMAND} -E make_directory "${AURORA_CODEGEN_MATRIX_DIR}"
                COMMAND gen_codegen_matrix
                        "${AURORA_SOURCE_DIR}/aurora_api.json"
                        --out "${AURORA_CODEGEN_MATRIX_DIR}"
                        --exempt "${AURORA_SOURCE_DIR}/tools/gen/codegen_matrix_exemptions.txt"
                DEPENDS gen_codegen_matrix
                        "${AURORA_SOURCE_DIR}/aurora_api.json"
                        "${AURORA_SOURCE_DIR}/tools/gen/codegen_matrix_exemptions.txt"
                COMMENT "Generating the codegen compile matrix (registered widget types x 3 generation styles)"
                VERBATIM)
        add_custom_target(codegen_matrix_inc DEPENDS "${AURORA_CODEGEN_MATRIX_INC}")
    endif ()

    function(_aurora_configure_runner tgt)
        aurora_setup_consumer_target(${tgt}
                "${CMAKE_CURRENT_SOURCE_DIR}/tests"
                "${CMAKE_CURRENT_SOURCE_DIR}/examples/demos")
        target_include_directories(${tgt} PRIVATE
                "${AURORA_SOURCE_DIR}/tools/include"
                "${AURORA_SOURCE_DIR}/tools/servers"
                "${AURORA_SOURCE_DIR}/src"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/support"
                "${AURORA_CODEGEN_MATRIX_DIR}")
        # 库侧差异，聚合后收敛到 runner 一处：
        #   shcore — dpi_awareness 用例（GetDpiForWindow 等）高 DPI 回归；inspector — 检视 server pimpl 实现；
        #   -ffp-contract=off — 标量黄金参考禁 FMA 收缩（目标级应用：仅禁收缩，语义安全）。
        # ws2_32 不再散挂 runner：Inspector 传输全部经核心公共层 aurora::net，
        # 由 `aurora` 的 PUBLIC ws2_32 传导，与 AURORA_BUILD_INSPECTOR_SERVER 开关无关。
        if (WIN32)
            # oleacc —— E2E 平台语义通道（tools/include/e2e/uia_client.h）与探针
            # aurora_verify_win32_ua 同一依赖口径（IID_IUIAutomation 等 COM 符号面）。
            target_link_libraries(${tgt} PRIVATE shcore oleacc)
        endif ()
        if (TARGET aurora_inspector_server)
            target_link_libraries(${tgt} PRIVATE aurora_inspector_server)
        endif ()
        # SIMD 恒开：-ffp-contract=off 无条件注入，保证测试侧与库侧逐位一致的前提不随开关消失。
        if (CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
            if (CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
                # clang-cl 前端不认裸 `-ffp-contract=off`（-Werror 下直接报错），须经 `-clang:` 透传，
                # 口径与库侧 AuroraSimd.cmake 一致。
                target_compile_options(${tgt} PRIVATE -clang:-ffp-contract=off)
            else ()
                target_compile_options(${tgt} PRIVATE -ffp-contract=off)
            endif ()
        elseif (CMAKE_CXX_COMPILER_ID MATCHES "MSVC")
            target_compile_options(${tgt} PRIVATE /fp:precise)
        endif ()
        # GCC 16 的 -Wmaybe-uninitialized 对 std::variant / std::optional 联合存储析构路径的
        # 误报（实测触发形态：i18n 值类型 fixture 的 vector<MessageArg> 初始化列表构造与值
        # 拷贝链——MessageArg / LocalizedString / TextSpan 的拷贝及临时量销毁；销毁按 variant
        # 索引 / optional 表态标志进行，不可能销毁未构造对象；同一 TU 以 -fno-inline 复编告警
        # 即消失，属分析器跨内联帧丢失联合成员活跃性）。告警链全部落在 libstdc++ 系统头内、
        # 无用户代码锚点，TU 内 #pragma GCC diagnostic 的文件级 / 语句级 / 包含前后各形态实测
        # 均无法抑制，仅命令行 -Wno- 有效；按上方「聚合后收敛到 runner 一处」的既定口径在目标
        # 级关闭该告警组。aurora 库目标无此触发形态、保持该告警组全武装。
        if (CMAKE_CXX_COMPILER_ID MATCHES "GNU")
            target_compile_options(${tgt} PRIVATE -Wno-maybe-uninitialized)
        endif ()
        # 测试框架的用例注册对象以匿名命名空间里的 fixture 类型作 CaseBase<> 模板实参（框架
        # 规定的文件内注册形态，注册对象本身也是文件内静态对象），GCC 16 判「基类具内部链接」
        # 报 -Wsubobject-linkage——属形态性告警而非真实 ODR 风险：该模板特化只在单个 TU 内
        # 使用，不会跨 TU 合并。与上一条同口径收敛到 runner 一处，库目标保持全武装。
        if (CMAKE_CXX_COMPILER_ID MATCHES "GNU")
            target_compile_options(${tgt} PRIVATE -Wno-subobject-linkage)
        endif ()
        # 测试用例 TU 优化级别（AURORA_TEST_OPT_LEVEL，定义处有完整理由）：
        # target_compile_options 追加在命令行末尾，覆盖构建类型默认 -O3——
        # 与 Debug hybrid 给库覆写 -O3 同一机制。
        # auto 的注入条件（三条同时满足，缺一不注入）：
        #   ① configure 期构建类型非 Debug——Debug 维持 -O0，保住 hybrid debug
        #      「消费者目标可单步」口径（与 cmake/AuroraCompiler.cmake 的 Debug 优化块对偶：那块抬库、这块不碰消费者）；
        #   ② 单配置生成器——多配置（VS）下 CMAKE_BUILD_TYPE 被强制成 Release、configure 期
        #      判不出 Debug 配置，而 CMake Debug 默认含 /RTC1，与 /O* 并存是 MSVC D8016
        #      硬错误（cmake/AuroraMSVC.cmake 的 Debug hybrid 前置同款坑；CI windows-msvc-debug
        #      正是 VS 生成器 + --config Debug 的形态，注入即红灯）；
        #   ③ 非 MSVC 系旗标（MSVC / clang-cl）——其优化构建默认档本就是 /O2 而非 -O3，
        #      降到 /O1 是净降级，实测口径（-O3 → -O1 省 27% CPU）不成立；
        #   ④ 消费者共享 PCH 关闭（NOT AURORA_PCH_ENABLED）——consumer PCH 按构建类型
        #      默认档编译、且被 demo/工具/测试全部消费者共用，clang 要求 TU 与 PCH 的
        #      优化档一致：emscripten 直接报 "OptimizationLevel differs in precompiled
        #      file" 硬错（CI wasm 两个作业实测红灯），vanilla clang（macOS-clang）虽仅
        #      -Winvalid-pch 警告回退文本包含，但全部 runner TU 静默失去 PCH——两种
        #      形态都不取，故 PCH 门下整体不注入（PCH 仅对 clang 系默认开：GCC 与
        #      插桩构建本就关闭，门控见 cmake/AuroraPCH.cmake 与
        #      BUILD_OPTIONS.md §2.2）。
        # 显式档位（0-3）同样受 ④ 约束：PCH 门下不注入并发 WARNING——请求无法兑现，
        # 静默跳过即是假绿；auto/none 无请求意味，静默跳过。
        set(_aurora_test_opt "")
        if (AURORA_TEST_OPT_LEVEL STREQUAL "auto")
            if (NOT CMAKE_BUILD_TYPE STREQUAL "Debug"
                    AND NOT CMAKE_CONFIGURATION_TYPES
                    AND NOT (CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC"
                    OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
                    AND NOT AURORA_PCH_ENABLED)
                set(_aurora_test_opt "1")
            endif ()
        elseif (AURORA_TEST_OPT_LEVEL MATCHES "^[0-3]$")
            if (AURORA_PCH_ENABLED)
                aurora_warn("AURORA_TEST_OPT_LEVEL=${AURORA_TEST_OPT_LEVEL} not applied: "
                        "the shared consumer PCH (AURORA_PCH_ENABLED) is built at the "
                        "build-type default optimization level and reused by all consumer "
                        "targets; clang requires TU and PCH optimization levels to match. "
                        "Use AURORA_TEST_OPT_LEVEL=none to silence this warning.")
            else ()
                set(_aurora_test_opt "${AURORA_TEST_OPT_LEVEL}")
            endif ()
        endif ()
        if (_aurora_test_opt)
            if (MSVC)
                if (_aurora_test_opt STREQUAL "0")
                    set(_aurora_test_opt_flag "/Od")
                elseif (_aurora_test_opt STREQUAL "3")
                    set(_aurora_test_opt_flag "/O2")  # MSVC 无 /O3：/O2 即最大化速度
                else ()
                    set(_aurora_test_opt_flag "/O${_aurora_test_opt}")
                endif ()
            else ()
                set(_aurora_test_opt_flag "-O${_aurora_test_opt}")
            endif ()
            target_compile_options(${tgt} PRIVATE ${_aurora_test_opt_flag})
        endif ()
        if (CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC" OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
            # /STACK：MSVC 系链接器（link.exe / lld-link）默认栈保留仅 1MB，而 JSON 解析器是
            # 递归下降（parse_value → parse_object/parse_array → parse_value），max_depth=512
            # 且深度检查在递归入口——拒绝深嵌套语料时会先扎满 512 层才折返；Debug + ASan 下
            # 每层帧肥大（红区 + 零内联），1MB 不够 ⇒ utest_json_conformance 的 must-reject /
            # implementation-defined 用例 SEGFAULT（windows-llvm 实测；本地 clang++ Debug+ASan
            # 复现，llvm build 的链接器是 lld-link）。MinGW(ld)/POSIX 默认栈更大且帧更瘦，
            # 实测无感，不动。16MB ≈ 实测溢出点的 16 倍余量，栈保留只是虚拟地址空间，提交按需。
            # 前端差异：clang-cl / MSVC 直接吃 /STACK:；GNU 前端（clang++ 驱动 lld-link）须经
            # -Wl, 透传，否则被当成本地文件名报 no such file or directory。
            if (CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
                target_link_options(${tgt} PRIVATE /STACK:16777216)
            else ()
                target_link_options(${tgt} PRIVATE "-Wl,/STACK:16777216")
            endif ()
        endif ()
        if (EMSCRIPTEN)
            # NODERAWFS：Emscripten 默认 MEMFS，golden 基准 / 存储 / 临时文件等用例的
            # ifstream/ofstream 全落在内存盘，读不到仓库里的真实文件（表现为「文件不存在」
            # 而非断言失败）。NODERAWFS 让 node 直接透传宿主文件系统，与原生跑法语义一致。
            # 仅测试 runner 需要：库与其它 wasm 产物保持默认（浏览器中无宿主 FS 可透传）。
            #
            # --post-js wasm_noderawfs_cwd.js：NODERAWFS 在 Windows 宿主下 FS.cwd() 返回
            #   `D:\...`（盘符 + 反斜杠），musl getcwd 判 ENOENT → fs::current_path() /
            #   fs::absolute(相对路径) 全线失效（详见该文件头部注释）。Linux/macOS 宿主本
            #   就是 POSIX 形态，shim 为恒等变换。
            #
            # 堆增长按 -pthread 分叉：NODERAWFS 产物的堆默认不可增长（实测：带
            #   -sNODERAWFS=1 -O3 -fexceptions 时超过初始堆即 Aborted(OOM)，而不带 NODERAWFS
            #   的同源程序可增长），单线程腿保持 ALLOW_MEMORY_GROWTH=1 以容纳峰值用例。
            #   -pthread 腿改为链接期定容：共享内存在线程运行期增长会触发上游引擎缺陷——
            #   V8 Liftoff 缓存的内存边界在 memory.grow 后不刷新，另一线程的原子访问即 trap
            #   "memory access out of bounds"（Chrome 157 才修，Node 各 release 线均无修复）。
            #   全量 ctest 实测堆峰值约 84MiB，定容 256MiB 留 3 倍余量，运行期不再发生增长；
            #   若峰值估计不足，emscripten 直接 OOM 报错而非带着失效边界继续跑，失败形态可诊断。
            #   单线程腿无共享内存、浏览器产物不走 NODERAWFS，均不受该缺陷影响。
            target_link_options(${tgt} PRIVATE
                    -sNODERAWFS=1
                    # STACK_SIZE：Emscripten 3.1.27+ 默认栈仅 64KB，而 JSON 解析器是递归下降
                    # （sax.cpp emit_value → emit_object/emit_array → emit_value(depth+1)），
                    # max_depth 默认 512 且深度检查在递归入口——会先扎满 512 层才折返；每层帧携带
                    # Result<bool>（variant 里的 Error 含 7 个 std::string，单帧 200+ 字节），
                    # 512 层双帧 ≈ 200KB+，远超 64KB ⇒ wasm 下表现为 RuntimeError: memory access
                    # out of bounds（栈溢出的 wasm 形态）。native 栈 8MB 无感，仅 wasm 需要显式放大；
                    # 4MB = 实测需求（200KB+）的 8 倍余量，定容后的初始内存足够容纳。
                    -sSTACK_SIZE=4194304
                    "--post-js=${AURORA_SOURCE_DIR}/tests/support/wasm_noderawfs_cwd.js")
            if (AURORA_ENABLE_WASM_PTHREADS)
                target_link_options(${tgt} PRIVATE
                        -sALLOW_MEMORY_GROWTH=0
                        -sINITIAL_MEMORY=268435456)
            else ()
                target_link_options(${tgt} PRIVATE -sALLOW_MEMORY_GROWTH=1)
            endif ()
        endif ()
    endfunction()

    set(_runner_targets "")
    if (AURORA_TEST_SHARDS EQUAL 1)
        add_executable(aurora_test_runner ${AURORA_TEST_SOURCES})
        _aurora_configure_runner(aurora_test_runner)
        list(APPEND _runner_targets aurora_test_runner)

        # CTest 注册：每条用例 = runner --run=<stem>（进程隔离，文件级粒度）。
        # E2E（etest_）用例额外注入看门狗超时与 LABELS e2e：真实窗口事件循环挂起时 runner
        # 默认不设限，须显式设限；标签供 `ctest -L e2e` 按层独立编排。
        # AURORA_WATCHDOG_CASES 清单（如 itest_gl_golden）同样注入 --timeout：真实 GL/GPU
        # 建窗在无头 CI 会话偶发阻塞时，进程级看门狗兜底，避免单个用例拖死整批 ctest。
        foreach (tst ${AURORA_TEST_CASE_SOURCES})
            get_filename_component(tname ${tst} NAME_WE)
            if (tname MATCHES "^etest_")
                add_test(NAME ${tname} COMMAND aurora_test_runner --run=${tname}
                        --timeout=${AURORA_E2E_TIMEOUT_MS})
                set_tests_properties(${tname} PROPERTIES LABELS "e2e")
            elseif (tname IN_LIST _aurora_watchdog_cases)
                add_test(NAME ${tname} COMMAND aurora_test_runner --run=${tname}
                        --timeout=${AURORA_E2E_TIMEOUT_MS})
            else ()
                add_test(NAME ${tname} COMMAND aurora_test_runner --run=${tname})
            endif ()
        endforeach ()
    else ()
        # 桶分配：stem → MD5 前 8 位 % N（稳定散列，与 GLOB 顺序无关）。
        math(EXPR _last_shard "${AURORA_TEST_SHARDS} - 1")
        foreach (k RANGE ${_last_shard})
            set(_shard_sources_${k} "")
            set(_shard_stems_${k} "")
        endforeach ()
        foreach (tst ${AURORA_TEST_CASE_SOURCES})
            get_filename_component(tname ${tst} NAME_WE)
            string(MD5 _md5 "${tname}")
            string(SUBSTRING "${_md5}" 0 8 _hex)
            math(EXPR bucket "0x${_hex} % ${AURORA_TEST_SHARDS}")
            list(APPEND _shard_sources_${bucket} ${tst})
            list(APPEND _shard_stems_${bucket} ${tname})
        endforeach ()
        foreach (k RANGE ${_last_shard})
            set(_tgt aurora_test_runner_s${k})
            add_executable(${_tgt} ${AURORA_TEST_FRAMEWORK_SOURCES} ${_shard_sources_${k}})
            _aurora_configure_runner(${_tgt})
            list(APPEND _runner_targets ${_tgt})
            # CTest 用例名带分片号（<stem>_s<k>）：文件级粒度下 stem 全局唯一，编号仅为可读性。
            # etest_ 的超时与 LABELS 注入与单 runner 分支同口径（分片下 etest_ 会被散列到
            # 不同 runner，故按层编排须用 `ctest -L e2e`，不能按 runner 挑）。
            # AURORA_WATCHDOG_CASES 清单同样按 stem 注入 --timeout，与单 runner 分支同口径。
            foreach (tname ${_shard_stems_${k}})
                if (tname MATCHES "^etest_")
                    add_test(NAME ${tname}_s${k} COMMAND ${_tgt} --run=${tname}
                            --timeout=${AURORA_E2E_TIMEOUT_MS})
                    set_tests_properties(${tname}_s${k} PROPERTIES LABELS "e2e")
                elseif (tname IN_LIST _aurora_watchdog_cases)
                    add_test(NAME ${tname}_s${k} COMMAND ${_tgt} --run=${tname}
                            --timeout=${AURORA_E2E_TIMEOUT_MS})
                else ()
                    add_test(NAME ${tname}_s${k} COMMAND ${_tgt} --run=${tname})
                endif ()
            endforeach ()
        endforeach ()
        aurora_log("Tests: sharded runners = ${AURORA_TEST_SHARDS}")
    endif ()

    # ---- 框架自检：验证注册 / 断言 / 异常隔离 / 退出码协议 ----
    # 使用内建 synthetic 用例，不消费注册表，故不干扰 registry_integrity；分片时跑 0 号分片。
    list(GET _runner_targets 0 _first_runner)
    if (TARGET codegen_matrix_inc)
        foreach (_tgt ${_runner_targets})
            add_dependencies(${_tgt} codegen_matrix_inc)
        endforeach ()
    endif ()
    add_test(NAME framework_selftest COMMAND ${_first_runner} --selftest)

    # 完整性守护（TEST-R6，用例级）：runner --list 与测试源中的用例宏逐用例比对，
    # 含「TEST_P 漏 INSTANTIATE → 静默不运行」检测；比对逻辑见
    # tools/check/check_test_registry.py（无 python 时不注册，与其他 check_* 门禁一致）。
    # 分片时脚本对各 runner --list 取并集后比对（脚本 --runner 可重复传入）。
    if (PYTHON3_EXE)
        set(_registry_cmd COMMAND ${PYTHON3_EXE} "${AURORA_SOURCE_DIR}/tools/check/check_test_registry.py")
        # 交叉构建（Emscripten）下 runner 是 .js，不能直接 exec：把 CTest 同款模拟器
        # （Emscripten.cmake 设为 node）显式交给脚本前置到命令行。
        if (EMSCRIPTEN AND CMAKE_CROSSCOMPILING_EMULATOR)
            list(APPEND _registry_cmd --launcher "${CMAKE_CROSSCOMPILING_EMULATOR}")
        endif ()
        foreach (_tgt ${_runner_targets})
            list(APPEND _registry_cmd --runner "$<TARGET_FILE:${_tgt}>")
        endforeach ()
        list(APPEND _registry_cmd
                --tests-dir "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit"
                --tests-dir "${CMAKE_CURRENT_SOURCE_DIR}/tests/integration")
        # tests/e2e 与上方 GLOB 同口径：Emscripten / AURORA_BUILD_TESTS 非 ALL 下不纳入，
        # 否则脚本会扫到未进 runner 的 stem 而误报「suite contributes zero cases」。
        if (AURORA_BUILD_TESTS STREQUAL "ALL" AND NOT EMSCRIPTEN)
            list(APPEND _registry_cmd --tests-dir "${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e")
        endif ()
        add_test(NAME registry_integrity ${_registry_cmd}
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}")
    endif ()
