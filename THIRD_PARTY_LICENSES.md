# Third-Party Licenses

Aurora 在 `third_party/` 下以**仓库内源码**形式 vendored 以下第三方组件，并在 CMake 中经 `add_subdirectory` 编入静态库 `aurora`，使用源码构建，断网可构建、版本确定。下文逐条列出组件、用途、版本与许可全文索引。

> **版本真值源**：`codespec/third_party_versions.json` 是机器可读的单一版本真值源，覆盖 `third_party/` 全部顶层项；`tools/check/check_third_party_versions.py` 在每次静态门禁中把它与 vendored 源码逐条核对（版本漂移、漏登、正则空命中均硬失败）。本台账只承担用途与许可全文索引，版本号须与清单一致，升级依赖时先改清单。上游版本滞后由 `.github/workflows/sca.yml` 每周出报告供人工复核。

> 集成方式（CMake 顺序）：`zlib` → `libpng` → `freetype` → `harfbuzz`（libpng 经 `find_package(ZLIB REQUIRED)` 取 zlib；freetype 经 `find_package(PNG)` 取 libpng；harfbuzz 在 `if (TARGET freetype)` 时自动开启 `HB_HAVE_FREETYPE`），后三者 `target_link_libraries(aurora PUBLIC …)`。
> FreeType 关闭内置 bzip2/HarfBuzz 模块（`FT_DISABLE_BZIP2=ON`、`FT_DISABLE_HARFBUZZ=ON`），shaping 由 aurora 直链 `harfbuzz`；PNG 子模块由仓库内置 `third_party/zlib` + `third_party/libpng` 供给（`FT_DISABLE_PNG=OFF`）——CBDT 彩色位图字形（内嵌 PNG 图像）解码的硬前提。

---

## 1. FreeType — 字体栅格化

- **版本**：2.15.0（`third_party/freetype/include/freetype/freetype.h`：`FREETYPE_MAJOR=2` / `MINOR=15` / `PATCH=0`）
- **来源**：vendored 于 `third_party/freetype/`
- **用途**：将字体轮廓栅格化为位图（核心字渲染内核之一）
- **许可**：FreeType License（FTL，GPL 兼容的自由许可），全文见 `third_party/freetype/LICENSE.TXT`
- **内置解压**：FreeType 在 `src/gzip/` 内置 **zlib**（zlib 许可，见该目录 `zlib.h` 头注释）；bzip2 内置模块已禁用；PNG 子模块由外部内置的 `third_party/libpng` + `third_party/zlib` 供给（见第 16 / 17 节）
- **许可全文**

```
                  FreeType License
                  =================

                          2006-2010, 2012-2014 by
  David Turner, Robert Wilhelm, and Werner Lemberg


This  license is  derived  from the  MIT  X11  license ( Copyright
1996-2000, 2002, 2004  by  David Turner, Robert Wilhelm, and  Werner
Lemberg ) and listed below.

© 1996-2000, 2002, 2004  David Turner, Robert Wilhelm, and Werner Lemberg

Permission is hereby granted, free of charge, to any person obtaining a
copy of this software and associated  documentation files (the "Software"),
to deal in the Software without restriction, including without limitation
the rights to use, copy, modify, merge, publish, distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the
Software is furnished to do so, subject to the following conditions:

  o Redistribution of source code must retain this license file ("LICENSE")
    unaltered; any additions, deletions or changes to the original files
    must be clearly indicated in accompanying documentation.

  o Redistribution in binary form must provide a  copy of this license,
    or at least a pointer to where the license can be obtained if the
    binary is bundled with software that allows the user to reconstruct
    the original source code.

  o The name of the author may not be used to endorse or promote products
    derived from this software without specific prior written permission.

This software is provided "as is" and any warranties, express or implied,
including but not limited to the implied warranties of merchantability and
fitness for a particular purpose, are disclaimed. In no event shall the
author be liable for any direct, indirect, incidental, special, exemplary
or consequential damages (including, but not limited to, procurement of
substitute goods or services; loss of use, data, or profits; or business
interruption) however caused and on any theory of liability, whether in
contract, strict liability, or tort (including negligence or otherwise)
arising in any way out of the use of this software, even if advised of the
possibility of such damage.
```

---

## 2. HarfBuzz — 文本整形（shaping）

- **版本**：15.1.0（`third_party/harfbuzz/src/hb-version.h`：`HB_VERSION_MAJOR=15` / `MINOR=1` / `MICRO=0`）
- **来源**：vendored 于 `third_party/harfbuzz/`
- **用途**：OpenType 整形（GSUB/GPOS/复杂文种与连字/字距/OT 特性），aurora `FontEngine` 经 `hb_ft_font_create` + `hb_shape` 生成 `ShapedGlyph`
- **许可**：Old MIT License，全文见 `third_party/harfbuzz/COPYING`
- **构建范围**：关闭 subset / raster / vector / gpu / utils，仅编核心库（`harfbuzz` 目标）
- **许可全文**

```
Copyright © 2010-2022  Google, Inc.
Copyright © 2015-2020  Ebrahim Byagowi
Copyright © 2019,2020  Facebook, Inc.
Copyright © 2012,2015  Mozilla Foundation
Copyright © 2011  Codethink Limited
Copyright © 2008,2010  Nokia Corporation and/or its subsidiary(-ies)
Copyright © 2009  Keith Stribley
Copyright © 2011  Martin Hosken and SIL International
Copyright © 2007  Chris Wilson
Copyright © 2005,2006,2020,2021,2022,2023  Behdad Esfahbod
Copyright © 2004,2007,2008,2009,2010,2013,2021,2022,2023  Red Hat, Inc.
Copyright © 1998-2005  David Turner and Werner Lemberg
Copyright © 2016  Igalia S.L.
Copyright © 2022  Matthias Clasen
Copyright © 2018,2021  Khaled Hosny
Copyright © 2018,2019,2020  Adobe, Inc
Copyright © 2013-2015  Alexei Podtelezhnikov

HarfBuzz is licensed under the so-called "Old MIT" license.

Permission is hereby granted, without written agreement and without
license or royalty fees, to use, copy, modify, and distribute this
software and its documentation for any purpose, provided that the
above copyright notice and the following two paragraphs appear in
all copies of this software.

IN NO EVENT SHALL THE COPYRIGHT HOLDER BE LIABLE TO ANY PARTY FOR
DIRECT, INDIRECT, SPECIAL, INCIDENTAL, OR CONSEQUENTIAL DAMAGES
ARISING OUT OF THE USE OF THIS SOFTWARE AND ITS DOCUMENTATION, EVEN
IF THE COPYRIGHT HOLDER HAS BEEN ADVISED OF THE POSSIBILITY OF SUCH
DAMAGE.

THE COPYRIGHT HOLDER SPECIFICALLY DISCLAIMS ANY WARRANTIES, INCLUDING,
BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND
FITNESS FOR A PARTICULAR PURPOSE.  THE SOFTWARE PROVIDED HEREUNDER IS
ON AN "AS IS" BASIS, AND THE COPYRIGHT HOLDER HAS NO OBLIGATION TO
PROVIDE MAINTENANCE, SUPPORT, UPDATES, ENHANCEMENTS, OR MODIFICATIONS.
```

---

## 3. zlib — gzip 解压（FreeType 内置）

- **来源**：FreeType 在 `third_party/freetype/src/gzip/` 内置 zlib 源码（`zlib.h` 头注释声明 zlib 许可）
- **用途**：字体文件 gzip 流解压
- **许可**：zlib License（全文见 `third_party/freetype/src/gzip/zlib.h` 顶部注释）

---

## 4. stb_image — 图像加载

- **版本**：2.30（`third_party/stb_image.h` 文件头 `stb_image - v2.30`；`STBI_VERSION` 恒为 1，是 API 级别而非发布版本）
- **来源**：`third_party/stb_image.h`（由 `stb` 项目 vendored）
- **用途**：PNG/JPG 等图像解码（例如 HeadlessSurface 输出、示例图像加载）
- **许可**：Public Domain / MIT（见文件头注释）

---

## 5. Noto Sans Regular — 测试资产字体

- **来源**：`tests/fixtures/fonts/NotoSans-Regular.ttf`（Noto Sans 项目 latin-greek-cyrillic 产物，https://github.com/notofonts/latin-greek-cyrillic）
- **用途**：测试 runner 的确定性默认字体（默认链首，golden 基线字形来源）；许可全文随资产分发（`tests/fixtures/fonts/LICENSE-NotoSans.txt`）
- **许可**：SIL Open Font License 1.1（OFL 允许再分发）
- **备注**：库本体不内置任何字体字节——该文件仅服务测试确定性，生产二进制不携带

---

## 5.1 Cascadia Code Regular — 测试资产字体

- **来源**：`tests/fixtures/fonts/CascadiaCode-Regular.ttf`（上游 https://github.com/microsoft/cascadia-code）
- **用途**：测试 runner 注册的等宽测试族（族名 `"Cascadia Code"`，只挂自己的族名、不挂默认链）；许可全文随资产分发（`tests/fixtures/fonts/LICENSE-CascadiaCode.txt`）
- **许可**：SIL Open Font License 1.1（OFL 允许再分发；上游 https://github.com/microsoft/cascadia-code）
- **备注**：库本体不内置任何字体字节——需要等宽的调用方按族名显式选择或注册自己的字体

---

## 6. GLFW — 跨平台窗口与输入（可选后端依赖）

- **版本**：3.5.1（`third_party/glfw/include/GLFW/glfw3.h`：`GLFW_VERSION_MAJOR=3` / `MINOR=5` / `REVISION=1`）
- **来源**：vendored 于 `third_party/glfw/`
- **用途**：`GlfwSurface` 后端的窗口创建 / OpenGL 上下文 / 原生输入事件（鼠标、键盘、滚轮、文本、resize）
- **集成方式**：仅 `AURORA_BACKEND_GLFW=ON` 时经 `add_subdirectory(third_party/glfw EXCLUDE_FROM_ALL)` 源码构建
  并以平台区分的 OpenGL 链接静态链入（`WIN32`：`target_link_libraries(aurora PUBLIC glfw opengl32)`；
  其他平台：`find_package(OpenGL REQUIRED)` + `target_link_libraries(aurora PUBLIC glfw OpenGL::GL)`），
  关 examples/tests/docs/install；
  默认 OFF，关闭时链接产物完全不含 GLFW）
- **许可**：zlib/libpng 许可（宽松，兼容静态链接分发），全文见 `third_party/glfw/LICENSE.md`
- **许可全文**

```
Copyright (c) 2002-2006 Marcus Geelnard

Copyright (c) 2006-2019 Camilla Löwy

This software is provided 'as-is', without any express or implied
warranty. In no event will the authors be held liable for any damages
arising from the use of this software.

Permission is granted to anyone to use this software for any purpose,
including commercial applications, and to alter it and redistribute it
freely, subject to the following restrictions:

1. The origin of this software must not be misrepresented; you must not
   claim that you wrote the original software. If you use this software
   in a product, an acknowledgment in the product documentation would
   be appreciated but is not required.

2. Altered source versions must be plainly marked as such, and must not
   be misrepresented as being the original software.

3. This notice may not be removed or altered from any source
   distribution.
```

---

## 7. wgpu-native — GPU 栅格后端（可选后端依赖）

- **版本**：gfx-rs/wgpu-native v29 系列（依赖锁 wgpu-core 29.0.3，以 `third_party/wgpu-native/Cargo.lock` 为准）
- **来源**：vendored 于 `third_party/wgpu-native/`（源码保持上游原样、不做本地修改）；
  WebGPU C 头 vendored 于 `third_party/wgpu-native/ffi/webgpu-headers/`
- **用途**：`AURORA_BACKEND_GPU_WGPU=ON` 时提供 `WgpuRhi` GPU 栅格后端与 `WgpuWin32Surface` 宿主上屏
  （Vulkan / D3D12 / Metal / GLES 统一 WGSL 管线），见 `codespec/BUILD_OPTIONS.md` §3.8
- **集成方式**：仅开关开启时经 cargo 以 staticlib 源码构建、静态链入（Rust 依赖树不入库，
  首次构建由 cargo 在线自 crates.io 按 `Cargo.lock` 拉取；`target/` 构建树不入库）。
  关闭时链接产物完全不含该组件。上游 crate 依赖树各自携带 MIT / Apache-2.0 / BSD 等宽松许可，
  由 `Cargo.lock` 版本锁定可审计
- **许可**：MIT OR Apache-2.0 双许可（二选一，均兼容静态链接分发），全文见
  `third_party/wgpu-native/LICENSE.MIT` / `LICENSE.APACHE`
- **webgpu-headers**：BSD 3-Clause（"WebGPU native" developers，版权见
  `third_party/wgpu-native/ffi/webgpu-headers/LICENSE`），仅提供头文件，随本组件同路径 vendored

---

## 8. SQLite — 存储后端（可选依赖）

- **版本**：3.54.1（sqlite-amalgamation-3540100.zip，官方发布页校验 SHA3-256
  `92281c86e2957f9b9305890f9ac04204caa7b677cc868dc326d942689df28e30`）
- **来源**：vendored 于 `third_party/sqlite/`（仅取 amalgamation 的 `sqlite3.c` / `sqlite3.h` /
  `sqlite3ext.h`，`shell.c` 未入库；源码保持上游原样）
- **用途**：`AURORA_ENABLE_STORAGE_SQLITE=ON` 时编译 `SqliteBackend` 存储后端（真事务 + 二进制
  载荷 BLOB 内联），见 `codespec/BUILD_OPTIONS.md`
- **集成方式**：独立静态目标 `aurora_sqlite3`（CMake 编入），`SQLITE_OMIT_LOAD_EXTENSION` 封死
  扩展加载面；关闭时链接产物完全不含该组件
- **许可**：Public Domain（无限制，兼容任何分发模式；上游无 LICENSE 文件，公版声明见
  sqlite.org/copyright.html）

---

## 9. mbedTLS — TLS 后端（可选依赖）

- **版本**：3.6.7（`third_party/mbedtls/include/mbedtls/build_info.h`：`MBEDTLS_VERSION_MAJOR=3` / `MINOR=6` / `PATCH=7`，3.6 LTS 线）
- **来源**：vendored 于 `third_party/mbedtls/`（含 `framework/` 子模块内容，源码保持上游原样、不做本地修改）
- **用途**：`AURORA_ENABLE_NET_TLS_MBEDTLS=ON` 时编译内置 `TlsBackendMbedTls` 后端（TLS 1.2/1.3、X.509 校验证书链、PSA Crypto 同树），见 `codespec/BUILD_OPTIONS.md`
- **集成方式**：仅开关开启时经 `add_subdirectory(third_party/mbedtls EXCLUDE_FROM_ALL)` 源码构建，产出静态归档 `mbedtls` / `mbedx509` / `mbedcrypto`（链接序 mbedtls → mbedx509 → mbedcrypto），关闭测试与示例（`ENABLE_TESTING=OFF` / `ENABLE_PROGRAMS=OFF`）。默认 OFF，关闭时链接产物完全不含该组件；与 OpenSSL provider 互斥共存于 TLS 注册表
- **许可**：双许可 **Apache-2.0 OR GPL-2.0-or-later**（用户可任选其一），SPDX 标识 `Apache-2.0 OR GPL-2.0-or-later`；两份完整文本并列于 `third_party/mbedtls/LICENSE`（同文件内含 Apache 2.0 与 GPL 2.0 全文）
- **许可声明（节选）**

```
Mbed TLS files are provided under a dual Apache-2.0 OR GPL-2.0-or-later license.
This means that users may choose which of these licenses they take the code under.
```

---

## 10. libjpeg-turbo — JPEG 编解码（可选依赖）

- **版本**：3.2.1（`third_party/libjpeg-turbo/CMakeLists.txt`：`set(VERSION 3.2.1)`；`cmake/AuroraImageCodecs.cmake` 的 `VERSION "3.2.1"` / `LIBJPEG_TURBO_VERSION_NUMBER "3020001"` 是生成 `jconfig.h` 的镜像副本，由 `check_third_party_versions` 交叉核对，`JPEG_LIB_VERSION=80` 对应 libjpeg v8 ABI）
- **来源**：vendored 于 `third_party/libjpeg-turbo/`（其 CMakeLists 显式禁止 `add_subdirectory`，故由本仓直编指定 `.c` 源 + `configure_file` 生成 `jconfig.h` / `jconfigint.h`）
- **用途**：`AURORA_ENABLE_IMAGE_JPEG=ON` 时经 `jpeg_turbo_codec.cpp` 以 `<jpeglib.h>` 接口编解码 JPEG（仅取 libjpeg API 库，turbojpeg / cjpeg / djpeg 工具与示例有意不编）
- **集成方式**：独立静态源编入 `aurora`，`AURORA_ENABLE_IMAGE_JPEG` 默认 OFF，关闭时链接产物完全不含该组件
- **许可**：双 BSD 风格许可，均宽松、兼容静态链接分发：
  - **IJG License**（Independent JPEG Group，见 `third_party/libjpeg-turbo/README.ijg`）——适用于 libjpeg API 库及继承自 libjpeg 的代码与修改
  - **Modified (3-clause) BSD License**（见 `third_party/libjpeg-turbo/LICENSE.md`）——适用于 TurboJPEG API 库、构建/测试系统
  - SIMD 源码与内置 zlib 以 zlib License 覆盖，在该组件整体语境下被上述两许可吸收
- **许可全文（节选）**

```
libjpeg-turbo is covered by two compatible BSD-style open source licenses:
- The IJG (Independent JPEG Group) License, which is listed in README.ijg
- The Modified (3-clause) BSD License, which is listed below
```

---

## 11. Unicode Character Database — 码点宽度判定数据

- **版本**：18.0.0（`EastAsianWidth-18.0.0.txt` 与 `DerivedGeneralCategory-18.0.0.txt`，文件头日期
  2026-06-29）
- **来源**：unicode.org 公开的 UCD 数据文件（**未 vendored 源文件**）；从两文件合并相邻同类区间导出
  `src/aurora/core/unicode_width.cpp` 内的三张 `constexpr` 区间表（零宽 `Mn`/`Me`/`Cf`、宽 `W`+`F`、
  歧义 `A`），随静态库交付
- **用途**：`aurora::unicode_cell_width()`（`include/aurora/core/unicode_width.h`）判定码点在等宽
  网格里的占位格数，见 `codespec/specification/01-core.md` §7.3
- **许可**：Unicode License v3（Unicode, Inc. 的版权与许可声明如下；再生成一份区间表时须带上所依据
  的文件名与版本，以便追溯数据口径）

```
UNICODE LICENSE V3

Copyright © 1991-2026 Unicode, Inc.

Permission is hereby granted, free of charge, to any person obtaining a copy of data files
and any associated documentation (the "Data Files") or software and any associated
documentation (the "Software") to deal in the Data Files or Software without restriction,
including without limitation the rights to use, copy, modify, merge, publish, distribute,
and/or sell copies of the Data Files or Software, and to permit persons to whom the Data
Files or Software are furnished to do so, provided that either (a) this copyright and
permission notice appear with all copies of the Data Files or Software, or (b) this
copyright and permission notice appear in associated Documentation.

THE DATA FILES AND SOFTWARE ARE PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
PARTICULAR PURPOSE AND NONINFRINGEMENT OF THIRD PARTY RIGHTS.

Full text: https://www.unicode.org/license.txt
```

---

## 12. CLDR Plural Rules — 复数规则判定数据

- **版本**：CLDR 48（Unicode 16.0.0；`cldr-json` 仓库 `cldr-json/cldr-core/supplemental/plurals.json` 与
  `ordinals.json`）
- **来源**：unicode-org 公开的 CLDR JSON 数据（**未 vendored 源文件**）；由 `tools/gen/gen_plural_rules.py`
  把规则表达式编译为 `src/aurora/i18n/plural_rules.gen.cpp` 内的语言键表与判定链（cardinal + ordinal 全语言，
  CLDR 48 口径），随静态库交付；测试样例 `tests/unit/plural_rules_samples.gen.inc` 取自规则自带的
  `@integer` / `@decimal` 样例
- **用途**：`aurora::plural_category()` 与 `plural_category_ordinal()`（`include/aurora/i18n/plural.h`）把计数
  值映射到 CLDR 复数类别，见 `codespec/specification/07-environment-modifier.md` §6
- **许可**：Unicode License v3（全文同第 11 节；再生成判定表时须带上所依据的数据文件与 CLDR 版本，以便追溯
  数据口径）

---

## 13. libwebp — WebP 编解码（可选依赖）

- **版本**：1.6.0（`third_party/libwebp/configure.ac`：`AC_INIT([libwebp], [1.6.0]`；其 CMakeLists 亦从该行反解版本）
- **来源**：vendored 于 `third_party/libwebp/`
- **用途**：`AURORA_ENABLE_IMAGE_WEBP=ON` 时提供 WebP 图像解码
- **许可**：BSD 3-Clause（全文见 `third_party/libwebp/COPYING`）

---

## 14. Wuffs — 无损解码标准库（可选依赖）

- **版本**：0.3.5（`third_party/wuffs/release/c/wuffs-v0.3.c`：`WUFFS_VERSION_STRING "0.3.5+3404.20260711"`，`+` 后为构建元数据，不参与版本比对）
- **来源**：vendored 于 `third_party/wuffs/`；`cmake/AuroraCompression.cmake` 编译的是 `release/c/wuffs-v0.3.c` 单文件
- **许可**：Apache-2.0（全文见 `third_party/wuffs/LICENSE`）

---

## 15. WebView2 SDK — Windows WebView 头（可选依赖）

- **版本**：代理值 `154.0.4258.31`（`third_party/webview2/WebView2EnvironmentOptions.h`：`CORE_WEBVIEW_TARGET_PRODUCT_VERSION`）。该目录只含 4 个头文件，无 NuGet 包清单，此宏是 SDK 内嵌的目标浏览器版本、**不是 SDK 包版本**，故在版本清单中标为 proxy，不参与上游发布比对
- **来源**：vendored 于 `third_party/webview2/`（`WebView2.h`、`WebView2EnvironmentOptions.h`、`LICENSE.txt`、`NOTICE.txt`）
- **用途**：`AURORA_ENABLE_WEBVIEW=ON` 时的 Win32 WebView 桥；运行时 `WebView2Loader.dll` 须置于 exe 同目录
- **许可**：见目录内 `LICENSE.txt` / `NOTICE.txt`

---

## 16. zlib — 数据压缩（字体 PNG 链依赖）

- **版本**：1.4（`third_party/zlib/zlib.h`：`ZLIB_VERSION "1.4"`）
- **来源**：vendored 于 `third_party/zlib/`（源码保持上游原样）
- **用途**：libpng 的唯一硬依赖；FreeType 的 `FT_CONFIG_OPTION_SYSTEM_ZLIB` 也复用它。经
  `cmake/AuroraThirdParty.cmake` 以 `add_subdirectory` 源码构建为静态目标 `zlibstatic`
  （关 shared / testing / install），随字体引擎恒编入
- **许可**：zlib License（宽松，兼容静态链接分发），全文见 `third_party/zlib/LICENSE`

---

## 17. libpng — PNG 解码（CBDT 彩色位图字形依赖）

- **版本**：1.6.59（`third_party/libpng/png.h`：`PNG_LIBPNG_VER_STRING "1.6.59"`）
- **来源**：vendored 于 `third_party/libpng/`（源码保持上游原样）
- **用途**：CBDT/CBLC 彩色位图字形（如 Noto Color Emoji）的位图是内嵌 PNG；FreeType 需
  `FT_CONFIG_OPTION_USE_PNG` 才能解码，禁用它则 `FT_LOAD_COLOR` 静默回退到兼容外轮廓
  （彩色 emoji 渲染成单色文字色）。经 `cmake/AuroraThirdParty.cmake` 以 `add_subdirectory`
  源码构建为静态目标 `png_static`（关 shared / tools / tests / install），随字体引擎恒编入
- **许可**：PNG License（libpng license，宽松，兼容静态链接分发），全文见 `third_party/libpng/LICENSE`

---

## 合规说明

- 上述组件均以源码形式 vendored 于仓库内，版本锁定、可审计；除 wgpu-native 的 Rust 依赖树（首次构建需 cargo 在线拉取，见第 7 节）外均可无网络构建。第 11 节 Unicode UCD 与第 12 节 CLDR Plural Rules 是**同类例外**：源数据文件不入库，入库的是按其许可导出的判定表，版本与导出来源就写在各节内，可审计口径不变。
- FreeType（FTL）与 HarfBuzz（Old MIT）、zlib（zlib，字体 PNG 链）、libpng（PNG License，字体 PNG 链）、stb_image（Public Domain/MIT 2.30）、Noto Sans（OFL）、GLFW（zlib/libpng，仅 `AURORA_BACKEND_GLFW=ON` 时编入）、wgpu-native（MIT OR Apache-2.0，仅 `AURORA_BACKEND_GPU_WGPU=ON` 时编入）、SQLite（Public Domain，仅 `AURORA_ENABLE_STORAGE_SQLITE=ON` 时编入）、mbedTLS（Apache-2.0 OR GPL-2.0-or-later 双许可，仅 `AURORA_ENABLE_NET_TLS_MBEDTLS=ON` 时编入）、libjpeg-turbo（IJG License + Modified BSD 3-Clause 双 BSD 风格许可，仅 `AURORA_ENABLE_IMAGE_JPEG=ON` 时编入）、libwebp（BSD 3-Clause，仅 `AURORA_ENABLE_IMAGE_WEBP=ON` 时编入）、Wuffs（Apache-2.0）、WebView2 SDK（仅 `AURORA_ENABLE_WEBVIEW=ON` 时的 Win32 头，许可见目录内 `LICENSE.txt`）、Unicode UCD（Unicode License v3，导出区间表随库交付）、CLDR Plural Rules（Unicode License v3，导出判定表随库交付）均为自由/宽松/公版许可，兼容 Aurora 的静态库分发模式。
- 版本清单中 `wgpu-native` 与 `webview2` 标为 proxy：前者上游仅有 `0.0.0` 占位与 `Unreleased` 变更日志，以 `Cargo.lock` 的 `wgpu-core 29.0.3` 作代理；后者无包清单，以 SDK 内嵌目标浏览器版本作代理。二者不可与上游发布号直接比较，由人工复核。
- 许可全文以各组件目录内原始 `LICENSE.TXT` / `COPYING` / 头注释为权威来源；本文件仅作索引与归档。
