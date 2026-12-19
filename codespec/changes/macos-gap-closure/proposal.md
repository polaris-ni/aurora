# CHG-172 macOS 平台缺口收口：存储加密 · TLS PEM 身份 · wgpu 探针 · CI 覆盖

| 字段 | 值 |
| :--- | :--- |
| 变更编号 | CHG-172 |
| 提出日期 | 2026-12-17 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/storage/detail/crypto_platform.cpp`（新增 macOS CommonCrypto AEAD 与 Keychain 密钥库腿）、`tests/unit/utest_storage_crypto.cpp`、`CMakeLists.txt`（Apple 链 Security / CoreFoundation 框架）、`src/aurora/net/tls_securetransport.cpp`（PEM 客户端身份 → SecIdentityCreate）、`tests/unit/utest_net_tls.cpp`（PEM 用例在 macOS 腿转正）、`tools/verify/macos_wgpu_live_probe.mm` 与 `cmake/AuroraVerifyMacos.cmake`（新增 wgpu 探针）、`tools/verify/run_macos_probes.sh`、`.github/workflows/ci.yml`（macOS asan / tsan / coverage 作业与探针步骤、lint-macos 全量口径）、`cmake/AuroraInstrumentation.cmake` 与 `tools/coverage/coverage_report_llvm.sh`、`tools/check/tsan_gate.sh`、`codespec/` 对应规格与 `CHANGELOG.md`。不改公共 API 签名、错误码与存储线格式 |

## 动机

1. **存储静态加密在 macOS 整体不可用**：libcrypto dlopen 因 macOS 26 dyld 对第三方签名库 abort 而关闭，`cipher_backend = "none"`；Keychain 密钥库一直「待建」，`keystore_backend = "none"`。macOS 用户只能走 `HostProvided` 或 `custom_sealer`，是当前唯一会让整块功能拿不到的硬缺口。
2. **SecureTransport 无法安装 PEM 客户端身份**：`client_certificate_pem` / `client_private_key_pem` 直接回 `net-platform-unavailable`，默认 macOS 系统栈上 PEM 形态 mTLS 不可用（仅 PKCS#12 可走）。
3. **wgpu macOS 宿主面没有真机探针**：Win32 / X11 / Wayland 各有 wgpu 探针，macOS 只有编译与跳过证据；且规格把 wgpu 家族共性的「GPU 模式无 CPU 帧读回」记成 macOS 特有措辞，口径失真。
4. **macOS 验证覆盖偏窄**：CI 的 macOS 腿无 ASan / TSan / coverage 作业；`lint-macos` 只扫平台标记 TU 而非全量编译库；ObjC++ 真机探针在 CI 只编不跑；多条真机人工段长期停留在「待有桌面会话的 macOS 环境」。

## 变更内容

1. **存储加密 macOS 腿**：公开 CommonCrypto 无 GCM API，`crypto_platform.cpp` 的 macOS 分支用 CommonCrypto AES-256-ECB 单块原语 + 仓内 GCTR（计数器模式）/ GHASH 组合为 AES-256-GCM（96-bit nonce / 128-bit tag / AAD / 常量时间核验），`cipher_backend = "commoncrypto"`；Keychain 密钥库用 Security.framework `SecItemAdd` / `SecItemCopyMatching` / `SecItemDelete`（`kSecClassGenericPassword`，service `org.aurora.StorageMasterKey`，account 为门面传入的密钥标识），`keystore_backend = "keychain"`，无默认 keychain 时如实回 `none`。Apple 目标无条件链 Security / CoreFoundation 框架。
2. **SecureTransport PEM 身份**：解析 `PRIVATE KEY`（PKCS#8，RSA / EC）、`RSA PRIVATE KEY`、`EC PRIVATE KEY`，经 `SecKeyCreateWithData` 造 `SecKeyRef`、`SecCertificateCreateWithData` 造叶证书、公钥与证书配对校验、`SecIdentityCreate` 造内存身份，`SSLSetCertificate` 装 `[identity, 其余链证书…]`；错误码与错误文案对齐现有单测（错配点名 `does not match the client certificate`，无证书点名 `holds no usable X.509 certificate`）。
3. **wgpu macOS 真机探针**：新增 `tools/verify/macos_wgpu_live_probe.mm` 并登记 `aurora_verify_macos_wgpu`，覆盖 GPU 激活、软件上屏计数为零、帧计数递增、缩放后继续上屏、GPU 模式 `data()==nullptr` / 截图回退口径；把「GPU 模式无 CPU 读回、透明 + wgpu 未申报支持」在文档中统一为 wgpu 家族共性边界。
4. **CI 与验证覆盖**：新增 `asan-macos` / `tsan-macos` / `coverage-macos` 作业（新增 POSIX 版 `coverage_report_llvm.sh`，`AuroraInstrumentation.cmake` 按平台选脚本，`tsan_gate.sh` 并行度跨平台）；`lint-macos` 扩到 macOS 全量编译库（DEBUG OFF/ON 两遍）；新增 `run_macos_probes.sh` 在 CI 执行全部 macOS 探针（0 通过 / 2、3 记环境跳过 / 1 失败）；规格与工具文档同步改写。
5. **OS 固化限制不改代码**：URL scheme / 文件关联运行期撤销、SingleInstance 恒 Primary、RunAtLogin 13+ 与沙盒限制、通知包限制与 timeout / urgency 限制、font_scale 恒 1.0、CSD 退化 SSD、截图不含标题栏、Filter::name 不消费、剪贴板轮询延迟等，保持规格如实申报。

## 验收判据

1. 本机 macOS 会话下 `storage_crypto_capabilities()` 报 `cipher_backend="commoncrypto"`、`keystore_backend="keychain"`；`utest_storage_crypto` 全绿（含 NIST AES-256-GCM 已知答案向量、Keychain 跨实例持久化、文件 / SQLite 加密往返与篡改拒绝），测试条目收尾清理。
2. `utest_net_tls` 在 macOS 默认 SecureTransport 腿全绿，三个 PEM 客户端身份用例不再 SKIP；错配与无证书两条按既有错误码与文案拒绝。
3. `aurora_verify_macos_wgpu` 在本机构建并运行（有 Metal adapter 时退出码 0；无 adapter 时按探针约定退出码 2 并如实记录），规格探针表同步。
4. `ctest` 中全部 `check_*` 文档 / 平台宏 / 提案 / 手工测试格式门禁全绿；`format-check` 通过；改动文件 clang-tidy 无告警；`check_change_proposals` 接受本提案并可归档。
5. CI 工作流与脚本静态校验通过（YAML 可解析、shell 语法检查）；本机以等价命令实测 `coverage_report_llvm.sh`、`tsan_gate.sh`（若环境支持）与 `run_macos_probes.sh` 并记录结果；GitHub Actions 远端执行无法在本机验证，如实标注。

## 回写落点

- `codespec/specification/06-app-platform.md` §9.2（存储加密能力与 Keychain / CommonCrypto 口径）、§8.8.20（SecureTransport PEM 身份限制条目改写）。
- `codespec/specification/03-layout-render.md`（wgpu macOS 探针与读回口径统一为 wgpu 家族边界）。
- `codespec/specification/08-tooling.md`（CI 能力边界、macOS 作业与探针表、lint-macos 全量口径）。
- `codespec/BUILD_OPTIONS.md`（探针清单与 lint-macos 覆盖范围描述）。
- `codespec/ARCHITECTURE.md`（§4.8 存储加密密钥库、§14 CI 作业矩阵）。
- `codespec/manual-test/`（macOS 探针实测记录与待环境项）。
- 根目录变更记录 CHANGELOG.md 的 `[Unreleased]` 登记本批新增与修复。

## 实施记录

- **存储加密**：`src/aurora/storage/detail/crypto_platform.{h,cpp}` 落 macOS 分支与 `keystore_delete`；`utest_storage_crypto` 14/14 PASS（日志 `cipher=1 keystore=1 cipher_name=commoncrypto keystore_name=keychain`），新增 NIST SP 800-38D TC13/14/15 向量、篡改拒绝与 keychain 清理。`CMakeLists.txt` 的 APPLE 目标链 Security / CoreFoundation。
- **SecureTransport PEM**：`src/aurora/net/tls_securetransport.cpp` 落 PKCS#8 / RSA PKCS#1 / EC SEC1（RSA / P-256 / P-384 / P-521）私钥解析、公钥配对校验、`SecIdentityCreate` + `SSLSetCertificate` 链装配，加密块与不支持曲线显式拒；删早退 `net-platform-unavailable`。`utest_net_tls` 全量 27 passed / 2 skipped（两条为缺可选 TLS 后端与 LibreSSL `req` 无过期日期选项的既有环境跳过），三个 PEM 用例转正。附带修复：`tests/framework/tls_peer.h` 信任根补 `clientAuth` EKU（SecureTransport 策略与 OpenSSL 3 链用途校验共用）、LibreSSL 宿主回落 `tests/framework/tls_peer_server.py`（标准库 ssl 反向回显）以及 `hex_status` 缓冲区由 16 扩到 32 避免 64 位负状态码截断。
- **wgpu 探针与实现修正**：`tools/verify/macos_wgpu_live_probe.mm` 编译通过，`build-macos-full/aurora_verify_macos_wgpu` 退出码 0、全部断言 PASS；探针暴露并修正 `WgpuMacOSSurface` 未覆盖 `set_size` 转发内嵌宿主的缺陷（`include/aurora/window/wgpu_macos_surface.h`）。
- **本机全量验证**：`build-macos-full`（VERIFY_TOOLS / MACOS / GLFW / GPU_WGPU / DEBUG / AUDIO / SQLITE / WEBVIEW / 三图片解码 / PROFILING / TRACING）全量构建通过；`ctest -LE e2e` 501/501 PASS；`tools/verify/run_macos_probes.sh build-macos-full` 15/15 PASS（含 14 枚 `aurora_verify_macos_*`、CoreAudio 与 WKWebView 探针）；同时修正 `aurora_verify_macos_drag` 在 ARC 下 `NSWindow` 重复释放（`releasedWhenClosed` 默认 YES 再被 ARC 释放）导致的退出段错误，30 项断言后退出码 0。
- **CI / 验证覆盖**：`.github/workflows/ci.yml` 经 `/usr/bin/ruby -ryaml` 解析通过（22 个 job），新增 `asan-macos` / `tsan-macos` / `coverage-macos`；`lint-macos` 改为全量编译库两遍（`build-lint` / `build-lint-dbg`，均显式关 PCH，仅构建 `lint-prereq`）；backends macOS 增加 `run_macos_probes.sh` 步骤；`cache-prune` 依赖同步补齐。`coverage_report_llvm.sh`、`llvm_cov_aggregate.py`、`run_macos_probes.sh` 语法校验通过；本机实测 `coverage` 目标见下。静态门禁 `check_change_proposals` / `check_codespec_xref` / `check_code_doc_sync` / `check_manual_test_format` / `check_workflow_yaml` / `check_platform_macros` / `check_no_cjk_literals` / `check_nolint_layout` / `check_no_hardcoded_paths` / `check_declared_gates` / `check_umbrella_header` 全绿。本机复核：以 CLion 随附 clang-tidy（LLVM 24）配 `--target` / SDK sysroot 对改动 TU 与新增探针分析，修复本变更引入的告警后改动文件 0 finding（其余仅余未改动历史头文件告警，属工具版本差异）；`xcrun clang-format`（21.0.0）经 `tools/check/run_clang_format.py` 全仓 1439 文件 0 差异（恢复生成器改写前的 `error_codes.gen.h` 后）；`build-macos-full` 重新增量构建通过，`ctest -LE e2e` 501/501 PASS、`run_macos_probes.sh` 15/15 PASS、11 项静态门禁全绿。
- **覆盖率目标实测**：`build-macos-coverage`（`AURORA_ENABLE_COVERAGE=ON`，Clang source-based，无 PCH）构建并运行 `cmake --build build-macos-coverage --target coverage` 退出码 0：ctest 501/501 PASS，`llvm-cov report` 覆盖 `src/aurora` + `include/aurora` 534 文件、总行覆盖 80.81%，`llvm_cov_aggregate.py` 产出 `coverage.csv` 与 `coverage.html`（201 个文件低于 90% 阈值按清单打印，不使目标失败），`llvm-cov show -format=html` 生成 `coverage-html/`。无 PCH 的覆盖率构建顺带暴露并修正 `src/aurora/app/detail/macos_clipboard.h` 缺 `<cstdint>` 依赖 PCH 的问题，使覆盖率和 ASan 作业可独立编译。