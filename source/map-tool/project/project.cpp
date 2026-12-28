#include "project/project.hpp"

#include <cstring>
#include <format>
#include <fstream>

#include "core/binary_reader.hpp"
#include "zombies/authoring.hpp"

namespace map_tool::project
{
	namespace
	{
		enum tag : uint8_t
		{
			tag_null = 0,
			tag_false = 1,
			tag_true = 2,
			tag_int = 3,
			tag_double = 4,
			tag_string = 5,
			tag_array = 6,
			tag_object = 7,
		};

		constexpr int k_max_depth = 64;

		void put(std::vector<uint8_t>& out, const void* data, const size_t size)
		{
			const auto* bytes = static_cast<const uint8_t*>(data);
			out.insert(out.end(), bytes, bytes + size);
		}

		void put_u32(std::vector<uint8_t>& out, const uint32_t v) { put(out, &v, 4); }

		void put_string(std::vector<uint8_t>& out, const char* text, const uint32_t length)
		{
			put_u32(out, length);
			put(out, text, length);
		}

		void encode_value(std::vector<uint8_t>& out, const rapidjson::Value& v)
		{
			switch (v.GetType())
			{
			case rapidjson::kNullType:
				out.push_back(tag_null);
				break;
			case rapidjson::kFalseType:
				out.push_back(tag_false);
				break;
			case rapidjson::kTrueType:
				out.push_back(tag_true);
				break;
			case rapidjson::kNumberType:
				if (v.IsInt64() && !v.IsDouble())
				{
					out.push_back(tag_int);
					const int64_t i = v.GetInt64();
					put(out, &i, 8);
				}
				else
				{
					out.push_back(tag_double);
					const double d = v.GetDouble();
					put(out, &d, 8);
				}
				break;
			case rapidjson::kStringType:
				out.push_back(tag_string);
				put_string(out, v.GetString(), v.GetStringLength());
				break;
			case rapidjson::kArrayType:
				out.push_back(tag_array);
				put_u32(out, v.Size());
				for (const auto& item : v.GetArray())
				{
					encode_value(out, item);
				}
				break;
			case rapidjson::kObjectType:
				out.push_back(tag_object);
				put_u32(out, v.MemberCount());
				for (const auto& member : v.GetObject())
				{
					put_string(out, member.name.GetString(), member.name.GetStringLength());
					encode_value(out, member.value);
				}
				break;
			}
		}

		bool read_string(binary_reader& r, std::string& out)
		{
			const uint32_t length = r.u32();
			if (r.failed() || r.position() + length > r.size())
			{
				return false;
			}
			out.resize(length);
			for (uint32_t i = 0; i < length; ++i)
			{
				out[i] = static_cast<char>(r.u8());
			}
			return !r.failed();
		}

		bool decode_value(binary_reader& r, rapidjson::Value& out, rapidjson::Document::AllocatorType& allocator, const int depth)
		{
			if (depth > k_max_depth)
			{
				return false;
			}
			const uint8_t t = r.u8();
			switch (t)
			{
			case tag_null:
				out.SetNull();
				break;
			case tag_false:
				out.SetBool(false);
				break;
			case tag_true:
				out.SetBool(true);
				break;
			case tag_int:
				out.SetInt64(r.read<int64_t>());
				break;
			case tag_double:
				out.SetDouble(r.read<double>());
				break;
			case tag_string:
			{
				std::string text;
				if (!read_string(r, text))
				{
					return false;
				}
				out.SetString(text.c_str(), static_cast<rapidjson::SizeType>(text.size()), allocator);
				break;
			}
			case tag_array:
			{
				const uint32_t count = r.u32();
				if (count > r.size())
				{
					return false;
				}
				out.SetArray();
				out.Reserve(count, allocator);
				for (uint32_t i = 0; i < count; ++i)
				{
					rapidjson::Value item;
					if (!decode_value(r, item, allocator, depth + 1))
					{
						return false;
					}
					out.PushBack(item, allocator);
				}
				break;
			}
			case tag_object:
			{
				const uint32_t count = r.u32();
				if (count > r.size())
				{
					return false;
				}
				out.SetObject();
				for (uint32_t i = 0; i < count; ++i)
				{
					std::string key;
					rapidjson::Value item;
					if (!read_string(r, key) || !decode_value(r, item, allocator, depth + 1))
					{
						return false;
					}
					out.AddMember(rapidjson::Value(key.c_str(), static_cast<rapidjson::SizeType>(key.size()), allocator), item, allocator);
				}
				break;
			}
			default:
				return false;
			}
			return !r.failed();
		}
	}

	std::vector<uint8_t> encode(const rapidjson::Value& value)
	{
		std::vector<uint8_t> out;
		out.insert(out.end(), {'X', 'D', 'P', 'J'});
		put_u32(out, k_version);
		encode_value(out, value);
		return out;
	}

	bool decode(const std::vector<uint8_t>& bytes, rapidjson::Document& out)
	{
		if (bytes.size() < 8 || std::memcmp(bytes.data(), "XDPJ", 4) != 0)
		{
			return false;
		}
		binary_reader r(bytes);
		r.skip(4);
		if (r.u32() > k_version)
		{
			return false;
		}
		out.SetNull();
		return decode_value(r, out, out.GetAllocator(), 0) && r.at_end();
	}

	bool save(const std::filesystem::path& file, const rapidjson::Value& value, std::string& error)
	{
		const auto bytes = encode(value);
		std::error_code ignored;
		std::filesystem::create_directories(file.parent_path(), ignored);
		auto temp = file;
		temp += ".tmp";
		{
			std::ofstream stream(temp, std::ios::binary | std::ios::trunc);
			if (!stream)
			{
				error = std::format("cannot write {}", temp.string());
				return false;
			}
			stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
			if (!stream.good())
			{
				error = std::format("write failed: {}", temp.string());
				return false;
			}
		}
		std::filesystem::rename(temp, file, ignored);
		if (ignored)
		{
			error = std::format("cannot replace {}: {}", file.string(), ignored.message());
			return false;
		}
		return true;
	}

	bool load(const std::filesystem::path& file, rapidjson::Document& out, std::string& error)
	{
		std::ifstream stream(file, std::ios::binary);
		if (!stream)
		{
			error = std::format("cannot open {}", file.string());
			return false;
		}
		const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
		if (!decode(bytes, out) || !out.IsObject())
		{
			error = std::format("{} is not a map tool project", file.filename().string());
			return false;
		}
		return true;
	}

	void make_default(rapidjson::Document& out, const std::string& pack, const std::string& map)
	{
		auto& a = out.GetAllocator();
		out.SetObject();
		auto str = [&](const std::string& s) { return rapidjson::Value(s.c_str(), static_cast<rapidjson::SizeType>(s.size()), a); };
		auto vec3 = [&](const double x, const double y, const double z)
		{
			rapidjson::Value v(rapidjson::kArrayType);
			v.PushBack(x, a).PushBack(y, a).PushBack(z, a);
			return v;
		};

		rapidjson::Value zombie_mode;
		zombies::make_default(zombie_mode, a);
		out.AddMember("zombies", zombie_mode, a);
		out.AddMember("version", static_cast<int>(k_version), a);
		out.AddMember("name", str(map), a);
		out.AddMember("pack", str(pack), a);
		out.AddMember("map", str(map), a);

		rapidjson::Value import(rapidjson::kObjectType);
		import.AddMember("subdivisions", 8, a);
		import.AddMember("playAreaOnly", false, a);
		import.AddMember("margin", 60.0, a);
		import.AddMember("offset", vec3(0, 0, 0), a);
		import.AddMember("yaw", 0.0, a);
		import.AddMember("scale", 1.0, a);
		out.AddMember("import", import, a);

		out.AddMember("materials", rapidjson::Value(rapidjson::kObjectType), a);
		out.AddMember("spawns", rapidjson::Value(rapidjson::kArrayType), a);
		out.AddMember("objectives", rapidjson::Value(rapidjson::kArrayType), a);
		out.AddMember("volumes", rapidjson::Value(rapidjson::kArrayType), a);
		out.AddMember("blockers", rapidjson::Value(rapidjson::kArrayType), a);
		rapidjson::Value waypoints(rapidjson::kObjectType);
		waypoints.AddMember("nodes", rapidjson::Value(rapidjson::kArrayType), a);
		waypoints.AddMember("links", rapidjson::Value(rapidjson::kArrayType), a);
		out.AddMember("waypoints", waypoints, a);

		rapidjson::Value lighting(rapidjson::kObjectType);
		lighting.AddMember("preset", str("default"), a);
		lighting.AddMember("hour", 14.0, a);
		lighting.AddMember("sunAzimuth", 135.0, a);
		lighting.AddMember("sunElevation", 50.0, a);
		lighting.AddMember("sunIntensity", 2.2, a);
		lighting.AddMember("sunColor", vec3(1.0, 0.95, 0.86), a);
		lighting.AddMember("ambient", 1.1, a);
		lighting.AddMember("fogDensity", 0.0, a);
		lighting.AddMember("fogColor", vec3(0.75, 0.78, 0.8), a);
		lighting.AddMember("exposure", 1.0, a);
		out.AddMember("lighting", lighting, a);

		out.AddMember("placed", rapidjson::Value(rapidjson::kArrayType), a);
	}
}
