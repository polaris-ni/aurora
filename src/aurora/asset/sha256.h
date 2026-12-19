#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>

namespace aurora::asset::detail {

/// @brief SHA-256 digest of a byte buffer.
/// @param bytes Input bytes.
/// @return 32-byte digest.
[[nodiscard]] auto sha256(std::span<const std::uint8_t> bytes) -> std::array<std::uint8_t, 32>;

/// @brief SHA-256 digest of opaque bytes.
/// @param bytes Input bytes.
/// @return 32-byte digest.
[[nodiscard]] auto sha256(std::span<const std::byte> bytes) -> std::array<std::uint8_t, 32>;

/// @brief Lowercase hexadecimal SHA-256 digest.
/// @param bytes Input bytes.
/// @return 64-character hex string.
[[nodiscard]] auto sha256_hex(std::span<const std::byte> bytes) -> std::string;

/// @brief Lowercase hexadecimal SHA-256 digest.
/// @param bytes Input bytes.
/// @return 64-character hex string.
[[nodiscard]] auto sha256_hex(std::span<const std::uint8_t> bytes) -> std::string;

}  // namespace aurora::asset::detail