#include "import/cw/shading_table.hpp"

#include <cmath>
#include <fstream>

#include <rapidjson/document.h>

#include "import/cw/tint_table.hpp"

namespace map_tool::cw
{
	namespace
	{
		bool read_rgb(const rapidjson::Value& v, float out[3])
		{
			if (!v.IsArray() || v.Size() < 3)
			{
				return false;
			}
			for (rapidjson::SizeType i = 0; i < 3; ++i)
			{
				if (!v[i].IsNumber() || !std::isfinite(v[i].GetDouble()))
				{
					return false;
				}
				out[i] = static_cast<float>(v[i].GetDouble());
			}
			return true;
		}

		const rapidjson::Value* member(const rapidjson::Value& v, const char* key)
		{
			if (!v.IsObject())
			{
				return nullptr;
			}
			const auto it = v.FindMember(key);
			return it == v.MemberEnd() || it->value.IsNull() ? nullptr : &it->value;
		}

		bool is_string(const rapidjson::Value* v, std::string_view text)
		{
			return v && v->IsString() && text == v->GetString();
		}

		float number(const rapidjson::Value* v, float fallback)
		{
			return v && v->IsNumber() ? static_cast<float>(v->GetDouble()) : fallback;
		}
	}

	std::filesystem::path shading_table::find(const std::filesystem::path& capture)
	{
		std::error_code error;
		const auto file = capture / "tints" / "shading_table.json";
		return std::filesystem::is_regular_file(file, error) ? file : std::filesystem::path{};
	}

	bool shading_table::load(const std::filesystem::path& file, std::string& error)
	{
		table_.clear();
		std::ifstream stream(file, std::ios::binary);
		std::string storage{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
		rapidjson::Document doc;
		doc.ParseInsitu(storage.data());
		if (doc.HasParseError() || !doc.IsObject())
		{
			error = file.string() + " is not readable";
			return false;
		}
		for (const auto& [key, v] : doc.GetObject())
		{
			if (!v.IsObject())
			{
				continue;
			}
			shading s;
			const auto* primary = member(v, "primary_tint");
			const auto* applied = member(v, "tint_applied");
			if (applied && applied->IsTrue())
			{
				if (primary && member(*primary, "value"))
				{
					s.has_tint = read_rgb(*member(*primary, "value"), s.tint);
				}
				else if (const auto* tint = member(v, "colorTint"))
				{
					s.has_tint = read_rgb(*tint, s.tint);
				}
				s.tint_from_colour_alpha = !is_string(member(v, "tint_mask_member"), "tintMask");
			}
			if (const auto* blend = member(v, "blend"); blend && blend->IsString())
			{
				const std::string_view b = blend->GetString();
				s.blend = b == "opaque" ? shading::blend_kind::opaque : b == "alpha" ? shading::blend_kind::alpha
				    : b == "normal_only" ? shading::blend_kind::normal_only : shading::blend_kind::unknown;
			}
			s.alpha_test = member(v, "alpha_test") != nullptr;
			const auto* alpha = member(v, "alpha");
			if (!alpha)
			{
				alpha = member(v, "alpha_test");
			}
			if (alpha)
			{
				const auto* formula = member(*alpha, "formula");
				const std::string f = formula && formula->IsString() ? formula->GetString() : "";
				const auto* params = member(*alpha, "params");
				bool uses_alpha_map = f.find("alphaMap") != std::string::npos;
				if (const auto* factors = member(*alpha, "factors"); factors && factors->IsArray())
				{
					for (const auto& factor : factors->GetArray())
					{
						if (const auto* tex = member(factor, "tex"); tex && is_string(member(*tex, "member"), "alphaMap"))
						{
							uses_alpha_map = true;
						}
					}
				}
				s.alpha = uses_alpha_map ? shading::alpha_kind::alpha_map : shading::alpha_kind::colour_alpha;
				if (params)
				{
					s.alpha_scalar = number(member(*params, "alphaScalar"), 1.0f);
					s.reveal_ramp = number(member(*params, "alphaRevealRamp"), 0.5f);
					s.reveal_soft_edge = number(member(*params, "alphaRevealSoftEdge"), 0.01f);
					const auto* invert = member(*params, "invertRevealMap");
					s.reveal_invert = invert && ((invert->IsBool() && invert->GetBool()) || (invert->IsNumber() && invert->GetDouble() != 0));
				}
				s.reveal = f.find("reveal") != std::string::npos;
			}
			if (const auto* va = member(v, "uses_vertex_alpha"))
			{
				s.vertex_alpha = va->IsTrue();
			}
			if (const auto* vc = member(v, "uses_vertex_colour_rgb"))
			{
				s.vertex_rgb = vc->IsTrue();
			}
			try
			{
				table_[std::stoull(key.GetString(), nullptr, 16) & 0x0FFFFFFFFFFFFFFFull] = s;
			}
			catch (...)
			{
			}
		}
		if (table_.empty())
		{
			error = "no materials in " + file.string();
			return false;
		}
		return true;
	}

	const shading* shading_table::find_by_hash(const uint64_t hash) const
	{
		const auto it = table_.find(hash & 0x0FFFFFFFFFFFFFFFull);
		return it == table_.end() ? nullptr : &it->second;
	}

	const shading* shading_table::find_by_name(std::string_view name) const
	{
		if (name.rfind("xmaterial_", 0) == 0)
		{
			try
			{
				return find_by_hash(std::stoull(std::string(name.substr(10)), nullptr, 16));
			}
			catch (...)
			{
				return nullptr;
			}
		}
		if (const auto* found = find_by_hash(name_hash(name)))
		{
			return found;
		}
		return name.rfind("mc/", 0) == 0 ? nullptr : find_by_hash(name_hash("mc/" + std::string(name)));
	}
}
