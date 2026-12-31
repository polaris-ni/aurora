#pragma once

/// @brief 错误码薄封装层：聚合 configure 阶段生成的 `error_codes.gen.h`（声明源为 `codespec/errors.toml`）。
/// @file
// ============================================================================
// error_codes.h — 薄封装层
// ----------------------------------------------------------------------------
// 真正的错误码枚举、元数据表与查表函数由 codespec/errors.toml 经
// cmake/aurora_gen_error_codes.cmake 在 CMake configure 阶段生成于 error_codes.gen.h。请勿在此手改声明。
// 修改错误码请编辑 errors.toml 后重新运行 CMake configure（cmake --preset ninja）。
// ============================================================================
#include "aurora/core/error_codes.gen.h"

namespace aurora {}  // namespace aurora
