#pragma once
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include <windows.h>

namespace map_tool::capture::t9
{
	class xpak_set
	{
	public:
		xpak_set() = default;
		~xpak_set();
		xpak_set(const xpak_set&) = delete;
		xpak_set& operator=(const xpak_set&) = delete;

		bool open(const std::filesystem::path& game_dir, std::string& error);
		bool is_open() const { return decompress_ != nullptr && !packs_.empty(); }
		size_t pack_count() const { return packs_.size(); }
		size_t record_count() const;

		bool has(uint64_t key) const;
		uint64_t raw_size(uint64_t key) const;
		bool read(uint64_t key, std::vector<uint8_t>& out, std::string& error) const;

	private:
		struct record
		{
			uint64_t key;
			uint32_t size_flag;
			uint32_t location;
		};
		struct xsub
		{
			std::filesystem::path path;
			mutable HANDLE handle = INVALID_HANDLE_VALUE;
		};
		struct pack
		{
			std::string name;
			uint32_t slot_bits = 0;
			std::vector<xsub> xsubs;
			std::vector<record> records;
		};
		struct location
		{
			const pack* owner = nullptr;
			const record* entry = nullptr;
		};

		location find(uint64_t key) const;
		bool read_at(const xsub& file, uint64_t offset, void* out, size_t size) const;
		bool blob_span(const location& at, const xsub*& file, uint64_t& offset, uint32_t& bytes) const;

		using decompress_fn = intptr_t(__stdcall*)(const void*, intptr_t, void*, intptr_t, int, int, int, void*, intptr_t, void*, void*, void*, intptr_t, int);
		HMODULE oodle_ = nullptr;
		decompress_fn decompress_ = nullptr;
		std::vector<pack> packs_;
		mutable std::mutex open_mutex_;
	};
}
