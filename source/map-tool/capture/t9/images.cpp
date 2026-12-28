#include "capture/t9/images.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <map>

#include <wincodec.h>
#include <wrl/client.h>

#define BCDEC_STATIC
#define BCDEC_IMPLEMENTATION
#include <bcdec.h>

#include "capture/t9/assets.hpp"

#pragma comment(lib, "windowscodecs.lib")

namespace map_tool::capture::t9
{
	namespace
	{
		constexpr size_t i_pixels = 0x28, i_entries = 0x30, i_flags = 0x90, i_chain = 0x98, i_format = 0x9C;
		constexpr size_t i_width = 0xA0, i_height = 0xA2, i_depth = 0xA4, i_streams = 0xB8;
		constexpr size_t k_stream_entry = 32;

		enum dxgi : uint32_t
		{
			rgba32f = 2,
			rgba16f = 10,
			rgba16 = 11,
			rgb10a2 = 24,
			rgba8 = 28,
			rgba8_srgb = 29,
			rg16f = 34,
			r32f = 41,
			r32_uint = 42,
			rg8 = 49,
			r16f = 54,
			r16 = 56,
			r8 = 61,
			r8_uint = 62,
			rgb9e5 = 67,
			bc1 = 71,
			bc1_srgb = 72,
			bc2 = 74,
			bc2_srgb = 75,
			bc3 = 77,
			bc3_srgb = 78,
			bc4 = 80,
			bc4_snorm = 81,
			bc5 = 83,
			bc5_snorm = 84,
			bgra8 = 87,
			bgra8_srgb = 91,
			bc6h_uf16 = 95,
			bc6h_sf16 = 96,
			bc7 = 98,
			bc7_srgb = 99,
		};

		uint32_t block_bytes(uint32_t format)
		{
			switch (format)
			{
			case bc1: case bc1_srgb: case bc4: case bc4_snorm:
				return 8;
			case bc2: case bc2_srgb: case bc3: case bc3_srgb: case bc5: case bc5_snorm: case bc6h_uf16: case bc6h_sf16: case bc7: case bc7_srgb:
				return 16;
			default:
				return 0;
			}
		}

		uint32_t texel_bytes(uint32_t format)
		{
			switch (format)
			{
			case rgba32f:
				return 16;
			case rgba16f: case rgba16:
				return 8;
			case rgb10a2: case rgba8: case rgba8_srgb: case rg16f: case r32f: case r32_uint: case rgb9e5: case bgra8: case bgra8_srgb:
				return 4;
			case rg8: case r16f: case r16:
				return 2;
			case r8: case r8_uint:
				return 1;
			default:
				return 0;
			}
		}

		bool write_png(const std::filesystem::path& file, uint32_t w, uint32_t h, std::vector<uint8_t>& rgba, std::string& error);
	}

	bool decode_rgba8(const mip& in, std::vector<uint8_t>& rgba)
	{
		const uint32_t w = in.width, h = in.height;
		rgba.assign(size_t(w) * h * 4, 255);
		const uint32_t block = block_bytes(in.format);
		if (block)
		{
			if (in.format == bc6h_uf16 || in.format == bc6h_sf16)
			{
				return false;
			}
			const uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4;
			if (in.bytes.size() < size_t(bw) * bh * block)
			{
				return false;
			}
			uint8_t tile[4 * 4 * 4];
			for (uint32_t by = 0; by < bh; ++by)
			{
				for (uint32_t bx = 0; bx < bw; ++bx)
				{
					const uint8_t* src = in.bytes.data() + (size_t(by) * bw + bx) * block;
					switch (in.format)
					{
					case bc1: case bc1_srgb: bcdec_bc1(src, tile, 16); break;
					case bc2: case bc2_srgb: bcdec_bc2(src, tile, 16); break;
					case bc3: case bc3_srgb: bcdec_bc3(src, tile, 16); break;
					case bc7: case bc7_srgb: bcdec_bc7(src, tile, 16); break;
					case bc4: case bc4_snorm:
					{
						uint8_t grey[16];
						bcdec_bc4(src, grey, 4);
						for (int i = 0; i < 16; ++i)
						{
							tile[i * 4 + 0] = tile[i * 4 + 1] = tile[i * 4 + 2] = grey[i];
							tile[i * 4 + 3] = 255;
						}
						break;
					}
					case bc5: case bc5_snorm:
					{
						uint8_t rg[32];
						bcdec_bc5(src, rg, 8);
						for (int i = 0; i < 16; ++i)
						{
							const float x = rg[i * 2] / 127.5f - 1.0f, y = rg[i * 2 + 1] / 127.5f - 1.0f;
							const float z = std::sqrt(std::max(0.0f, 1.0f - x * x - y * y));
							tile[i * 4 + 0] = rg[i * 2];
							tile[i * 4 + 1] = rg[i * 2 + 1];
							tile[i * 4 + 2] = static_cast<uint8_t>(std::lround((z * 0.5f + 0.5f) * 255.0f));
							tile[i * 4 + 3] = 255;
						}
						break;
					}
					default:
						return false;
					}
					for (uint32_t y = 0; y < 4 && by * 4 + y < h; ++y)
					{
						for (uint32_t x = 0; x < 4 && bx * 4 + x < w; ++x)
						{
							std::memcpy(&rgba[((size_t(by) * 4 + y) * w + bx * 4 + x) * 4], &tile[(y * 4 + x) * 4], 4);
						}
					}
				}
			}
			return true;
		}
		const size_t n = size_t(w) * h;
		if (in.bytes.size() < n * texel_bytes(in.format) || !texel_bytes(in.format))
		{
			return false;
		}
		const uint8_t* s = in.bytes.data();
		for (size_t i = 0; i < n; ++i)
		{
			uint8_t* d = &rgba[i * 4];
			switch (in.format)
			{
			case rgba8: case rgba8_srgb: std::memcpy(d, s + i * 4, 4); break;
			case bgra8: case bgra8_srgb: d[0] = s[i * 4 + 2]; d[1] = s[i * 4 + 1]; d[2] = s[i * 4]; d[3] = s[i * 4 + 3]; break;
			case r8: case r8_uint: d[0] = d[1] = d[2] = s[i]; break;
			case rg8: d[0] = s[i * 2]; d[1] = s[i * 2 + 1]; d[2] = 0; break;
			case r16: d[0] = d[1] = d[2] = s[i * 2 + 1]; break;
			default: return false;
			}
		}
		return true;
	}

	namespace
	{
		bool write_png(const std::filesystem::path& file, uint32_t w, uint32_t h, std::vector<uint8_t>& rgba, std::string& error)
		{
			struct com_scope
			{
				bool owns = false;
				com_scope() { owns = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)); }
				~com_scope()
				{
					if (owns)
					{
						CoUninitialize();
					}
				}
			};
			thread_local com_scope com;
			thread_local Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
			if (!factory && FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))))
			{
				error = "WIC is not available";
				return false;
			}
			for (size_t i = 0; i < rgba.size(); i += 4)
			{
				std::swap(rgba[i], rgba[i + 2]);
			}
			Microsoft::WRL::ComPtr<IWICStream> stream;
			Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
			Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
			WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
			const auto temp = std::filesystem::path(file).concat(".part");
			const bool ok = SUCCEEDED(factory->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(temp.c_str(), GENERIC_WRITE)) &&
			                SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
			                SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) && SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) &&
			                SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->SetSize(w, h)) && SUCCEEDED(frame->SetPixelFormat(&format)) &&
			                format == GUID_WICPixelFormat32bppBGRA &&
			                SUCCEEDED(frame->WritePixels(h, w * 4, static_cast<UINT>(rgba.size()), rgba.data())) && SUCCEEDED(frame->Commit()) &&
			                SUCCEEDED(encoder->Commit());
			frame.Reset();
			encoder.Reset();
			stream.Reset();
			std::error_code fs_error;
			if (!ok)
			{
				std::filesystem::remove(temp, fs_error);
				error = std::format("cannot write {}", file.string());
				return false;
			}
			std::filesystem::rename(temp, file, fs_error);
			return !fs_error;
		}
	}

	bool is_block_compressed(const uint32_t format)
	{
		return block_bytes(format) != 0;
	}

	uint64_t mip_bytes(const uint32_t format, const uint32_t width, const uint32_t height, const uint32_t depth)
	{
		const uint32_t w = std::max(1u, width), h = std::max(1u, height), d = std::max(1u, depth);
		if (const uint32_t block = block_bytes(format))
		{
			return uint64_t((w + 3) / 4) * ((h + 3) / 4) * block * d;
		}
		return uint64_t(w) * h * d * texel_bytes(format);
	}

	bool read_image(game_process& game, const uint64_t address, image_info& out)
	{
		const auto b = game.read_bytes(address, k_image_size);
		if (b.size() != k_image_size)
		{
			return false;
		}
		out.address = address;
		out.hash = at<uint64_t>(b, 0);
		out.pixels = at<uint64_t>(b, i_pixels);
		out.embedded_pixels = at<uint64_t>(b, 0x08);
		out.entries = at<uint64_t>(b, i_entries);
		out.flags = at<uint32_t>(b, i_flags);
		out.chain_bytes = at<uint32_t>(b, i_chain);
		out.format = at<uint32_t>(b, i_format);
		out.width = at<uint16_t>(b, i_width);
		out.height = at<uint16_t>(b, i_height);
		out.depth = std::max<uint16_t>(1, at<uint16_t>(b, i_depth));
		out.streams = b[i_streams];
		return out.width && out.height && mip_bytes(out.format, 1, 1) != 0;
	}

	bool mip_chain(game_process& game, const xpak_set& packs, const image_info& image, std::vector<mip>& levels, std::string& error)
	{
		levels.clear();
		const auto level_of = [&](uint64_t size) {
			for (int level = 0; size && level < 16; ++level)
			{
				if (mip_bytes(image.format, image.width >> level, image.height >> level, image.depth >> level) == size)
				{
					return level;
				}
			}
			return -1;
		};
		const auto make = [&](int level) {
			mip m;
			m.format = image.format;
			m.level = level;
			m.width = std::max(1, image.width >> level);
			m.height = std::max(1, image.height >> level);
			m.depth = std::max(1, image.depth >> level);
			return m;
		};
		std::map<int, uint64_t> keys;
		if (image.streams && image.streams <= 16 && is_pointer(image.entries) && packs.is_open())
		{
			const auto entries = game.read_bytes(image.entries, size_t(image.streams) * k_stream_entry);
			for (size_t j = 0; j + k_stream_entry <= entries.size(); j += k_stream_entry)
			{
				const uint64_t key = at<uint64_t>(entries, j);
				if (const int level = key ? level_of(packs.raw_size(key)) : -1; level >= 0)
				{
					keys.emplace(level, key);
				}
			}
		}
		if ((image.flags & 0x2000) && image.streams && image.streams <= 16 &&
		    is_pointer(image.embedded_pixels) && is_pointer(image.entries))
		{
			const auto entry = game.read_bytes(image.entries, k_stream_entry);
			const uint64_t bytes = (at<uint64_t>(entry, 24) >> 4) & 0x1FFFFFFF;
			const int level = level_of(bytes);
			if (entry.size() == k_stream_entry && level >= 0 && bytes <= (256u << 20) &&
			    (keys.empty() || level < keys.begin()->first))
			{
				mip m = make(level);
				m.bytes = game.read_bytes(image.embedded_pixels, static_cast<size_t>(bytes));
				if (m.bytes.size() == bytes)
				{
					levels.push_back(std::move(m));
				}
			}
		}
		for (auto it = keys.begin(); it != keys.end() && (levels.empty() || it->first == static_cast<int>(levels.back().level) + 1); ++it)
		{
			mip m = make(it->first);
			if (!packs.read(it->second, m.bytes, error))
			{
				break;
			}
			levels.push_back(std::move(m));
		}
		if (!levels.empty())
		{
			return true;
		}
		if (is_pointer(image.pixels) && image.chain_bytes && image.chain_bytes <= (256u << 20))
		{
			const auto chain = game.read_bytes(image.pixels, image.chain_bytes);
			size_t at_byte = 0;
			for (int level = 0; !chain.empty() && level < 16; ++level)
			{
				const uint64_t size = mip_bytes(image.format, image.width >> level, image.height >> level, image.depth >> level);
				if (!size || at_byte + size > chain.size())
				{
					break;
				}
				mip m = make(level);
				m.bytes.assign(chain.begin() + at_byte, chain.begin() + at_byte + size);
				levels.push_back(std::move(m));
				at_byte += size;
				if (m.width == 1 && m.height == 1)
				{
					break;
				}
			}
			if (!levels.empty())
			{
				return true;
			}
		}
		error = image.streams ? "no stream key of this image is in the packages" : "image pixels are not readable";
		return false;
	}

	bool top_mip(game_process& game, const xpak_set& packs, const image_info& image, mip& out, std::string& error)
	{
		std::vector<mip> levels;
		if (!mip_chain(game, packs, image, levels, error))
		{
			return false;
		}
		out = std::move(levels.front());
		return true;
	}

	bool write_dds(const std::filesystem::path& file, const std::vector<mip>& levels, std::string& error)
	{
		if (levels.empty())
		{
			error = "no pixels";
			return false;
		}
		const mip& top = levels.front();
		const uint32_t block = block_bytes(top.format);
		const uint32_t pitch = block ? std::max(1u, (top.width + 3) / 4) * block : top.width * texel_bytes(top.format);
		std::vector<uint32_t> head(32, 0);
		head[0] = 0x20534444;
		head[1] = 124;
		head[2] = 0x1007 | (block ? 0x80000 : 0x8);
		head[3] = top.height;
		head[4] = top.width;
		head[5] = block ? static_cast<uint32_t>(mip_bytes(top.format, top.width, top.height)) : pitch;
		head[6] = top.depth > 1 ? top.depth : 0;
		head[7] = static_cast<uint32_t>(levels.size());
		head[19] = 32;
		head[27] = 0x1000;
		if (levels.size() > 1)
		{
			head[2] |= 0x20000;
			head[27] |= 0x400008;
		}
		if (top.depth > 1)
		{
			head[2] |= 0x800000;
			head[27] |= 0x8;
			head[28] = 0x200000;
		}
		std::vector<uint32_t> dx10;
		if (top.format == r16)
		{
			head[20] = 0x20000;
			head[22] = 16;
			head[23] = 0xFFFF;
		}
		else
		{
			head[20] = 0x4;
			head[21] = 0x30315844;
			dx10 = {top.format, top.depth > 1 ? 4u : 3u, 0, 1, 0};
		}
		const auto temp = std::filesystem::path(file).concat(".part");
		{
			std::ofstream stream(temp, std::ios::binary);
			stream.write(reinterpret_cast<const char*>(head.data()), 128);
			stream.write(reinterpret_cast<const char*>(dx10.data()), static_cast<std::streamsize>(dx10.size() * 4));
			for (const auto& level : levels)
			{
				stream.write(reinterpret_cast<const char*>(level.bytes.data()), static_cast<std::streamsize>(level.bytes.size()));
			}
			if (!stream)
			{
				error = std::format("cannot write {}", file.string());
				return false;
			}
		}
		std::error_code fs_error;
		std::filesystem::rename(temp, file, fs_error);
		return !fs_error;
	}

	bool write_dds(const std::filesystem::path& file, const mip& image, std::string& error)
	{
		return write_dds(file, std::vector<mip>{image}, error);
	}

	bool write_image(const std::filesystem::path& stem, const std::vector<mip>& levels, std::filesystem::path& written, std::string& error)
	{
		if (levels.empty())
		{
			error = "no pixels";
			return false;
		}
		const mip& top = levels.front();
		const bool compressed = block_bytes(top.format) != 0;
		const auto dds = std::filesystem::path(stem).concat(".dds");
		if (compressed && !write_dds(dds, levels, error))
		{
			return false;
		}
		std::vector<uint8_t> rgba;
		if (top.depth == 1 && decode_rgba8(top, rgba))
		{
			written = std::filesystem::path(stem).concat(".png");
			return write_png(written, top.width, top.height, rgba, error);
		}
		written = dds;
		return compressed || write_dds(dds, levels, error);
	}

	bool write_image(const std::filesystem::path& stem, const mip& image, std::filesystem::path& written, std::string& error)
	{
		return write_image(stem, std::vector<mip>{image}, written, error);
	}
}
