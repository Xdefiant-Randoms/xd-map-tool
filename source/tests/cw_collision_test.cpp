#include "test_util.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

#include <rapidjson/document.h>

#include "capture/t9/collision.hpp"
#include "import/cw/collision_models.hpp"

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

	std::vector<uint8_t> read_file(const std::filesystem::path& file)
	{
		std::ifstream stream(file, std::ios::binary);
		return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
	}

	std::filesystem::path find_diagnostics(const std::filesystem::path& capture)
	{
		std::error_code error;
		for (const auto& item : std::filesystem::directory_iterator(capture / "collision" / "black_ops_cw" / "brushes", error))
		{
			const auto diag = item.path() / "diagnostics";
			if (std::filesystem::is_regular_file(diag / "evidence.json", error) && std::filesystem::is_regular_file(diag / "small_records.bin", error))
			{
				return diag;
			}
		}
		return {};
	}

	class capture_blobs
	{
	public:
		bool open(const std::filesystem::path& diag)
		{
			diag_ = diag;
			const auto text = read_file(diag / "evidence.json");
			pack_ = read_file(diag / "small_records.bin");
			rapidjson::Document doc;
			doc.Parse(reinterpret_cast<const char*>(text.data()), text.size());
			if (doc.HasParseError() || !doc.IsObject() || !doc.HasMember("storage") || !doc["storage"].IsObject())
			{
				return false;
			}
			for (auto it = doc["storage"].MemberBegin(); it != doc["storage"].MemberEnd(); ++it)
			{
				const auto& v = it->value;
				if (v.IsObject() && v.HasMember("offset") && v.HasMember("bytes") && v["offset"].IsUint64() && v["bytes"].IsUint64())
				{
					slices_[it->name.GetString()] = {v["offset"].GetUint64(), v["bytes"].GetUint64()};
				}
			}
			return !slices_.empty();
		}

		std::vector<uint8_t> read(const std::string& name) const
		{
			if (const auto it = slices_.find(name); it != slices_.end())
			{
				const auto [offset, size] = it->second;
				if (offset + size <= pack_.size())
				{
					return {pack_.begin() + ptrdiff_t(offset), pack_.begin() + ptrdiff_t(offset + size)};
				}
				return {};
			}
			std::error_code error;
			const auto file = diag_ / std::filesystem::path(name).make_preferred();
			return std::filesystem::is_regular_file(file, error) ? read_file(file) : std::vector<uint8_t>{};
		}

		std::vector<std::string> records() const
		{
			std::vector<std::string> out;
			for (const auto& [name, slice] : slices_)
			{
				if (name.rfind("typed/clip_map/records/", 0) == 0)
				{
					out.push_back(name);
				}
			}
			std::sort(out.begin(), out.end());
			return out;
		}

	private:
		std::filesystem::path diag_;
		std::vector<uint8_t> pack_;
		std::unordered_map<std::string, std::pair<uint64_t, uint64_t>> slices_;
	};

	std::unordered_map<uint64_t, std::string> reference_names(const std::filesystem::path& file)
	{
		std::unordered_map<uint64_t, std::string> out;
		const auto bytes = read_file(file);
		size_t at = 12;
		uint32_t count = 0;
		if (bytes.size() < 12)
		{
			return out;
		}
		std::memcpy(&count, bytes.data() + 8, 4);
		for (uint32_t i = 0; i < count && at + 2 <= bytes.size(); ++i)
		{
			uint16_t length = 0;
			uint32_t triangles = 0;
			std::memcpy(&length, bytes.data() + at, 2);
			if (at + 2 + length + 4 > bytes.size())
			{
				break;
			}
			std::string name(reinterpret_cast<const char*>(bytes.data() + at + 2), length);
			std::memcpy(&triangles, bytes.data() + at + 2 + length, 4);
			at += 2 + length + 4 + 37ull * triangles;
			const uint64_t hash = name.rfind("xmodel_", 0) == 0 ? std::stoull(name.substr(7), nullptr, 16) : capture::t9::fnv1a64(name) & capture::t9::k_hash60;
			out.emplace(hash, std::move(name));
		}
		return out;
	}

	double area(const float* t)
	{
		const double ax = t[3] - t[0], ay = t[4] - t[1], az = t[5] - t[2];
		const double bx = t[6] - t[0], by = t[7] - t[1], bz = t[8] - t[2];
		const double cx = ay * bz - az * by, cy = az * bx - ax * bz, cz = ax * by - ay * bx;
		return 0.5 * std::sqrt(cx * cx + cy * cy + cz * cz);
	}

	std::array<float, 6> bounds(const std::vector<float>& triangles)
	{
		std::array<float, 6> b{1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f};
		for (size_t i = 0; i < triangles.size(); ++i)
		{
			b[i % 3] = std::min(b[i % 3], triangles[i]);
			b[3 + i % 3] = std::max(b[3 + i % 3], triangles[i]);
		}
		return b;
	}

	std::string compare(const capture::t9::collision_mesh& mesh, const cw::model_collision& ref)
	{
		const size_t n = mesh.flags.size();
		if (n != ref.flags.size())
		{
			return std::format("triangle count {} != {}", n, ref.flags.size());
		}
		std::string why;
		const size_t shape_floats = mesh.shape_triangles * 9;
		if (std::memcmp(mesh.triangles.data(), ref.triangles.data(), shape_floats * sizeof(float)) != 0)
		{
			double worst = 0;
			for (size_t i = 0; i < shape_floats; ++i)
			{
				worst = std::max(worst, std::fabs(double(mesh.triangles[i]) - ref.triangles[i]));
			}
			why += std::format("shape triangles differ (max {:.3g}); ", worst);
		}
		double a = 0, b = 0;
		for (size_t t = mesh.shape_triangles; t < n; ++t)
		{
			a += area(mesh.triangles.data() + 9 * t);
			b += area(ref.triangles.data() + 9 * t);
		}
		if (std::fabs(a - b) > 2e-3 * std::max(1.0, b))
		{
			why += std::format("hull area {:.3f} != {:.3f}; ", a, b);
		}
		if (n)
		{
			const auto mb = bounds(mesh.triangles), rb = bounds(ref.triangles);
			for (int k = 0; k < 6; ++k)
			{
				if (std::fabs(double(mb[k]) - rb[k]) > 1e-3)
				{
					why += std::format("bounds differ ({} vs {}); ", mb[k], rb[k]);
					break;
				}
			}
		}
		if (mesh.flags != ref.flags)
		{
			why += "flags differ; ";
		}
		return why;
	}
}

int main()
{
	const auto capture = env_or("XD_MAP_TOOL_CAPTURE", "E:/Tools/Tools/Greyhound-kxboo/exports/nuketown84");
	const auto diag = find_diagnostics(capture);
	const auto reference_file = capture / "collision" / "models.bin";
	std::error_code error;
	if (diag.empty() || !std::filesystem::is_regular_file(reference_file, error))
	{
		std::printf("cw_collision_test: capture payloads or collision/models.bin missing - skipped\n");
		return 0;
	}
	capture_blobs blobs;
	CHECK(blobs.open(diag));
	cw::collision_models reference;
	std::string load_error;
	CHECK(reference.load(reference_file, load_error));
	const auto names = reference_names(reference_file);
	CHECK(names.size() == reference.size());

	size_t models = 0, passed = 0, structural = 0, multi_bone = 0, shape_triangles = 0, hull_triangles = 0, printed = 0;
	for (const auto& record_name : blobs.records())
	{
		++models;
		const auto record = blobs.read(record_name);
		uint64_t hash = 0;
		if (record.size() >= 8)
		{
			std::memcpy(&hash, record.data(), 8);
		}
		const auto block = blobs.read(std::format("typed/clip_map/payload/0x{:X}.bin", hash));
		const auto name_it = names.find(hash & capture::t9::k_hash60);
		const std::string name = name_it == names.end() ? std::format("<hash {:x}>", hash & capture::t9::k_hash60) : name_it->second;
		std::string why;
		capture::t9::collision_mesh mesh;
		const cw::model_collision* ref = name_it == names.end() ? nullptr : reference.find_model(name);
		if (block.empty())
		{
			why = "payload missing";
		}
		else if (!capture::t9::decode_collision(block, mesh, why))
		{
			why = "decode: " + why;
		}
		else
		{
			uint64_t length = 0;
			std::memcpy(&length, block.data(), 8);
			const bool padding_zero = std::all_of(block.begin() + 8, block.begin() + 0x100, [](const uint8_t v) { return v == 0; });
			if (length + 0x100 != block.size() || !padding_zero || ((mesh.layout_end + 3) & ~size_t(3)) != block.size())
			{
				++structural;
				why = std::format("layout end {:#x} does not close the {:#x}-byte block; ", mesh.layout_end, block.size());
			}
			multi_bone += mesh.multi_bone ? 1 : 0;
			shape_triangles += mesh.shape_triangles;
			hull_triangles += mesh.flags.size() - mesh.shape_triangles;
			why += ref ? compare(mesh, *ref) : "no reference entry";
		}
		if (why.empty())
		{
			++passed;
		}
		else if (++printed <= 20)
		{
			std::printf("  FAIL %s: %s\n", name.c_str(), why.c_str());
		}
	}
	std::printf("models %zu, triangles %zu (shape %zu, hull %zu), multi-bone %zu, structural failures %zu\n", models, shape_triangles + hull_triangles,
	    shape_triangles, hull_triangles, multi_bone, structural);
	std::printf("PASS %zu / %zu (%.2f%%)\n", passed, models, models ? 100.0 * double(passed) / double(models) : 0.0);
	CHECK(models > 0);
	CHECK(passed == models);
	return test::exit_code("cw_collision_test");
}
