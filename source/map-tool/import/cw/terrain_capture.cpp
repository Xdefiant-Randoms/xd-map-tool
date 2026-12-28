#include "import/cw/terrain_capture.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <fstream>
#include <map>

#include <windows.h>
#include <objbase.h>
#include <wincodec.h>

#pragma comment(lib, "windowscodecs.lib")

namespace map_tool::cw
{
	namespace
	{
		constexpr size_t k_root_size = 472;
		constexpr uint32_t k_dx10 = 0x30315844;
		constexpr uint32_t k_dxt5 = 0x35545844;
		constexpr uint32_t k_r32_uint = 42, k_bc3 = 77, k_bc3_srgb = 78;

		std::vector<uint8_t> read_file(const std::filesystem::path& file, size_t limit = SIZE_MAX)
		{
			std::ifstream stream(file, std::ios::binary);
			std::vector<uint8_t> bytes;
			if (!stream)
			{
				return bytes;
			}
			stream.seekg(0, std::ios::end);
			const auto size = std::min(static_cast<size_t>(stream.tellg()), limit);
			stream.seekg(0);
			bytes.resize(size);
			stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size));
			return bytes;
		}

		template <typename T>
		T at(const std::vector<uint8_t>& bytes, size_t offset)
		{
			T value{};
			if (offset + sizeof(T) <= bytes.size())
			{
				std::memcpy(&value, bytes.data() + offset, sizeof(T));
			}
			return value;
		}

		enum class dds_kind
		{
			other,
			r16,
			r32_uint,
			bc3,
		};

		struct dds_info
		{
			dds_kind kind = dds_kind::other;
			uint32_t width = 0, height = 0;
			size_t data_offset = 0;
			uintmax_t file_size = 0;
		};

		dds_info inspect(const std::filesystem::path& file)
		{
			dds_info info;
			const auto head = read_file(file, 148);
			std::error_code error;
			info.file_size = std::filesystem::file_size(file, error);
			if (head.size() < 128 || std::memcmp(head.data(), "DDS ", 4) != 0)
			{
				return info;
			}
			info.height = at<uint32_t>(head, 12);
			info.width = at<uint32_t>(head, 16);
			const auto four_cc = at<uint32_t>(head, 84);
			const auto pixels = static_cast<uintmax_t>(info.width) * info.height;
			if (four_cc == k_dx10)
			{
				info.data_offset = 148;
				const auto format = at<uint32_t>(head, 128);
				if (format == k_r32_uint && info.file_size >= 148 + pixels * 4)
				{
					info.kind = dds_kind::r32_uint;
				}
				else if (format == k_bc3 || format == k_bc3_srgb)
				{
					info.kind = dds_kind::bc3;
				}
				return info;
			}
			info.data_offset = 128;
			if (four_cc == k_dxt5)
			{
				info.kind = dds_kind::bc3;
			}
			else if (info.file_size == 128 + pixels * 2)
			{
				info.kind = dds_kind::r16;
			}
			return info;
		}

		int binding_of(const std::filesystem::path& file)
		{
			const auto name = file.filename().string();
			return name.rfind("binding_", 0) == 0 ? std::atoi(name.c_str() + 8) : -1;
		}

		std::vector<uint8_t> decode_bc3(const uint8_t* data, size_t size, uint32_t width, uint32_t height)
		{
			std::vector<uint8_t> bgr(static_cast<size_t>(width) * height * 3);
			const uint32_t blocks_x = (width + 3) / 4, blocks_y = (height + 3) / 4;
			if (size < static_cast<size_t>(blocks_x) * blocks_y * 16)
			{
				return {};
			}
			for (uint32_t by = 0; by < blocks_y; ++by)
			{
				for (uint32_t bx = 0; bx < blocks_x; ++bx)
				{
					const uint8_t* block = data + (static_cast<size_t>(by) * blocks_x + bx) * 16 + 8;
					uint16_t c[2];
					std::memcpy(c, block, 4);
					uint32_t indices;
					std::memcpy(&indices, block + 4, 4);
					uint8_t palette[4][3];
					for (int i = 0; i < 2; ++i)
					{
						palette[i][2] = static_cast<uint8_t>(((c[i] >> 11) & 31) * 255 / 31);
						palette[i][1] = static_cast<uint8_t>(((c[i] >> 5) & 63) * 255 / 63);
						palette[i][0] = static_cast<uint8_t>((c[i] & 31) * 255 / 31);
					}
					for (int k = 0; k < 3; ++k)
					{
						palette[2][k] = static_cast<uint8_t>((2 * palette[0][k] + palette[1][k]) / 3);
						palette[3][k] = static_cast<uint8_t>((palette[0][k] + 2 * palette[1][k]) / 3);
					}
					for (uint32_t py = 0; py < 4; ++py)
					{
						for (uint32_t px = 0; px < 4; ++px)
						{
							const uint32_t x = bx * 4 + px, y = by * 4 + py;
							if (x >= width || y >= height)
							{
								continue;
							}
							const auto& p = palette[(indices >> (2 * (py * 4 + px))) & 3];
							std::memcpy(&bgr[(static_cast<size_t>(y) * width + x) * 3], p, 3);
						}
					}
				}
			}
			return bgr;
		}

		bool write_png(const std::filesystem::path& out, const std::vector<uint8_t>& bgr, uint32_t width, uint32_t height, std::string& error)
		{
			const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
			const bool uninit = SUCCEEDED(init);
			bool ok = false;
			IWICImagingFactory* factory = nullptr;
			IWICStream* stream = nullptr;
			IWICBitmapEncoder* encoder = nullptr;
			IWICBitmapFrameEncode* frame = nullptr;
			auto temp = out;
			temp += L".tmp";
			do
			{
				if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
				    FAILED(factory->CreateStream(&stream)) || FAILED(stream->InitializeFromFilename(temp.c_str(), GENERIC_WRITE)) ||
				    FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
				    FAILED(encoder->Initialize(stream, WICBitmapEncoderNoCache)) || FAILED(encoder->CreateNewFrame(&frame, nullptr)) ||
				    FAILED(frame->Initialize(nullptr)) || FAILED(frame->SetSize(width, height)))
				{
					error = "WIC PNG encoder setup failed";
					break;
				}
				WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
				if (FAILED(frame->SetPixelFormat(&format)) || format != GUID_WICPixelFormat24bppBGR ||
				    FAILED(frame->WritePixels(height, width * 3, static_cast<UINT>(bgr.size()), const_cast<BYTE*>(bgr.data()))) ||
				    FAILED(frame->Commit()) || FAILED(encoder->Commit()))
				{
					error = "WIC PNG write failed";
					break;
				}
				ok = true;
			} while (false);
			if (frame) frame->Release();
			if (encoder) encoder->Release();
			if (stream) stream->Release();
			if (factory) factory->Release();
			if (uninit)
			{
				CoUninitialize();
			}
			std::error_code fs_error;
			if (ok)
			{
				std::filesystem::rename(temp, out, fs_error);
				if (fs_error)
				{
					error = std::format("cannot write {}: {}", out.string(), fs_error.message());
					ok = false;
				}
			}
			if (!ok)
			{
				std::filesystem::remove(temp, fs_error);
			}
			return ok;
		}
	}

	std::filesystem::path terrain_capture::find(const std::filesystem::path& capture)
	{
		std::filesystem::path best;
		std::filesystem::file_time_type best_time{};
		std::error_code error;
		for (auto it = std::filesystem::recursive_directory_iterator(capture / "terrain_source", error); !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error))
		{
			std::error_code item_error;
			if (it->path().filename() != "header.terraingfx.bin" || !it->is_regular_file(item_error))
			{
				continue;
			}
			const auto time = std::filesystem::last_write_time(it->path(), item_error);
			if (best.empty() || time > best_time)
			{
				best = it->path().parent_path();
				best_time = time;
			}
		}
		return best;
	}

	const terrain_mapping& terrain_capture::finest() const
	{
		return *std::min_element(mappings_.begin(), mappings_.end(), [](const auto& a, const auto& b) { return a.cell < b.cell; });
	}

	bool terrain_capture::load(const std::filesystem::path& folder, std::string& error)
	{
		mappings_.clear();
		heights_.clear();
		const auto header = read_file(folder / "header.terraingfx.bin");
		const auto roots = read_file(folder / "mapping_root_0010.bin");
		const auto count = at<uint32_t>(header, 8);
		if (count == 0 || count > 64 || roots.size() < count * k_root_size)
		{
			error = "terrain capture has no mapping roots";
			return false;
		}
		for (uint32_t m = 0; m < count; ++m)
		{
			const size_t r = m * k_root_size;
			terrain_mapping mapping;
			mapping.origin_x = at<float>(roots, r + 0xE8);
			mapping.origin_y = at<float>(roots, r + 0xEC);
			mapping.cell = at<float>(roots, r + 0xF0);
			mapping.cells_w = at<uint16_t>(roots, r + 0x100);
			mapping.cells_h = at<uint16_t>(roots, r + 0x102);
			if (m == 0)
			{
				bias_ = at<float>(roots, r + 0xF4);
				range_ = at<float>(roots, r + 0xF8);
				z_offset_ = -at<float>(roots, r + 0x58);
			}
			if (!(mapping.cell > 0) || mapping.cells_w <= 0 || mapping.cells_h <= 0)
			{
				error = std::format("terrain mapping {} is malformed", m);
				return false;
			}
			mappings_.push_back(mapping);
		}

		std::map<int, std::pair<std::filesystem::path, dds_info>> images;
		std::error_code dir_error;
		for (const auto& item : std::filesystem::directory_iterator(folder / "terrain_images", dir_error))
		{
			if (item.path().extension() == ".dds" && binding_of(item.path()) >= 0)
			{
				images.emplace(binding_of(item.path()), std::pair{item.path(), inspect(item.path())});
			}
		}
		const std::pair<std::filesystem::path, dds_info>* atlas = nullptr;
		for (const auto& [binding, image] : images)
		{
			if (image.second.kind == dds_kind::r16 && image.second.width == image.second.height &&
			    (!atlas || image.second.width > atlas->second.width))
			{
				atlas = &image;
			}
		}
		if (!atlas)
		{
			error = "terrain capture has no R16 height atlas";
			return false;
		}
		int previous_mask = -1;
		for (auto& mapping : mappings_)
		{
			for (const auto& [binding, image] : images)
			{
				if (binding <= previous_mask || image.second.kind != dds_kind::r32_uint ||
				    image.second.width != static_cast<uint32_t>(mapping.cells_w / 8) || image.second.height != static_cast<uint32_t>(mapping.cells_h / 4))
				{
					continue;
				}
				for (auto it = images.find(binding); it != images.begin();)
				{
					--it;
					if (it->first <= previous_mask)
					{
						break;
					}
					if (it->second.second.kind == dds_kind::bc3)
					{
						mapping.colour_dds = it->second.first;
						break;
					}
				}
				previous_mask = binding;
				break;
			}
		}

		size_ = static_cast<int>(atlas->second.width);
		const auto bytes = read_file(atlas->first);
		heights_.resize(static_cast<size_t>(size_) * size_);
		std::memcpy(heights_.data(), bytes.data() + atlas->second.data_offset, heights_.size() * 2);
		origin_x_ = whole().origin_x;
		origin_y_ = whole().origin_y;
		spacing_ = whole().cell * whole().cells_w / (size_ + 1.0);
		return true;
	}

	double terrain_capture::height(double x, double y) const
	{
		const double px = std::clamp((x - origin_x_) / spacing_, 0.0, size_ - 1.0);
		const double py = std::clamp((y - origin_y_) / spacing_, 0.0, size_ - 1.0);
		const int x0 = static_cast<int>(px), y0 = static_cast<int>(py);
		const int x1 = std::min(x0 + 1, size_ - 1), y1 = std::min(y0 + 1, size_ - 1);
		const double fx = px - x0, fy = py - y0;
		const auto h = [&](int row, int col) { return heights_[static_cast<size_t>(row) * size_ + col] / 65535.0; };
		const double s = (h(y0, x0) * (1 - fx) + h(y0, x1) * fx) * (1 - fy) + (h(y1, x0) * (1 - fx) + h(y1, x1) * fx) * fy;
		return bias_ + range_ * s + z_offset_;
	}

	bool terrain_capture::load_colour(const terrain_mapping& mapping, std::vector<uint8_t>& bgr, int& width, int& height)
	{
		if (mapping.colour_dds.empty())
		{
			return false;
		}
		const auto info = inspect(mapping.colour_dds);
		if (info.kind != dds_kind::bc3)
		{
			return false;
		}
		const auto bytes = read_file(mapping.colour_dds);
		bgr = decode_bc3(bytes.data() + info.data_offset, bytes.size() - info.data_offset, info.width, info.height);
		width = static_cast<int>(info.width);
		height = static_cast<int>(info.height);
		return !bgr.empty();
	}

	bool terrain_capture::colour_to_png(const std::filesystem::path& dds, const std::filesystem::path& out, std::string& error)
	{
		std::error_code fs_error;
		if (std::filesystem::is_regular_file(out, fs_error) && std::filesystem::last_write_time(out, fs_error) >= std::filesystem::last_write_time(dds, fs_error))
		{
			return true;
		}
		const auto info = inspect(dds);
		if (info.kind != dds_kind::bc3)
		{
			error = std::format("{} is not BC3", dds.filename().string());
			return false;
		}
		const auto bytes = read_file(dds);
		const auto bgr = decode_bc3(bytes.data() + info.data_offset, bytes.size() - info.data_offset, info.width, info.height);
		if (bgr.empty())
		{
			error = std::format("{} is truncated", dds.filename().string());
			return false;
		}
		std::filesystem::create_directories(out.parent_path(), fs_error);
		return write_png(out, bgr, info.width, info.height, error);
	}
}
