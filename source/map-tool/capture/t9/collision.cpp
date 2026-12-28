#include "capture/t9/collision.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstring>
#include <format>
#include <fstream>
#include <set>
#include <map>
#include <thread>
#include <unordered_map>

#include <rapidjson/document.h>

#include "capture/t9/map_data.hpp"

namespace map_tool::capture::t9
{
	namespace
	{
		constexpr size_t k_block_header = 0x100, k_container = 0x108, k_container_size = 40;
		constexpr size_t c_bone_bytes = 0x20, c_shape_count = 0x22, c_item_count = 0x24;
		constexpr size_t k_shape_size = 80;
		constexpr size_t s_bvh_bytes = 0x20, s_bone = 0x24, s_batches = 0x26, s_n8 = 0x28, s_n16 = 0x2A, s_mins = 0x2C, s_maxs = 0x38, s_contents = 0x44;
		constexpr size_t k_item_size = 24, k_brush_size = 184, k_part_size = 28, k_table_b_size = 32;
		constexpr size_t br_planes = 0x18, br_verts = 0x1C, br_parts = 0x20, br_n40 = 0x28, br_n44 = 0x2C, br_n48 = 0x30, br_n56 = 0x38, br_n96 = 0x60,
		                 br_n160 = 0xA0;
		constexpr size_t tb_rows = 0x18, pr_mask = 0x18;
		constexpr float k_min_extent = 8191.0f, k_code_range = 65535.0f;
		constexpr double k_plane_tolerance = 0.02;
		constexpr uint32_t k_xmodel_size = 0xE8;
		constexpr size_t x_collision = 0x10, k_xcollision_size = 0x60, xc_streamkey = 0x10, xc_gate = 0x20, k_streamkey_size = 0x38, sk_block = 0x20;
		constexpr uint64_t k_max_block = 64ull << 20;

		size_t align(const size_t value, const size_t alignment) { return (value + alignment - 1) & ~(alignment - 1); }

		class block_view
		{
		public:
			explicit block_view(std::span<const uint8_t> bytes) : bytes_(bytes) {}

			size_t size() const { return bytes_.size(); }
			bool fits(const size_t offset, const size_t size) const { return offset <= bytes_.size() && size <= bytes_.size() - offset; }

			template <typename T>
			T get(const size_t offset) const
			{
				T v{};
				if (fits(offset, sizeof(T)))
				{
					std::memcpy(&v, bytes_.data() + offset, sizeof(T));
				}
				return v;
			}

		private:
			std::span<const uint8_t> bytes_;
		};

		uint8_t shape_flags(const uint32_t contents) { return contents == 1 || contents == 16 ? 3 : 0; }

		uint8_t hull_flags(const uint32_t mask)
		{
			const uint32_t m = mask & 0xFFFFFF;
			if (m & 1)
			{
				return 3;
			}
			return static_cast<uint8_t>((m & 0x80 ? 1 : 0) | (m & 0x10000 ? 2 : 0));
		}

		struct shape_layout
		{
			size_t header = 0, o8 = 0, o16 = 0, batches = 0;
			uint32_t n8 = 0, n16 = 0, batch_count = 0;
		};

		bool decode_shape(const block_view& b, const shape_layout& s, collision_mesh& out, std::string& error)
		{
			float mins[3], scale[3];
			for (int k = 0; k < 3; ++k)
			{
				mins[k] = b.get<float>(s.header + s_mins + 4 * k);
				const float maxs = b.get<float>(s.header + s_maxs + 4 * k);
				scale[k] = std::max(maxs - mins[k], k_min_extent) / k_code_range;
			}
			const uint8_t flags = shape_flags(b.get<uint32_t>(s.header + s_contents));
			for (uint32_t i = 0; i < s.batch_count; ++i)
			{
				const uint32_t word = b.get<uint32_t>(s.batches + 4 * size_t(i));
				const bool is8 = (word >> 31) != 0, strip = ((word >> 30) & 1) != 0;
				const size_t n = ((word >> 26) & 15) + 1, first = size_t(word & 0x3FFF) * 3;
				const size_t vertices = strip ? n + 2 : 3 * n;
				if (first + 3 * vertices > 3 * size_t(is8 ? s.n8 : s.n16))
				{
					error = "batch runs past its coordinate block";
					return false;
				}
				const uint32_t high[3] = {is8 ? (word >> 14) & 15 : 0, is8 ? (word >> 18) & 15 : 0, is8 ? (word >> 22) & 15 : 0};
				const auto coordinate = [&](const size_t e, const int k) {
					const uint32_t code = is8 ? b.get<uint8_t>(s.o8 + e) : b.get<uint16_t>(s.o16 + 2 * e);
					const float step = static_cast<float>(code + high[k] * 256) * scale[k];
					return mins[k] + step;
				};
				for (size_t t = 0; t < n; ++t)
				{
					for (int corner = 0; corner < 3; ++corner)
					{
						for (int k = 0; k < 3; ++k)
						{
							size_t e;
							if (strip)
							{
								const size_t v = corner == 2 ? t + 2 : (corner == 0) == ((t & 1) == 0) ? t : t + 1;
								e = first + size_t(k) * vertices + v;
							}
							else
							{
								e = first + size_t(3 * corner + k) * n + t;
							}
							out.triangles.push_back(coordinate(e, k));
						}
					}
					out.flags.push_back(flags);
				}
			}
			return true;
		}

		struct brush_layout
		{
			size_t header = 0, planes = 0, vertices = 0, p68 = 0, p70 = 0, parts = 0;
			uint32_t plane_count = 0, vertex_count = 0, part_count = 0;
		};

		size_t lay_brush(const block_view& b, brush_layout& br, size_t off)
		{
			br.plane_count = b.get<uint32_t>(br.header + br_planes);
			br.vertex_count = b.get<uint32_t>(br.header + br_verts);
			br.part_count = b.get<uint32_t>(br.header + br_parts);
			const size_t n24 = br.plane_count, n28 = br.vertex_count, n32 = br.part_count;
			const size_t n40 = b.get<uint32_t>(br.header + br_n40), n44 = b.get<uint32_t>(br.header + br_n44), n48 = b.get<uint32_t>(br.header + br_n48),
			             n56 = b.get<uint32_t>(br.header + br_n56), n96 = b.get<uint32_t>(br.header + br_n96), n160 = b.get<uint32_t>(br.header + br_n160);
			if (n24)
			{
				off = align(off, 4);
				br.planes = off;
				off += 16 * n24;
			}
			if (n28)
			{
				off = align(off, 4);
				br.vertices = off;
				off += 12 * n28;
			}
			if (n32)
			{
				off = align(off, 4);
				br.p68 = off;
				off += 4 * n32;
				br.p70 = off;
				off += 8 * n32;
			}
			if (const size_t words = (n24 + 6 * n32 + 5) / 6)
			{
				off = align(off, 8) + 8 * words;
			}
			if (n32)
			{
				off = align(off, 4);
				br.parts = off;
				off += k_part_size * n32;
			}
			off += n96;
			if (n40)
			{
				off = align(off, 4) + 12 * n40;
			}
			off += n44;
			if (n48)
			{
				off = align(off, 8) + 32 * n48;
			}
			off += n160;
			if (n56)
			{
				off = align(off, 4) + 44 * n56;
			}
			return off;
		}

		struct vec3d
		{
			double x = 0, y = 0, z = 0;
			vec3d operator-(const vec3d& o) const { return {x - o.x, y - o.y, z - o.z}; }
			double dot(const vec3d& o) const { return x * o.x + y * o.y + z * o.z; }
			vec3d cross(const vec3d& o) const { return {y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x}; }
		};

		void part_triangles(const std::vector<vec3d>& vertices, const std::vector<std::pair<vec3d, double>>& planes, const uint8_t flags, collision_mesh& out)
		{
			std::vector<vec3d> polygon;
			std::vector<std::pair<double, size_t>> order;
			for (const auto& [normal, distance] : planes)
			{
				polygon.clear();
				for (const auto& v : vertices)
				{
					if (std::fabs(v.dot(normal) - distance) < k_plane_tolerance)
					{
						polygon.push_back(v);
					}
				}
				if (polygon.size() < 3)
				{
					continue;
				}
				vec3d centre;
				for (const auto& v : polygon)
				{
					centre = {centre.x + v.x, centre.y + v.y, centre.z + v.z};
				}
				const double inv = 1.0 / static_cast<double>(polygon.size());
				centre = {centre.x * inv, centre.y * inv, centre.z * inv};
				vec3d u = polygon[0] - centre;
				if (std::sqrt(u.dot(u)) < 1e-9)
				{
					u = polygon[1] - centre;
				}
				const double length = std::sqrt(u.dot(u));
				u = {u.x / length, u.y / length, u.z / length};
				const vec3d w = normal.cross(u);
				order.clear();
				for (size_t i = 0; i < polygon.size(); ++i)
				{
					const vec3d d = polygon[i] - centre;
					order.emplace_back(std::atan2(d.dot(w), d.dot(u)), i);
				}
				std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& c) { return a.first < c.first; });
				for (size_t t = 1; t + 1 < order.size(); ++t)
				{
					for (const size_t i : {order[0].second, order[t].second, order[t + 1].second})
					{
						out.triangles.insert(out.triangles.end(), {float(polygon[i].x), float(polygon[i].y), float(polygon[i].z)});
					}
					out.flags.push_back(flags);
				}
			}
		}

		bool decode_brush(const block_view& b, const brush_layout& br, collision_mesh& out, std::string& error)
		{
			const size_t parts = br.part_count;
			if (!parts)
			{
				return true;
			}
			std::vector<uint32_t> p68(parts), p70(parts);
			std::vector<size_t> by_vertex(parts);
			for (size_t k = 0; k < parts; ++k)
			{
				p68[k] = b.get<uint32_t>(br.p68 + 4 * k);
				p70[k] = b.get<uint32_t>(br.p70 + 4 * k);
				by_vertex[k] = k;
			}
			std::stable_sort(by_vertex.begin(), by_vertex.end(), [&](const size_t a, const size_t c) { return (p70[a] & 0xFFFFFF) < (p70[c] & 0xFFFFFF); });
			std::vector<uint32_t> plane_end(parts);
			for (size_t r = 0; r < parts; ++r)
			{
				plane_end[by_vertex[r]] = r + 1 < parts ? p68[by_vertex[r + 1]] : br.plane_count;
			}
			std::vector<vec3d> vertices;
			std::vector<std::pair<vec3d, double>> planes;
			for (size_t k = 0; k < parts; ++k)
			{
				const size_t first = p70[k] & 0xFFFFFF, count = p70[k] >> 24;
				if (first + count > br.vertex_count || p68[k] > plane_end[k] || plane_end[k] > br.plane_count)
				{
					error = std::format("hull part {} ranges outside its brush", k);
					return false;
				}
				vertices.clear();
				for (size_t v = first; v < first + count; ++v)
				{
					const size_t o = br.vertices + 12 * v;
					vertices.push_back({b.get<float>(o), b.get<float>(o + 4), b.get<float>(o + 8)});
				}
				const size_t record = br.parts + k_part_size * k;
				planes.clear();
				for (int axis = 0; axis < 3; ++axis)
				{
					const vec3d normal{axis == 0 ? 1.0 : 0.0, axis == 1 ? 1.0 : 0.0, axis == 2 ? 1.0 : 0.0};
					planes.emplace_back(vec3d{-normal.x, -normal.y, -normal.z}, -double(b.get<float>(record + 4 * axis)));
					planes.emplace_back(normal, double(b.get<float>(record + 12 + 4 * axis)));
				}
				for (size_t p = p68[k]; p < plane_end[k]; ++p)
				{
					const size_t o = br.planes + 16 * p;
					planes.emplace_back(vec3d{b.get<float>(o), b.get<float>(o + 4), b.get<float>(o + 8)}, double(b.get<float>(o + 12)));
				}
				part_triangles(vertices, planes, hull_flags(b.get<uint32_t>(record + pr_mask)), out);
				++out.hull_parts;
			}
			return true;
		}

		bool load_json(const std::filesystem::path& file, rapidjson::Document& doc)
		{
			std::ifstream stream(file, std::ios::binary);
			if (!stream)
			{
				return false;
			}
			std::string text{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
			doc.Parse(text.c_str());
			return !doc.HasParseError();
		}

		uint64_t parse_hex(const char* text)
		{
			try
			{
				return std::stoull(text, nullptr, 16);
			}
			catch (...)
			{
				return 0;
			}
		}

		template <typename Work>
		void parallel(size_t count, Work&& work)
		{
			const size_t threads = std::clamp<size_t>(std::thread::hardware_concurrency() / 2, 1, 8);
			std::atomic<size_t> next{0};
			std::vector<std::thread> pool;
			for (size_t t = 0; t < threads; ++t)
			{
				pool.emplace_back([&] {
					for (size_t i; (i = next++) < count;)
					{
						work(i);
					}
				});
			}
			for (auto& t : pool)
			{
				t.join();
			}
		}

		std::string lower(std::string text)
		{
			for (char& c : text)
			{
				c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			}
			return text;
		}

		enum class read_result
		{
			block,
			no_collision,
			gated,
			failed,
		};

		read_result read_block(game_process& game, const uint64_t xcollision, std::vector<uint8_t>& block, std::string& error)
		{
			if (!xcollision)
			{
				return read_result::no_collision;
			}
			const auto record = is_pointer(xcollision) ? game.read_bytes(xcollision, k_xcollision_size) : std::vector<uint8_t>{};
			if (record.empty())
			{
				error = "xcollision record unreadable";
				return read_result::failed;
			}
			if (!at<uint32_t>(record, xc_gate))
			{
				return read_result::gated;
			}
			const uint64_t streamkey = at<uint64_t>(record, xc_streamkey);
			const auto key = is_pointer(streamkey) ? game.read_bytes(streamkey, k_streamkey_size) : std::vector<uint8_t>{};
			const uint64_t address = at<uint64_t>(key, sk_block);
			if (!is_pointer(address) || address % 256)
			{
				error = "collision payload not streamed in";
				return read_result::failed;
			}
			const uint64_t length = game.u64(address).value_or(0);
			if (!length || length + k_block_header > k_max_block)
			{
				error = std::format("collision payload length {:#x} out of range", length);
				return read_result::failed;
			}
			block = game.read_bytes(address, size_t(length + k_block_header));
			if (block.empty())
			{
				error = "collision payload unreadable";
				return read_result::failed;
			}
			return read_result::block;
		}

		bool write_bytes(const std::filesystem::path& file, const std::vector<uint8_t>& bytes)
		{
			const auto temp = std::filesystem::path(file).concat(".part");
			{
				std::ofstream stream(temp, std::ios::binary);
				stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
				if (!stream)
				{
					return false;
				}
			}
			std::error_code error;
			std::filesystem::rename(temp, file, error);
			return !error;
		}

		bool save_collision_world(game_process& game, const std::filesystem::path& folder, std::string& error)
		{
			std::vector<uint8_t> clip;
			uint64_t clip_address = 0;
			if (!first_asset(game, clip_map, 0x1D8, clip, clip_address, error)) return false;
			const uint16_t count = at<uint16_t>(clip, 0x1CE);
			if (count > 4096) { error = "collision world count out of range"; return false; }
			const auto handles = game.read_bytes(at<uint64_t>(clip, 0x10), size_t(count) * 4);
			if (handles.size() != size_t(count) * 4) { error = "collision world handles unreadable"; return false; }
			std::error_code io_error;
			std::filesystem::create_directories(folder, io_error);
			if (io_error || !write_bytes(folder / "clip_map.bin", clip) || !write_bytes(folder / "handles.bin", handles)) return false;
			std::set<uint64_t> captured;
			for (size_t i = 0; i < count; ++i)
			{
				const uint32_t handle = at<uint32_t>(handles, i * 4);
				if (handle > 1048576) { error = "collision world handle out of range"; return false; }
				const auto address = game.u64(game.base() + 0x18FC7258 + 8ull * (10ull * handle + 9)).value_or(0);
				const auto world = game.read_bytes(address, 64);
				if (world.size() != 64) { error = "collision world unreadable"; return false; }
				const uint32_t n = at<uint32_t>(world, 0x30);
				if (n > 2000000) { error = "collision instance count out of range"; return false; }
				const auto instances = game.read_bytes(at<uint64_t>(world, 0x28), size_t(n) * 80);
				if (instances.size() != size_t(n) * 80) { error = "collision instances unreadable"; return false; }
				if (instances != game.read_bytes(at<uint64_t>(world, 0x28), size_t(n) * 80) || world != game.read_bytes(address, 64))
				{ error = "collision world changed while reading; retry capture"; return false; }
				const auto stem = std::format("world_{}", handle);
				if (!write_bytes(folder / (stem + ".bin"), world) || !write_bytes(folder / (stem + "_instances.bin"), instances)) return false;
				for (size_t j = 0; j < n; ++j)
				{
					const auto xc = at<uint64_t>(instances, j * 80);
					if (!xc || !captured.insert(xc).second) continue;
					const auto record = game.read_bytes(xc, k_xcollision_size);
					std::vector<uint8_t> payload;
					const auto result = read_block(game, xc, payload, error);
					const auto key = std::format("shape_{:016x}", xc);
					if (record.size() != k_xcollision_size || result == read_result::failed ||
					    !write_bytes(folder / (key + ".bin"), record) ||
					    (!payload.empty() && !write_bytes(folder / (key + "_payload.bin"), payload))) return false;
				}
			}
			return true;
		}

		template <typename T>
		void put(std::vector<uint8_t>& out, const T& value)
		{
			const auto* bytes = reinterpret_cast<const uint8_t*>(&value);
			out.insert(out.end(), bytes, bytes + sizeof(T));
		}
	}

	bool decode_collision(const std::span<const uint8_t> bytes, collision_mesh& out, std::string& error)
	{
		out = {};
		if (bytes.size() < k_container + k_container_size)
		{
			error = "collision payload too short";
			return false;
		}
		uint64_t length = 0;
		std::memcpy(&length, bytes.data(), 8);
		if (length > bytes.size() - k_block_header)
		{
			error = std::format("payload length {:#x} exceeds the {:#x}-byte block", length, bytes.size());
			return false;
		}
		const block_view b(bytes.first(size_t(length) + k_block_header));
		const size_t bone_bytes = b.get<uint16_t>(k_container + c_bone_bytes), shape_count = b.get<uint16_t>(k_container + c_shape_count),
		             item_count = b.get<uint8_t>(k_container + c_item_count);
		size_t off = k_container + k_container_size + bone_bytes;

		if (shape_count)
		{
			off = align(off, 8);
			const size_t headers = off;
			off += k_shape_size * shape_count;
			if (!b.fits(headers, k_shape_size * shape_count))
			{
				error = "shape headers outside the block";
				return false;
			}
			for (size_t i = 0; i < shape_count; ++i)
			{
				shape_layout s;
				s.header = headers + k_shape_size * i;
				s.batch_count = b.get<uint16_t>(s.header + s_batches);
				s.n8 = b.get<uint16_t>(s.header + s_n8);
				s.n16 = b.get<uint16_t>(s.header + s_n16);
				if (s.n8)
				{
					s.o8 = off;
					off += 3 * size_t(s.n8);
				}
				if (s.n16)
				{
					s.o16 = off = align(off, 2);
					off += 6 * size_t(s.n16);
				}
				if (s.batch_count)
				{
					s.batches = off = align(off, 4);
					off += 4 * size_t(s.batch_count);
				}
				off += b.get<uint32_t>(s.header + s_bvh_bytes);
				if (off > b.size())
				{
					error = std::format("shape {} runs past the block", i);
					return false;
				}
				if (b.get<uint16_t>(s.header + s_bone))
				{
					out.multi_bone = true;
				}
				if (!decode_shape(b, s, out, error))
				{
					error = std::format("shape {}: {}", i, error);
					return false;
				}
			}
			out.shapes = shape_count;
			out.shape_triangles = out.flags.size();
		}

		if (item_count)
		{
			off = align(off, 8);
			const size_t items = off;
			off += k_item_size * item_count;
			for (size_t k = 0; k < item_count; ++k)
			{
				const uint64_t brush = b.get<uint64_t>(items + k_item_size * k), table = b.get<uint64_t>(items + k_item_size * k + 8);
				if (!brush && table)
				{
					error = "hull table without a brush";
					return false;
				}
				if (!brush)
				{
					continue;
				}
				brush_layout br;
				br.header = off = align(off, 8);
				off = lay_brush(b, br, off + k_brush_size);
				if (table)
				{
					const size_t header = off = align(off, 8);
					off += k_table_b_size;
					if (const uint32_t rows = b.get<uint32_t>(header + tb_rows))
					{
						off = align(off, 4) + 8 * size_t(rows);
					}
				}
				if (off > b.size())
				{
					error = std::format("hull item {} runs past the block", k);
					return false;
				}
				if (!decode_brush(b, br, out, error))
				{
					return false;
				}
			}
		}
		if (off > b.size())
		{
			error = "layout runs past the block";
			return false;
		}
		out.layout_end = off;
		return true;
	}

	bool capture_collision(context& ctx, const asset_names& names, std::string& detail)
	{
		auto& game = *ctx.process;
		const auto run = latest_run(ctx.out_dir);
		if (run.empty())
		{
			detail = "no placements yet - run the placements step first";
			return false;
		}
		std::map<uint64_t, std::string> wanted;
		for (const char* file : {"static.json", "spline.json", "non_static.json", "dynamic.json", "vehicles.json"})
		{
			rapidjson::Document doc;
			if (!load_json(run / "models" / file, doc) || !doc.IsArray())
			{
				continue;
			}
			for (const auto& row : doc.GetArray())
			{
				if (row.IsObject() && row.HasMember("Name") && row["Name"].IsString() && row.HasMember("ModelHash") && row["ModelHash"].IsString())
				{
					wanted.emplace(parse_hex(row["ModelHash"].GetString()) & k_hash60, row["Name"].GetString());
				}
			}
		}
		if (wanted.empty())
		{
			detail = "the placements name no models";
			return false;
		}
		pool models;
		if (!read_pool(game, xmodel, k_xmodel_size, models, detail))
		{
			return false;
		}
		const auto slots = game.read_bytes(models.base, size_t(models.capacity) * models.item_size);
		std::unordered_map<uint64_t, uint64_t> xcollision_of;
		for (const uint64_t slot : models.live)
		{
			const size_t o = size_t(slot - models.base);
			if (const uint64_t hash = at<uint64_t>(slots, o) & k_hash60)
			{
				xcollision_of.emplace(hash, at<uint64_t>(slots, o + x_collision));
			}
		}
		struct job
		{
			std::string name;
			uint64_t xcollision = 0;
			read_result result = read_result::failed;
			collision_mesh mesh;
			uint64_t model_hash = 0;
		};
		std::vector<job> jobs;
		size_t missing = 0;
		for (const auto& entry : wanted)
		{
			const auto it = xcollision_of.find(entry.first);
			if (it == xcollision_of.end())
			{
				++missing;
				continue;
			}
			jobs.push_back({lower(names.model(entry.first)), it->second, read_result::failed, {}, entry.first});
		}
		ctx.log(std::format("collision: {} models named, {} loaded, {} not loaded", wanted.size(), jobs.size(), missing));
		std::atomic<size_t> failed{0};
		parallel(jobs.size(), [&](size_t i) {
			if (ctx.cancel && *ctx.cancel)
			{
				return;
			}
			auto& j = jobs[i];
			std::vector<uint8_t> block;
			std::string error;
			j.result = read_block(game, j.xcollision, block, error);
			const auto raw = ctx.out_dir / "collision" / "native" / std::format("{:016x}", j.model_hash);
			std::error_code io_error;
			std::filesystem::create_directories(raw, io_error);
			const auto record = j.xcollision ? game.read_bytes(j.xcollision, k_xcollision_size) : std::vector<uint8_t>{};
			if (io_error || (j.xcollision && (record.size() != k_xcollision_size || !write_bytes(raw / "xcollision.bin", record))) ||
			    (!block.empty() && !write_bytes(raw / "payload.bin", block)))
			{
				error = "cannot preserve native collision";
				j.result = read_result::failed;
			}
			if (j.result == read_result::block && !decode_collision(block, j.mesh, error))
			{
				j.result = read_result::failed;
			}
			if (j.result == read_result::failed && ++failed <= 40)
			{
				ctx.log(std::format("collision {}: {}", j.name, error));
			}
		});
		if (ctx.cancel && *ctx.cancel)
		{
			detail = "cancelled";
			return false;
		}
		std::map<std::string, const collision_mesh*> entries;
		size_t none = 0, gated = 0, multi_bone = 0, triangles = 0;
		for (const auto& j : jobs)
		{
			if (j.result == read_result::no_collision)
			{
				++none;
			}
			else if (j.result == read_result::gated)
			{
				++gated;
			}
			else if (j.result == read_result::block && entries.emplace(j.name, &j.mesh).second)
			{
				triangles += j.mesh.flags.size();
				multi_bone += j.mesh.multi_bone ? 1 : 0;
			}
		}
		if (multi_bone)
		{
			ctx.log(std::format("collision: {} multi-bone models (already model space at the bind pose)", multi_bone));
		}
		if (gated)
		{
			ctx.log(std::format("collision: {} models skipped by the engine's trace gate", gated));
		}
		std::vector<uint8_t> file = {'C', 'W', 'C', 'M'};
		put(file, uint32_t(1));
		put(file, static_cast<uint32_t>(entries.size()));
		for (const auto& [name, mesh] : entries)
		{
			put(file, static_cast<uint16_t>(std::min<size_t>(name.size(), 0xFFFF)));
			file.insert(file.end(), name.begin(), name.begin() + std::min<size_t>(name.size(), 0xFFFF));
			put(file, static_cast<uint32_t>(mesh->flags.size()));
			const auto* floats = reinterpret_cast<const uint8_t*>(mesh->triangles.data());
			file.insert(file.end(), floats, floats + mesh->triangles.size() * sizeof(float));
			file.insert(file.end(), mesh->flags.begin(), mesh->flags.end());
		}
		std::error_code ignored;
		std::filesystem::create_directories(ctx.out_dir / "collision", ignored);
		if (!write_bytes(ctx.out_dir / "collision" / "models.bin", file))
		{
			detail = "cannot write collision/models.bin";
			return false;
		}
		std::string world_error;
		const bool world_ok = save_collision_world(game, ctx.out_dir / "collision" / "native_world", world_error);
		if (!world_ok) ctx.log("native collision world incomplete: " + world_error);
		detail = std::format("{} models with collision, {} triangles ({} multi-bone); {} without, {} gated, {} not loaded, {} failed", entries.size(),
		    triangles, multi_bone, none, gated, missing, failed.load());
		return !entries.empty() && missing == 0 && failed == 0 && world_ok;
	}
}
