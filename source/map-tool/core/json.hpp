#pragma once
#include <string>
#include <string_view>

#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

namespace map_tool::json
{
	using writer = rapidjson::Writer<rapidjson::StringBuffer>;

	inline void key(writer& w, const std::string_view name) { w.Key(name.data(), static_cast<rapidjson::SizeType>(name.size())); }

	inline void string(writer& w, const std::string_view value)
	{
		w.String(value.data(), static_cast<rapidjson::SizeType>(value.size()));
	}

	inline void field(writer& w, const std::string_view name, const std::string_view value)
	{
		key(w, name);
		string(w, value);
	}

	inline void field(writer& w, const std::string_view name, const int value)
	{
		key(w, name);
		w.Int(value);
	}

	inline void field(writer& w, const std::string_view name, const double value)
	{
		key(w, name);
		w.Double(value);
	}

	inline void field(writer& w, const std::string_view name, const bool value)
	{
		key(w, name);
		w.Bool(value);
	}

	inline std::string error(const std::string_view message)
	{
		rapidjson::StringBuffer buffer;
		writer w(buffer);
		w.StartObject();
		field(w, "error", message);
		w.EndObject();
		return buffer.GetString();
	}

	inline std::string get_string(const rapidjson::Value& object, const char* name, std::string fallback = {})
	{
		if (object.IsObject())
		{
			const auto it = object.FindMember(name);
			if (it != object.MemberEnd() && it->value.IsString())
			{
				return it->value.GetString();
			}
		}
		return fallback;
	}

	inline double get_double(const rapidjson::Value& object, const char* name, const double fallback)
	{
		if (object.IsObject())
		{
			const auto it = object.FindMember(name);
			if (it != object.MemberEnd() && it->value.IsNumber())
			{
				return it->value.GetDouble();
			}
		}
		return fallback;
	}
}
