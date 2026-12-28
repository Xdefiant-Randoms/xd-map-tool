#include "render/image_decode.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>

#include <windows.h>
#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>

#pragma comment(lib, "windowscodecs.lib")

namespace map_tool::render
{
	namespace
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

		IWICImagingFactory* factory()
		{
			thread_local Microsoft::WRL::ComPtr<IWICImagingFactory> instance;
			if (!instance)
			{
				CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&instance));
			}
			return instance.Get();
		}
	}

	bool decode_image(const std::filesystem::path& file, const uint32_t max_size, rgba_image& out)
	{
		thread_local com_scope com;
		auto* wic = factory();
		if (!wic)
		{
			return false;
		}
		Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
		Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
		if (FAILED(wic->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) ||
		    FAILED(decoder->GetFrame(0, &frame)))
		{
			return false;
		}
		UINT width = 0, height = 0;
		frame->GetSize(&width, &height);
		if (!width || !height)
		{
			return false;
		}
		Microsoft::WRL::ComPtr<IWICBitmapSource> source = frame;
		const uint32_t longest = std::max(width, height);
		if (max_size && longest > max_size)
		{
			const double scale = static_cast<double>(max_size) / longest;
			const UINT w = std::max<UINT>(1, static_cast<UINT>(width * scale + 0.5));
			const UINT h = std::max<UINT>(1, static_cast<UINT>(height * scale + 0.5));
			Microsoft::WRL::ComPtr<IWICBitmapScaler> scaler;
			if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) && SUCCEEDED(scaler->Initialize(source.Get(), w, h, WICBitmapInterpolationModeFant)))
			{
				source = scaler;
				width = w;
				height = h;
			}
		}
		Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
		if (FAILED(wic->CreateFormatConverter(&converter)) ||
		    FAILED(converter->Initialize(source.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
		{
			return false;
		}
		out.width = width;
		out.height = height;
		out.pixels.resize(static_cast<size_t>(width) * height * 4);
		return SUCCEEDED(converter->CopyPixels(nullptr, width * 4, static_cast<UINT>(out.pixels.size()), out.pixels.data()));
	}
	bool load_dds(const std::filesystem::path& file, const uint32_t max_size, compressed_image& out)
	{
		out = {};
		std::ifstream stream(file, std::ios::binary);
		uint32_t head[37]{};
		if (!stream.read(reinterpret_cast<char*>(head), sizeof(head)) || head[0] != 0x20534444 || head[21] != 0x30315844)
		{
			return false;
		}
		uint32_t block = 0;
		switch (head[32])
		{
		case 71: case 72: case 80: case 81:
			block = 8;
			break;
		case 74: case 75: case 77: case 78: case 83: case 84: case 95: case 96: case 98: case 99:
			block = 16;
			break;
		default:
			return false;
		}
		out.dxgi = head[32];
		uint32_t width = head[4], height = head[3];
		const uint32_t count = std::max(1u, head[7]);
		for (uint32_t level = 0; level < count && width && height; ++level)
		{
			const size_t bytes = size_t(std::max(1u, (width + 3) / 4)) * std::max(1u, (height + 3) / 4) * block;
			std::vector<uint8_t> data(bytes);
			if (!stream.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(bytes)))
			{
				break;
			}
			if (std::max(width, height) <= max_size || (out.levels.empty() && level + 1 == count))
			{
				if (out.levels.empty())
				{
					out.width = width;
					out.height = height;
				}
				out.levels.push_back(std::move(data));
			}
			width = std::max(1u, width / 2);
			height = std::max(1u, height / 2);
		}
		return !out.levels.empty();
	}
}
