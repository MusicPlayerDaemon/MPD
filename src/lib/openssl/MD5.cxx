// SPDX-License-Identifier: BSD-2-Clause
// author: Max Kellermann <max.kellermann@gmail.com>

#include "MD5.hxx"

#include <openssl/evp.h>

namespace OpenSSL {

std::array<std::byte, 16>
MD5(std::span<const std::byte> input) noexcept
{
	std::array<std::byte, 16> result{};
	auto *out = reinterpret_cast<unsigned char *>(result.data());
	EVP_Digest(input.data(), input.size(), out, nullptr, EVP_md5(), nullptr);
	return result;
}

} // namespace OpenSSL
