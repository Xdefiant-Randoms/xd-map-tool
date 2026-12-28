#include "import/cw/spline_deform.hpp"

#include <cmath>
#include <format>
#include <fstream>
#include <iterator>
#include <string_view>

#include <rapidjson/document.h>

namespace map_tool::cw
{
	namespace
	{
		constexpr uint32_t k_instance_stride = 100, k_segment_stride = 192;

		constexpr double k_c90 = -4.371138828673793e-08;
		constexpr double k_s180 = 8.742277657347586e-08;
		constexpr double k_vertical = 0.009999999776482582;

		constexpr std::array<double, 9> k_axis[6] = {
		    {1, 0, 0, 0, 1, 0, 0, 0, 1},
		    {-1, k_s180, 0, -k_s180, -1, 0, 0, 0, 1},
		    {k_c90, -1, 0, 1, k_c90, 0, 0, 0, 1},
		    {k_c90, 1, 0, -1, k_c90, 0, 0, 0, 1},
		    {k_c90, 0, -1, 0, 1, 0, 1, 0, k_c90},
		    {k_c90, 0, 1, 0, 1, 0, -1, 0, k_c90},
		};

		vec3 mul(const vec3& v, const std::array<double, 9>& m)
		{
			return {v.x * m[0] + v.y * m[3] + v.z * m[6], v.x * m[1] + v.y * m[4] + v.z * m[7], v.x * m[2] + v.y * m[5] + v.z * m[8]};
		}

		vec3 unit(const vec3& v) { return v / length(v); }

		bool finite(const vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

		const rapidjson::Value* member(const rapidjson::Value& object, const char* name)
		{
			const auto it = object.FindMember(name);
			return it == object.MemberEnd() ? nullptr : &it->value;
		}

		bool number(const rapidjson::Value& object, const char* name, double& out)
		{
			const auto* v = member(object, name);
			if (!v || !v->IsNumber())
			{
				return false;
			}
			out = v->GetDouble();
			return true;
		}

		bool unsigned_number(const rapidjson::Value& object, const char* name, uint32_t& out)
		{
			const auto* v = member(object, name);
			if (!v || !v->IsUint())
			{
				return false;
			}
			out = v->GetUint();
			return true;
		}

		bool numbers(const rapidjson::Value& object, const char* name, double* out, const rapidjson::SizeType count)
		{
			const auto* v = member(object, name);
			if (!v || !v->IsArray() || v->Size() != count)
			{
				return false;
			}
			for (rapidjson::SizeType i = 0; i < count; ++i)
			{
				if (!(*v)[i].IsNumber())
				{
					return false;
				}
				out[i] = (*v)[i].GetDouble();
			}
			return true;
		}

		bool numbers(const rapidjson::Value& object, const char* name, vec3& out)
		{
			double v[3];
			if (!numbers(object, name, v, 3))
			{
				return false;
			}
			out = {v[0], v[1], v[2]};
			return true;
		}

		bool check_block(const rapidjson::Value& doc, const char* name, const uint32_t stride, uint32_t& count, std::string& error)
		{
			const auto* block = member(doc, name);
			uint32_t got = 0;
			const auto* stable = block && block->IsObject() ? member(*block, "readback_unchanged") : nullptr;
			if (!block || !block->IsObject() || !unsigned_number(*block, "count", count) || !unsigned_number(*block, "stride", got) || !stable || !stable->IsBool())
			{
				error = std::format("splined_models.json: missing or malformed \"{}\" block", name);
				return false;
			}
			if (got != stride)
			{
				error = std::format("splined_models.json: {} stride {} (expected {})", name, got, stride);
				return false;
			}
			if (!stable->GetBool())
			{
				error = std::format("splined_models.json: {} changed while the capture read them - capture again", name);
				return false;
			}
			return true;
		}
	}

	std::filesystem::path spline_deform::find(const std::filesystem::path& capture)
	{
		std::filesystem::path best;
		std::filesystem::file_time_type best_time{};
		std::error_code error;
		for (auto it = std::filesystem::recursive_directory_iterator(capture / "splines", error); !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error))
		{
			std::error_code item_error;
			if (it->path().filename() != "splined_models.json" || !it->is_regular_file(item_error))
			{
				continue;
			}
			const auto time = std::filesystem::last_write_time(it->path(), item_error);
			if (best.empty() || time > best_time)
			{
				best = it->path();
				best_time = time;
			}
		}
		return best;
	}

	bool spline_deform::load(const std::filesystem::path& file, std::string& error)
	{
		instances_.clear();
		segments_.clear();
		std::ifstream stream(file, std::ios::binary);
		if (!stream)
		{
			error = std::format("cannot open {}", file.string());
			return false;
		}
		const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
		rapidjson::Document doc;
		doc.Parse<rapidjson::kParseFullPrecisionFlag>(text.data(), text.size());
		if (doc.HasParseError() || !doc.IsObject())
		{
			error = std::format("{} is not valid JSON", file.string());
			return false;
		}
		const auto* status = member(doc, "status");
		if (!status || !status->IsString() || std::string_view(status->GetString()) != "captured_source_data")
		{
			error = std::format("{} is not a spline capture (status is not captured_source_data)", file.string());
			return false;
		}
		uint32_t instance_slots = 0, segment_slots = 0;
		if (!check_block(doc, "instances", k_instance_stride, instance_slots, error) || !check_block(doc, "segments", k_segment_stride, segment_slots, error))
		{
			return false;
		}
		const auto* segments = member(doc, "Segments");
		const auto* instances = member(doc, "Instances");
		if (!segments || !segments->IsArray() || !instances || !instances->IsArray())
		{
			error = "splined_models.json: missing Segments or Instances";
			return false;
		}
		if (segments->Size() != segment_slots)
		{
			error = std::format("splined_models.json: {} segments listed, the buffer holds {}", segments->Size(), segment_slots);
			return false;
		}

		segments_.resize(segment_slots);
		for (rapidjson::SizeType i = 0; i < segments->Size(); ++i)
		{
			const auto& v = (*segments)[i];
			auto& s = segments_[i];
			uint32_t slot = 0;
			double bezier[12], derivative[9];
			const bool ok = v.IsObject() && unsigned_number(v, "SegmentIndex", slot) && slot == i && number(v, "distFromStartNode", s.dist_from_start) &&
			    number(v, "length", s.length) && numbers(v, "bezierEval", bezier, 12) && numbers(v, "entBezierDerEval", derivative, 9) &&
			    numbers(v, "entToAlignedRowMajor", s.ent_to_aligned.data(), 9) && numbers(v, "modelToWldRowMajor", s.model_to_world.data(), 9) &&
			    numbers(v, "modelToWld_origin", s.model_to_world_origin) && numbers(v, "bankAngleBezierEval", s.bank.data(), 4);
			if (!ok)
			{
				error = std::format("splined_models.json: segment {} is malformed", i);
				return false;
			}
			for (size_t c = 0; c < 4; ++c)
			{
				s.bezier[c] = {bezier[c * 3], bezier[c * 3 + 1], bezier[c * 3 + 2]};
			}
			for (size_t c = 0; c < 3; ++c)
			{
				s.derivative[c] = {derivative[c * 3], derivative[c * 3 + 1], derivative[c * 3 + 2]};
			}
		}

		for (rapidjson::SizeType i = 0; i < instances->Size(); ++i)
		{
			const auto& v = (*instances)[i];
			instance in;
			uint32_t index = 0;
			const bool ok = v.IsObject() && unsigned_number(v, "SplineInstanceIndex", index) && number(v, "modelXExtent", in.model_x_extent) &&
			    number(v, "instanceLength", in.instance_length) && numbers(v, "modelSplineOrigin", in.model_spline_origin) &&
			    number(v, "distFromStartNode", in.dist_from_start) && number(v, "modelScale", in.model_scale) &&
			    number(v, "upDownOffset", in.up_down_offset) && number(v, "leftRightOffset", in.left_right_offset) &&
			    unsigned_number(v, "segmentBegin", in.segment_begin) && unsigned_number(v, "segmentEnd", in.segment_end) &&
			    unsigned_number(v, "spliningAxisType", in.axis_type) && number(v, "prefabScale", in.prefab_scale) &&
			    numbers(v, "prefabOrigin", in.prefab_origin) && numbers(v, "prefabAxisRowMajor", in.prefab_axis.data(), 9);
			if (!ok)
			{
				error = std::format("splined_models.json: instance entry {} is malformed", i);
				return false;
			}
			if (index >= instance_slots || in.segment_begin >= in.segment_end || in.segment_end > segments_.size())
			{
				error = std::format("splined_models.json: instance {} has segments {}..{} of {} (or an index past the buffer)", index, in.segment_begin,
				    in.segment_end, segments_.size());
				return false;
			}
			if (!instances_.emplace(index, in).second)
			{
				error = std::format("splined_models.json: instance {} listed twice", index);
				return false;
			}
		}
		if (instances_.empty())
		{
			error = std::format("no spline instances in {}", file.string());
			return false;
		}
		return true;
	}

	bool spline_deform::has(const uint32_t index) const { return instances_.contains(index); }

	void spline_deform::place(const vec3& p, const instance& in, placement& out) const
	{
		const vec3 q = in.prefab_origin + mul(p, in.prefab_axis) * in.prefab_scale;
		const vec3 r = mul(q, k_axis[in.axis_type < 6 ? in.axis_type : 0]);

		const double along = r.x * in.model_scale - in.model_spline_origin.x;
		const double lateral = in.left_right_offset + r.y * in.model_scale - in.model_spline_origin.y;
		const double up = in.up_down_offset + r.z * in.model_scale - in.model_spline_origin.z;
		const double d = along / in.model_x_extent * in.instance_length + in.dist_from_start;

		uint32_t k = in.segment_end - 1;
		for (uint32_t j = in.segment_begin + 1; j < in.segment_end; ++j)
		{
			if (segments_[j].dist_from_start > d)
			{
				k = j - 1;
				break;
			}
		}
		const segment& s = segments_[k];

		const double t_raw = (d - s.dist_from_start) / s.length;
		const double t = std::fmin(t_raw, 1.0);

		const vec3 f = unit(s.derivative[2] + s.derivative[1] * t + s.derivative[0] * (t * t));
		const vec3 side = std::hypot(f.x, f.y) <= k_vertical ? vec3{f.z, 0.0, -f.x} : vec3{-f.y, f.x, 0.0};
		const vec3 sv = unit(side);
		const vec3 uv = cross(f, sv);
		const vec3 forward = mul(f, s.ent_to_aligned);
		const vec3 left = mul(sv, s.ent_to_aligned);
		const vec3 upward = mul(uv, s.ent_to_aligned);

		const double theta = ((s.bank[3] * t + s.bank[2]) * t + s.bank[1]) * t + s.bank[0];
		const double c = std::cos(theta), sn = std::sin(theta);
		out.seg = &s;
		out.forward = forward;
		out.left = left * c - upward * sn;
		out.up = left * sn + upward * c;

		const auto& b = s.bezier;
		const vec3 point = t_raw <= 1.0 ? ((b[3] * t_raw + b[2]) * t_raw + b[1]) * t_raw + b[0]
		                                : b[0] + b[1] + b[2] + b[3] + forward * ((t_raw - 1.0) * s.length);

		out.aligned = point + out.left * lateral + out.up * up;
	}

	bool spline_deform::deform(const vec3& p, const uint32_t index, vec3& out) const
	{
		const auto it = instances_.find(index);
		placement pl;
		if (it == instances_.end())
		{
			return false;
		}
		place(p, it->second, pl);
		out = mul(pl.aligned, pl.seg->model_to_world) + pl.seg->model_to_world_origin;
		return finite(out);
	}

	bool spline_deform::normal(const vec3& p, const vec3& n, const uint32_t index, vec3& out) const
	{
		const auto it = instances_.find(index);
		placement pl;
		if (it == instances_.end())
		{
			return false;
		}
		place(p, it->second, pl);
		const instance& in = it->second;
		const vec3 n1 = mul(mul(n, in.prefab_axis), k_axis[in.axis_type < 6 ? in.axis_type : 0]);
		const vec3 n2 = pl.forward * n1.x + pl.left * n1.y + pl.up * n1.z;
		const vec3 n3 = mul(n2, pl.seg->model_to_world);
		const double len = length(n3);
		if (!std::isfinite(len) || len <= 0.0)
		{
			return false;
		}
		out = n3 / len;
		return finite(out);
	}
}
