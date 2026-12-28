#include "capture/t9/xpak.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <fstream>

namespace map_tool::capture::t9
{
	namespace
	{
		constexpr uint32_t k_magic = 0x4950414B;
		constexpr size_t k_header_read = 0x6000;
		constexpr size_t k_xsub_table = 0x800, k_xsub_entry = 11;
		constexpr size_t k_record_count = 0x7A0, k_record_offset = 0x7A8, k_record_bytes = 0x7B0;
		constexpr uint64_t k_segment_span = 0x100000;
		constexpr size_t k_segment_min_header = 0x80;
		constexpr uint32_t k_max_chunk_raw = 0x3FFE0;

		template <typename T>
		T at(const std::vector<uint8_t>& b, size_t o)
		{
			T v{};
			if (o + sizeof(T) <= b.size())
			{
				std::memcpy(&v, b.data() + o, sizeof(T));
			}
			return v;
		}
	}

	xpak_set::~xpak_set()
	{
		for (auto& p : packs_)
		{
			for (auto& x : p.xsubs)
			{
				if (x.handle != INVALID_HANDLE_VALUE)
				{
					CloseHandle(x.handle);
				}
			}
		}
		if (oodle_)
		{
			FreeLibrary(oodle_);
		}
	}

	bool xpak_set::open(const std::filesystem::path& game_dir, std::string& error)
	{
		oodle_ = LoadLibraryW((game_dir / "oo2core_8_win64.dll").c_str());
		decompress_ = oodle_ ? reinterpret_cast<decompress_fn>(GetProcAddress(oodle_, "OodleLZ_Decompress")) : nullptr;
		if (!decompress_)
		{
			error = std::format("cannot load OodleLZ_Decompress from {}", (game_dir / "oo2core_8_win64.dll").string());
			return false;
		}
		std::error_code dir_error;
		for (const auto& item : std::filesystem::directory_iterator(game_dir / "zone", dir_error))
		{
			if (item.path().extension() != ".xpak")
			{
				continue;
			}
			std::ifstream stream(item.path(), std::ios::binary);
			std::vector<uint8_t> header(k_header_read);
			stream.read(reinterpret_cast<char*>(header.data()), static_cast<std::streamsize>(header.size()));
			if (!stream || at<uint32_t>(header, 0) != k_magic || at<uint16_t>(header, 6) != 0x10 || at<uint32_t>(header, 0x10) != 2)
			{
				continue;
			}
			pack p;
			p.name = item.path().stem().string();
			p.slot_bits = at<uint32_t>(header, 0x14);
			const uint32_t xsub_count = at<uint32_t>(header, 0x28);
			const uint64_t count = at<uint64_t>(header, k_record_count), offset = at<uint64_t>(header, k_record_offset);
			if (p.slot_bits == 0 || p.slot_bits > 31 || xsub_count == 0 || k_xsub_table + xsub_count * k_xsub_entry > header.size() ||
			    at<uint64_t>(header, k_record_bytes) != count * sizeof(record))
			{
				continue;
			}
			for (uint32_t i = 0; i < xsub_count; ++i)
			{
				const uint16_t number = at<uint16_t>(header, k_xsub_table + i * k_xsub_entry + 8);
				p.xsubs.push_back({game_dir / "zone" / std::format("{}-{:05}.xsub", p.name, number)});
			}
			static_assert(sizeof(record) == 16);
			p.records.resize(count);
			stream.seekg(static_cast<std::streamoff>(offset));
			stream.read(reinterpret_cast<char*>(p.records.data()), static_cast<std::streamsize>(count * sizeof(record)));
			if (!stream)
			{
				continue;
			}
			packs_.push_back(std::move(p));
		}
		std::stable_sort(packs_.begin(), packs_.end(), [](const pack& a, const pack& b) {
			const bool ahd = a.name.ends_with("_hd"), bhd = b.name.ends_with("_hd");
			return ahd != bhd ? ahd : a.name < b.name;
		});
		if (packs_.empty())
		{
			error = std::format("no .xpak packages in {}", (game_dir / "zone").string());
			return false;
		}
		return true;
	}

	size_t xpak_set::record_count() const
	{
		size_t n = 0;
		for (const auto& p : packs_)
		{
			n += p.records.size();
		}
		return n;
	}

	xpak_set::location xpak_set::find(const uint64_t key) const
	{
		for (const auto& p : packs_)
		{
			const auto it = std::lower_bound(p.records.begin(), p.records.end(), key, [](const record& r, uint64_t k) { return r.key < k; });
			if (it != p.records.end() && it->key == key)
			{
				return {&p, &*it};
			}
		}
		return {};
	}

	bool xpak_set::has(const uint64_t key) const
	{
		return find(key).entry != nullptr;
	}

	bool xpak_set::read_at(const xsub& file, const uint64_t offset, void* out, const size_t size) const
	{
		{
			std::lock_guard lock(open_mutex_);
			if (file.handle == INVALID_HANDLE_VALUE)
			{
				file.handle = CreateFileW(file.path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
				    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
				if (file.handle == INVALID_HANDLE_VALUE)
				{
					return false;
				}
			}
		}
		auto* dst = static_cast<uint8_t*>(out);
		for (size_t done = 0; done < size;)
		{
			OVERLAPPED position{};
			const uint64_t at_offset = offset + done;
			position.Offset = static_cast<DWORD>(at_offset);
			position.OffsetHigh = static_cast<DWORD>(at_offset >> 32);
			const DWORD want = static_cast<DWORD>(std::min<size_t>(size - done, 64u << 20));
			DWORD got = 0;
			if (!ReadFile(file.handle, dst + done, want, &got, &position) || got == 0)
			{
				return false;
			}
			done += got;
		}
		return true;
	}

	bool xpak_set::blob_span(const location& at, const xsub*& file, uint64_t& offset, uint32_t& bytes) const
	{
		if (!at.entry)
		{
			return false;
		}
		const uint32_t shift = 32 - at.owner->slot_bits;
		const uint32_t slot = at.entry->location >> shift;
		if (slot >= at.owner->xsubs.size())
		{
			return false;
		}
		file = &at.owner->xsubs[slot];
		offset = uint64_t(at.entry->location & ((1u << shift) - 1)) << 7;
		bytes = (at.entry->size_flag >> 1) & 0x3FFFFFFF;
		return true;
	}

	uint64_t xpak_set::raw_size(const uint64_t key) const
	{
		const auto where = find(key);
		const xsub* file = nullptr;
		uint64_t offset = 0;
		uint32_t bytes = 0;
		if (!blob_span(where, file, offset, bytes))
		{
			return 0;
		}
		if (!(where.entry->size_flag & 1))
		{
			return bytes;
		}
		const uint64_t last = (uint64_t(bytes) - 1) / k_segment_span * k_segment_span;
		uint32_t head[2]{};
		if (!read_at(*file, offset + last, head, sizeof(head)) || head[0] == 0 || head[0] > 4096)
		{
			return 0;
		}
		std::vector<uint32_t> table(head[0]);
		if (!read_at(*file, offset + last + 8, table.data(), table.size() * 4))
		{
			return 0;
		}
		uint64_t total = head[1];
		uint64_t chunk = last + std::max<size_t>(k_segment_min_header, 8 + 4 * table.size());
		for (const uint32_t entry : table)
		{
			const uint32_t size = entry & 0xFFFFFF, codec = entry >> 24;
			if (codec == 0)
			{
				total += size;
			}
			else
			{
				uint32_t raw = 0;
				if (!read_at(*file, offset + chunk, &raw, 4))
				{
					return 0;
				}
				total += raw;
			}
			chunk += size;
		}
		return total;
	}

	bool xpak_set::read(const uint64_t key, std::vector<uint8_t>& out, std::string& error) const
	{
		out.clear();
		const auto where = find(key);
		const xsub* file = nullptr;
		uint64_t offset = 0;
		uint32_t bytes = 0;
		if (!blob_span(where, file, offset, bytes))
		{
			error = std::format("key {:#x} is in no package", key);
			return false;
		}
		std::vector<uint8_t> blob(bytes);
		if (!read_at(*file, offset, blob.data(), blob.size()))
		{
			error = std::format("cannot read {}", file->path.string());
			return false;
		}
		if (!(where.entry->size_flag & 1))
		{
			out = std::move(blob);
			return true;
		}
		for (uint64_t segment = 0; segment < bytes; segment += k_segment_span)
		{
			const uint32_t count = at<uint32_t>(blob, segment), raw_before = at<uint32_t>(blob, segment + 4);
			if (count == 0 || count > 4096 || raw_before != out.size())
			{
				error = std::format("key {:#x}: bad segment header at {}", key, segment);
				return false;
			}
			uint64_t chunk = segment + std::max<size_t>(k_segment_min_header, 8 + 4 * size_t(count));
			for (uint32_t i = 0; i < count; ++i)
			{
				const uint32_t entry = at<uint32_t>(blob, segment + 8 + 4 * i);
				const uint32_t size = entry & 0xFFFFFF, codec = entry >> 24;
				if (chunk + size > blob.size())
				{
					error = std::format("key {:#x}: chunk past the blob", key);
					return false;
				}
				if (codec == 0)
				{
					out.insert(out.end(), blob.begin() + chunk, blob.begin() + chunk + size);
				}
				else if (codec == 8 || codec == 9)
				{
					const uint32_t raw = at<uint32_t>(blob, chunk);
					if (size < 4 || raw == 0 || raw > k_max_chunk_raw)
					{
						error = std::format("key {:#x}: bad chunk", key);
						return false;
					}
					const size_t base = out.size();
					out.resize(base + raw + 64);
					const intptr_t done = decompress_(blob.data() + chunk + 4, size - 4, out.data() + base, raw, 1, 0, 0, nullptr, 0, nullptr, nullptr, nullptr, 0, 3);
					out.resize(base + raw);
					if (done != static_cast<intptr_t>(raw))
					{
						error = std::format("key {:#x}: Oodle failed", key);
						return false;
					}
				}
				else
				{
					error = std::format("key {:#x}: chunk codec {} not supported", key, codec);
					return false;
				}
				chunk += size;
			}
		}
		return true;
	}
}
