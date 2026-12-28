#include "test_util.hpp"

#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include <wincodec.h>
#include <wrl/client.h>

#include "capture/t9/images.hpp"
#include "capture/t9/xpak.hpp"

#pragma comment(lib, "windowscodecs.lib")

using namespace map_tool;

namespace
{
	std::filesystem::path env_or(const char* name, const char* fallback)
	{
		char* value = nullptr;
		size_t size = 0;
		std::filesystem::path out = fallback;
		if (_dupenv_s(&value, &size, name) == 0 && value)
		{
			out = value;
		}
		std::free(value);
		return out;
	}

	bool load_png(const std::filesystem::path& file, uint32_t& w, uint32_t& h, std::vector<uint8_t>& rgba)
	{
		Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
		Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
		Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
		Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
		if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
		    FAILED(factory->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) ||
		    FAILED(decoder->GetFrame(0, &frame)) || FAILED(factory->CreateFormatConverter(&converter)) ||
		    FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) ||
		    FAILED(converter->GetSize(&w, &h)))
		{
			return false;
		}
		rgba.resize(size_t(w) * h * 4);
		return SUCCEEDED(converter->CopyPixels(nullptr, w * 4, static_cast<UINT>(rgba.size()), rgba.data()));
	}

	struct sample
	{
		const char* name;
		uint64_t key;
		uint32_t format, width, height;
		int tolerance;
	};
}

int main()
{
	CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	const auto game = env_or("XD_CW_GAME", "G:/SteamLibrary/steamapps/common/Call of Duty Black Ops Cold War");
	const auto capture = env_or("XD_MAP_TOOL_CAPTURE", "E:/Tools/Tools/Greyhound-kxboo/exports/nuketown84");
	std::error_code error;
	if (!std::filesystem::exists(game / "zone", error) || !std::filesystem::exists(capture / "world" / "images", error))
	{
		std::printf("cw_streams_test: game or capture missing - skipped\n");
		return 0;
	}
	capture::t9::xpak_set packs;
	std::string open_error;
	CHECK(packs.open(game, open_error));
	if (!packs.is_open())
	{
		std::printf("open: %s\n", open_error.c_str());
		return test::exit_code("cw_streams_test");
	}
	std::printf("%zu packs, %zu records\n", packs.pack_count(), packs.record_count());
	CHECK(packs.pack_count() > 10);

	const sample samples[] = {
	    {"i_t9_nt6_dirt_rocky_sand_c", 0x33b38b84631b8017ull, 99, 2048, 2048, 0},
	    {"i_cp_rave_wood_planks_worn_c", 0x08201fd71cb9c19bull, 72, 1024, 1024, 4},
	    {"i_cp_rave_wood_planks_worn_g", 0x21370f57f928d97bull, 80, 1024, 1024, 2},
	    {"i_cp_rave_wood_planks_worn_n", 0x5d440db2e4e2e71full, 98, 1024, 1024, 0},
	};
	const auto png_dir = capture / "world" / "images" / "black_ops_cw" / "ximages";
	for (const auto& s : samples)
	{
		capture::t9::mip m;
		m.format = s.format;
		m.width = s.width;
		m.height = s.height;
		std::string read_error;
		const uint64_t size = packs.raw_size(s.key);
		CHECK(size == capture::t9::mip_bytes(s.format, s.width, s.height));
		CHECK(packs.read(s.key, m.bytes, read_error));
		CHECK(m.bytes.size() == size);
		std::vector<uint8_t> ours, theirs;
		CHECK(capture::t9::decode_rgba8(m, ours));
		uint32_t w = 0, h = 0;
		if (!load_png(png_dir / (std::string(s.name) + ".png"), w, h, theirs))
		{
			std::printf("%s: reference PNG missing\n", s.name);
			continue;
		}
		CHECK(w == s.width && h == s.height && theirs.size() == ours.size());
		int worst = 0;
		size_t exact = 0;
		for (size_t i = 0; i < std::min(ours.size(), theirs.size()); i += 4)
		{
			int d = 0;
			for (int c = 0; c < 4; ++c)
			{
				d = std::max(d, std::abs(int(ours[i + c]) - int(theirs[i + c])));
			}
			worst = std::max(worst, d);
			exact += d == 0;
		}
		std::printf("%s: max channel error %d, %.2f%% exact\n", s.name, worst, 100.0 * exact / (ours.size() / 4));
		CHECK(worst <= s.tolerance);

		const auto out = std::filesystem::temp_directory_path() / (std::string("cw_streams_test_") + s.name);
		std::filesystem::path written;
		std::string write_error;
		CHECK(capture::t9::write_image(out, m, written, write_error));
		CHECK(written.extension() == ".png");
		std::vector<uint8_t> round;
		uint32_t rw = 0, rh = 0;
		CHECK(load_png(written, rw, rh, round) && round == ours);
		std::filesystem::remove(written, error);
	}
	CHECK(!packs.has(0x123204F8E70F7AE4ull));
	return test::exit_code("cw_streams_test");
}
