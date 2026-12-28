#include "core/sha256.hpp"

#include <algorithm>

#include <windows.h>

#include <bcrypt.h>

#pragma comment(lib, "bcrypt.lib")

namespace map_tool
{
	sha256_digest sha256(const std::span<const uint8_t> data)
	{
		sha256_digest digest{};
		BCRYPT_ALG_HANDLE algorithm = nullptr;
		BCRYPT_HASH_HANDLE hash = nullptr;
		if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0)
		{
			if (BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) == 0)
			{
				size_t offset = 0;
				while (offset < data.size())
				{
					const auto chunk = static_cast<ULONG>(std::min<size_t>(data.size() - offset, 1u << 30));
					BCryptHashData(hash, const_cast<PUCHAR>(data.data() + offset), chunk, 0);
					offset += chunk;
				}
				BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0);
				BCryptDestroyHash(hash);
			}
			BCryptCloseAlgorithmProvider(algorithm, 0);
		}
		return digest;
	}

	std::string to_hex(const std::span<const uint8_t> bytes)
	{
		static constexpr char k_digits[] = "0123456789abcdef";
		std::string out;
		out.reserve(bytes.size() * 2);
		for (const uint8_t b : bytes)
		{
			out.push_back(k_digits[b >> 4]);
			out.push_back(k_digits[b & 15]);
		}
		return out;
	}
}
