#include "capture/t9/models.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <format>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>
#include <unordered_map>

#include <rapidjson/document.h>

#include "capture/t9/images.hpp"
#include "capture/t9/map_data.hpp"

#ifdef GetObject
#undef GetObject
#endif

namespace map_tool::capture::t9
{
	namespace
	{
		constexpr uint32_t k_xmodel_size = 0xE8;
		constexpr size_t x_meshes = 0x20, x_lod_materials = 0x60, x_lod_count = 0x70, k_max_lods = 8;
		constexpr size_t m_surfaces = 0x08, m_buffer = 0x10, m_key = 0x20, m_surface_count = 0x3C, k_mesh_size = 64;
		constexpr size_t b_flags = 0x00, b_vertices = 0x04, b_indices = 0x0C, b_inline = 0x20, b_size = 0x28, b_positions = 0x2C, b_nonpos = 0x30, b_index = 0x34;
		constexpr size_t k_buffer_size = 464, k_surface_size = 48, k_lod_record = 32;
		constexpr size_t k_material_size = 0x158, mt_techset = 0x28, mt_images = 0x30, mt_image_count = 0x148, k_material_image = 24;
		constexpr uint32_t k_streamed = 0x1;

		constexpr std::array<std::pair<uint32_t, const char*>, 29> k_semantics{{
			{0x0A301628, "alphaMap"}, {0x07176BF2, "aoMap"}, {0xA0AB1041, "colorMap"}, {0x80951342, "colorMapDetail2"}, {0x9A97E4B1, "customizeMask"},
			{0x3832C5B0, "detailColorMap"}, {0x5830E035, "detailColorMapSoftlightBase"}, {0xEB529B4D, "detailMap"}, {0x55A604DC, "detailMap1"},
			{0x55A604DF, "detailMap2"}, {0x3EDCE059, "detailMaskMap"}, {0x95DF2A73, "detailNormal1"}, {0x95DF2A70, "detailNormal2"},
			{0x95DF2A71, "detailNormal3"}, {0x95DF2A76, "detailNormal4"}, {0xD4A24996, "detailNormalMask"}, {0xFBFD3A43, "heightMap"},
			{0x04429A80, "mixMap"}, {0x59D30D0F, "normalMap"}, {0xE9817F0D, "glossMap"}, {0x5031EE8E, "perceptualRoughnessMapDetail2"},
			{0x34D849D5, "revealMap"}, {0xC835D699, "skirtBreakUpMask"}, {0xEC443804, "specColorMap"}, {0x4ED66430, "specularMapDetail2"},
			{0x2335512A, "thicknessMap"}, {0xBA68F89F, "thinFilmThicknessMap"}, {0x199A03D3, "tintMask"}, {0x6FB66F22, "velveteenMask"},
		}};
		constexpr uint32_t k_colour_map = 0xA0AB1041, k_normal_map = 0x59D30D0F;

		std::string semantic_name(uint32_t semantic)
		{
			for (const auto& [id, name] : k_semantics)
			{
				if (id == semantic)
				{
					return name;
				}
			}
			return std::format("semantic_{:08x}", semantic);
		}

		std::string file_safe(std::string name)
		{
			if (const auto slash = name.find_last_of("/\\"); slash != std::string::npos)
			{
				name = name.substr(slash + 1);
			}
			for (char& c : name)
			{
				if (c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
				{
					c = '_';
				}
			}
			return name;
		}

		float half_to_float(uint16_t h)
		{
			const uint32_t sign = uint32_t(h & 0x8000) << 16, exponent = (h >> 10) & 0x1F, mantissa = h & 0x3FF;
			uint32_t bits;
			if (exponent == 0)
			{
				if (mantissa == 0)
				{
					bits = sign;
				}
				else
				{
					int e = -1;
					uint32_t m = mantissa;
					do
					{
						++e;
						m <<= 1;
					} while (!(m & 0x400));
					bits = sign | uint32_t(127 - 15 - e) << 23 | (m & 0x3FF) << 13;
				}
			}
			else if (exponent == 31)
			{
				bits = sign | 0x7F800000 | mantissa << 13;
			}
			else
			{
				bits = sign | (exponent + 127 - 15) << 23 | mantissa << 13;
			}
			float f;
			std::memcpy(&f, &bits, 4);
			return f;
		}

		void unpack_normal(uint32_t v, float* out)
		{
			for (int i = 0; i < 3; ++i)
			{
				out[i] = (float(int((v >> (10 * i)) & 0x3FF)) - 512.0f) / 511.0f;
			}
		}

		struct cast_node
		{
			char id[4];
			uint64_t hash = 0;
			std::vector<uint8_t> props;
			uint32_t prop_count = 0;
			std::vector<cast_node> children;

			cast_node(const char* name, uint64_t h = 0) : hash(h) { std::memcpy(id, name, 4); }

			void prop(const char type[2], std::string_view name, const void* data, uint32_t count, size_t element)
			{
				const size_t base = props.size();
				props.resize(base + 8 + name.size());
				props[base] = static_cast<uint8_t>(type[0]);
				props[base + 1] = static_cast<uint8_t>(type[1]);
				const uint16_t name_size = static_cast<uint16_t>(name.size());
				std::memcpy(&props[base + 2], &name_size, 2);
				std::memcpy(&props[base + 4], &count, 4);
				std::memcpy(&props[base + 8], name.data(), name.size());
				const auto* bytes = static_cast<const uint8_t*>(data);
				props.insert(props.end(), bytes, bytes + size_t(count) * element);
				++prop_count;
			}
			void string(std::string_view name, const std::string& value)
			{
				const char type[2] = {'s', 0};
				const size_t base = props.size();
				prop(type, name, nullptr, 1, 0);
				props.insert(props.end(), value.begin(), value.end());
				props.push_back(0);
				(void)base;
			}
			void u64(std::string_view name, uint64_t v)
			{
				const char type[2] = {'l', 0};
				prop(type, name, &v, 1, 8);
			}

			size_t size() const
			{
				size_t n = 24 + props.size();
				for (const auto& c : children)
				{
					n += c.size();
				}
				return n;
			}
			void write(std::vector<uint8_t>& out) const
			{
				const size_t base = out.size();
				out.resize(base + 24);
				std::memcpy(&out[base], id, 4);
				const uint32_t node_size = static_cast<uint32_t>(size()), child_count = static_cast<uint32_t>(children.size());
				std::memcpy(&out[base + 4], &node_size, 4);
				std::memcpy(&out[base + 8], &hash, 8);
				std::memcpy(&out[base + 16], &prop_count, 4);
				std::memcpy(&out[base + 20], &child_count, 4);
				out.insert(out.end(), props.begin(), props.end());
				for (const auto& c : children)
				{
					c.write(out);
				}
			}
		};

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

		class image_store
		{
		public:
			image_store(context& ctx, const xpak_set& packs, const asset_names& names, std::filesystem::path folder)
			    : ctx_(ctx), packs_(packs), names_(names), folder_(std::move(folder))
			{
				std::filesystem::create_directories(folder_);
			}

			struct result
			{
				std::string name;
				std::filesystem::path file;
			};

			result get(uint64_t address)
			{
				std::shared_ptr<slot> s;
				{
					std::lock_guard lock(mutex_);
					auto& entry = slots_[address];
					if (!entry)
					{
						entry = std::make_shared<slot>();
					}
					s = entry;
				}
				std::call_once(s->once, [&] { s->value = export_image(address); });
				return s->value;
			}

			size_t written() const { return written_; }
			size_t failed() const { return failed_; }

		private:
			struct slot
			{
				std::once_flag once;
				result value;
			};

			result export_image(uint64_t address)
			{
				result r;
				image_info info;
				if (!read_image(*ctx_.process, address, info))
				{
					++failed_;
					return r;
				}
				r.name = file_safe(names_.image(info.hash));
				const auto stem = folder_ / r.name;
				std::error_code ignored;
				const auto png = std::filesystem::path(stem).concat(".png"), dds = std::filesystem::path(stem).concat(".dds");
				const bool has_png = std::filesystem::is_regular_file(png, ignored), has_dds = std::filesystem::is_regular_file(dds, ignored);
				if (has_png && (has_dds || !is_block_compressed(info.format)))
				{
					r.file = png;
					return r;
				}
				if (!has_png && has_dds)
				{
					r.file = dds;
					return r;
				}
				std::vector<mip> levels;
				std::string error;
				if (!mip_chain(*ctx_.process, packs_, info, levels, error) || levels.empty() || levels.front().level != 0 || !write_image(stem, levels, r.file, error))
				{
					++failed_;
					if (error.empty()) error = "highest-resolution mip missing";
					r.file.clear();
					if (failed_ <= 40)
					{
						ctx_.log(std::format("texture {}: {}", r.name, error));
					}
					return r;
				}
				++written_;
				return r;
			}

			context& ctx_;
			const xpak_set& packs_;
			const asset_names& names_;
			std::filesystem::path folder_;
			std::mutex mutex_;
			std::unordered_map<uint64_t, std::shared_ptr<slot>> slots_;
			std::atomic<size_t> written_{0}, failed_{0};
		};

		void link_image(const std::filesystem::path& source, const std::filesystem::path& target)
		{
			std::error_code error;
			if (std::filesystem::exists(target, error))
			{
				return;
			}
			if (!CreateHardLinkW(target.c_str(), source.c_str(), nullptr))
			{
				std::filesystem::copy_file(source, target, error);
			}
		}

		struct material_export
		{
			uint64_t hash = 0;
			std::string name;
			std::string folder;
			std::string colour, normal;
		};

		bool save_material_native(game_process& game, image_store& images, const std::vector<uint8_t>& record,
		    const std::filesystem::path& folder)
		{
			std::error_code error;
			std::filesystem::create_directories(folder, error);
			if (error || !write_bytes(folder / "material.bin", record)) return false;
			std::ofstream bindings(folder / "images.tsv", std::ios::binary);
			bindings << "instance	entry	image_address	image_name\n";
			for (size_t slot = 0; slot < 8; ++slot)
			{
				const auto pointer = at<uint64_t>(record, 0x40 + slot * 8);
				if (!pointer) continue;
				const auto block = game.read_bytes(pointer, 24);
				if (block.size() != 24) return false;
				const auto stem = std::format("instance_{}", slot);
				if (!write_bytes(folder / (stem + ".bin"), block)) return false;
				const uint32_t words = at<uint32_t>(block, 16), count = at<uint32_t>(block, 20);
				if (words > 1048576 || count > 4096) return false;
				if (words)
				{
					const auto bytes = game.read_bytes(at<uint64_t>(block, 0), size_t(words) * 4);
					if (bytes.size() != size_t(words) * 4 || !write_bytes(folder / (stem + "_words.bin"), bytes)) return false;
				}
				if (count)
				{
					const auto table = game.read_bytes(at<uint64_t>(block, 8), size_t(count) * 16);
					if (table.size() != size_t(count) * 16 || !write_bytes(folder / (stem + "_images.bin"), table)) return false;
					for (size_t i = 0; i < count; ++i)
					{
						const auto image = at<uint64_t>(table, i * 16);
						if (!image) continue;
						const auto exported = images.get(image);
						if (exported.file.empty()) return false;
						bindings << slot << '	' << i << '	' << std::format("{:x}", image) << '	' << exported.name << '\n';
					}
				}
			}
			bindings.close();
			return bool(bindings);
		}

		material_export export_material(game_process& game, uint64_t address, image_store& images, const asset_names& names, const std::filesystem::path& model_dir)
		{
			material_export m;
			const auto record = game.read_bytes(address, k_material_size);
			if (record.empty())
			{
				return m;
			}
			m.hash = at<uint64_t>(record, 0) & k_hash60;
			m.name = names.material(m.hash);
			m.folder = file_safe(m.name);
			if (!save_material_native(game, images, record, model_dir / "_native_materials" / m.folder))
			{
				m.folder.clear();
				return m;
			}
			const uint64_t techset = at<uint64_t>(record, mt_techset);
			std::ostringstream info;
			info << "Name: " << m.name << "\n\nTechset: techset_" << std::format("{:x}", is_pointer(techset) ? game.u64(techset).value_or(0) & k_hash60 : 0)
			     << "\n\nsemantic,image_name\n";
			const uint8_t count = record[mt_image_count];
			const auto table = count && is_pointer(at<uint64_t>(record, mt_images))
			                       ? game.read_bytes(at<uint64_t>(record, mt_images), size_t(count) * k_material_image)
			                       : std::vector<uint8_t>{};
			if ((count && table.size() != size_t(count) * k_material_image) ||
			    !write_bytes(model_dir / "_native_materials" / m.folder / "image_table.bin", table))
			{
				m.folder.clear();
				return m;
			}
			const auto images_dir = model_dir / "_images" / m.folder;
			for (size_t i = 0; i + k_material_image <= table.size(); i += k_material_image)
			{
				const uint64_t image = at<uint64_t>(table, i);
				const uint32_t semantic = at<uint32_t>(table, i + 8);
				if (!is_pointer(image))
				{
					continue;
				}
				const auto exported = images.get(image);
				if (exported.file.empty())
				{
					m.folder.clear();
					return m;
				}
				std::error_code ignored;
				std::filesystem::create_directories(images_dir, ignored);
				const auto file_name = exported.file.filename();
				link_image(exported.file, images_dir / file_name);
				if (const auto dds = std::filesystem::path(exported.file).replace_extension(".dds"); exported.file.extension() == ".png" && std::filesystem::is_regular_file(dds, ignored))
				{
					link_image(dds, images_dir / dds.filename());
				}
				const auto stem = exported.file.stem().string();
				info << semantic_name(semantic) << ',' << stem << '\n';
				if (semantic == 0xE9817F0D)
				{
					info << "perceptualRoughnessMap," << stem << '\n';
				}
				const std::string relative = "_images/" + m.folder + "/" + file_name.string();
				if (semantic == k_colour_map && exported.file.extension() == ".png")
				{
					m.colour = relative;
				}
				else if (semantic == k_normal_map && exported.file.extension() == ".png")
				{
					m.normal = relative;
				}
			}
			std::error_code ignored;
			std::filesystem::create_directories(model_dir / "_mat_info", ignored);
			std::ofstream(model_dir / "_mat_info" / (m.folder + ".txt"), std::ios::binary) << info.str();
			return m;
		}

		bool export_model(context& ctx, const xpak_set& packs, const asset_names& names, image_store& images, uint64_t xmodel, const std::string& name,
		    const std::filesystem::path& model_dir, std::string& error)
		{
			auto& game = *ctx.process;
			const auto header = game.read_bytes(xmodel, k_xmodel_size);
			if (header.empty())
			{
				error = "model header unreadable";
				return false;
			}
			const size_t lods = std::min<size_t>(at<uint16_t>(header, x_lod_count), k_max_lods);
			int best = -1;
			uint32_t best_vertices = 0;
			std::vector<uint8_t> mesh, buffer;
			for (size_t pass = 0; pass < std::max<size_t>(lods, 1); ++pass)
			{
				const size_t lod = lods ? lods - 1 - pass : 0;
				if (best >= 0 && pass > 0)
				{
					break;
				}
				const uint64_t mesh_at = at<uint64_t>(header, x_meshes + 8 * lod);
				if (!is_pointer(mesh_at))
				{
					continue;
				}
				auto m = game.read_bytes(mesh_at, k_mesh_size);
				auto b = m.empty() ? std::vector<uint8_t>{} : game.read_bytes(at<uint64_t>(m, m_buffer), k_buffer_size);
				if (b.empty())
				{
					continue;
				}
				const uint32_t vertices = at<uint32_t>(b, b_vertices);
				if (best < 0 || vertices > best_vertices)
				{
					best = static_cast<int>(lod);
					best_vertices = vertices;
					mesh = std::move(m);
					buffer = std::move(b);
				}
			}
			if (best < 0 || !best_vertices || (lods && best != static_cast<int>(lods - 1)))
			{
				error = "highest-detail model LOD is not readable; capture is incomplete";
				return false;
			}
			const uint32_t flags = at<uint32_t>(buffer, b_flags), vertex_count = at<uint32_t>(buffer, b_vertices), index_count = at<uint32_t>(buffer, b_indices);
			const uint32_t size = at<uint32_t>(buffer, b_size), pos_at = at<uint32_t>(buffer, b_positions), nonpos_at = at<uint32_t>(buffer, b_nonpos),
			               idx_at = at<uint32_t>(buffer, b_index);
			const uint32_t nonpos_stride = flags & 0x80 ? 40 : flags & 0x40 ? 24 : 16;
			std::vector<uint8_t> data;
			if (flags & k_streamed)
			{
				if (!packs.read(at<uint64_t>(mesh, m_key), data, error))
				{
					return false;
				}
			}
			else
			{
				data = game.read_bytes(at<uint64_t>(buffer, b_inline), size);
			}
			if (data.size() < size || uint64_t(pos_at) + 12ull * vertex_count > data.size() || uint64_t(nonpos_at) + uint64_t(nonpos_stride) * vertex_count > data.size() ||
			    uint64_t(idx_at) + 2ull * index_count > data.size())
			{
				error = std::format("vertex buffer is {} bytes, layout needs more", data.size());
				return false;
			}
			const uint16_t surface_count = at<uint16_t>(mesh, m_surface_count);
			const auto surfaces = game.read_bytes(at<uint64_t>(mesh, m_surfaces), size_t(surface_count) * k_surface_size);
			if (!surface_count || surfaces.empty())
			{
				error = "mesh surfaces unreadable";
				return false;
			}
			std::vector<uint64_t> material_ptrs(surface_count, 0);
			if (const uint64_t records = at<uint64_t>(header, x_lod_materials); is_pointer(records))
			{
				const auto rec = game.read_bytes(records + k_lod_record * best, k_lod_record);
				const uint16_t count = at<uint16_t>(rec, 0);
				const auto list = count ? game.read_bytes(at<uint64_t>(rec, 8), size_t(count) * 8) : std::vector<uint8_t>{};
				for (size_t i = 0; i < std::min<size_t>(count, surface_count) && (i + 1) * 8 <= list.size(); ++i)
				{
					material_ptrs[i] = at<uint64_t>(list, i * 8);
				}
			}

			std::filesystem::create_directories(model_dir / "_native");
			if (!write_bytes(model_dir / "_native" / "xmodel.bin", header) ||
			    !write_bytes(model_dir / "_native" / "mesh.bin", mesh) ||
			    !write_bytes(model_dir / "_native" / "buffer.bin", buffer) ||
			    !write_bytes(model_dir / "_native" / "geometry.bin", data) ||
			    !write_bytes(model_dir / "_native" / "surfaces.bin", surfaces))
			{
				error = "cannot preserve native geometry streams";
				return false;
			}
			cast_node root("root");
			cast_node model("modl");
			std::map<uint64_t, uint64_t> material_node;
			uint64_t next_hash = 1;
			for (const uint64_t ptr : material_ptrs)
			{
				if (!is_pointer(ptr))
				{
					error = "model surface material is missing";
					return false;
				}
				if (material_node.count(ptr)) continue;
				const auto m = export_material(game, ptr, images, names, model_dir);
				if (m.folder.empty())
				{
					error = "material or native instance bindings could not be captured";
					return false;
				}
				cast_node node("matl", next_hash++);
				node.string("n", m.folder);
				node.string("t", "pbr");
				for (const auto& [slot, file] : {std::pair{"albedo", m.colour}, std::pair{"normal", m.normal}})
				{
					if (file.empty())
					{
						continue;
					}
					cast_node f("file", next_hash++);
					f.string("p", file);
					node.u64(slot, f.hash);
					node.children.push_back(std::move(f));
				}
				material_node[ptr] = node.hash;
				model.children.push_back(std::move(node));
			}
			size_t triangles = 0;
			for (uint16_t s = 0; s < surface_count; ++s)
			{
				const size_t o = size_t(s) * k_surface_size;
				const uint32_t count = at<uint16_t>(surfaces, o + 2), tris = at<uint16_t>(surfaces, o + 4);
				const uint32_t first_vertex = at<uint32_t>(surfaces, o + 8), first_index = at<uint32_t>(surfaces, o + 0x0C);
				if (!count || !tris || uint64_t(first_vertex) + count > vertex_count || uint64_t(first_index) + 3ull * tris > index_count)
				{
					continue;
				}
				std::vector<float> positions(size_t(count) * 3), normals(size_t(count) * 3), uvs(size_t(count) * 2);
				std::vector<uint32_t> colours(count), faces;
				faces.reserve(size_t(tris) * 3);
				for (uint32_t v = 0; v < count; ++v)
				{
					const uint32_t vi = first_vertex + v;
					for (int k = 0; k < 3; ++k)
					{
						positions[v * 3 + k] = at<float>(data, pos_at + size_t(vi) * 12 + k * 4) * 2.54f;
					}
					const size_t n = nonpos_at + size_t(vi) * nonpos_stride;
					colours[v] = at<uint32_t>(data, n);
					uvs[v * 2] = half_to_float(at<uint16_t>(data, n + 4));
					uvs[v * 2 + 1] = half_to_float(at<uint16_t>(data, n + 6));
					unpack_normal(at<uint32_t>(data, n + 8), &normals[v * 3]);
				}
				for (uint32_t t = 0; t < tris; ++t)
				{
					const size_t i = idx_at + (size_t(first_index) + t * 3) * 2;
					const uint32_t a = at<uint16_t>(data, i), b = at<uint16_t>(data, i + 2), c = at<uint16_t>(data, i + 4);
					if (a < count && b < count && c < count)
					{
						faces.insert(faces.end(), {c, b, a});
					}
				}
				cast_node node("mesh", next_hash++);
				node.string("n", std::format("{}_s{}", name, s));
				node.prop("3v", "vp", positions.data(), count, 12);
				node.prop("3v", "vn", normals.data(), count, 12);
				node.prop("2v", "u0", uvs.data(), count, 8);
				const char u32_type[2] = {'i', 0};
				node.prop(u32_type, "c0", colours.data(), count, 4);
				node.prop(u32_type, "f", faces.data(), static_cast<uint32_t>(faces.size()), 4);
				if (const auto it = material_node.find(material_ptrs[s]); it != material_node.end())
				{
					node.u64("m", it->second);
				}
				triangles += faces.size() / 3;
				model.children.push_back(std::move(node));
			}
			if (!triangles)
			{
				error = "no triangles decoded";
				return false;
			}
			root.children.push_back(std::move(model));
			std::vector<uint8_t> file = {'c', 'a', 's', 't', 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0};
			root.write(file);
			if (!write_bytes(model_dir / (file_safe(name) + ".cast"), file))
			{
				error = "cannot write the cast";
				return false;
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
	}

	bool capture_models(context& ctx, const xpak_set& packs, const asset_names& names, std::string& detail)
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
		std::unordered_map<uint64_t, uint64_t> address_of;
		for (const uint64_t slot : models.live)
		{
			const uint64_t hash = at<uint64_t>(slots, slot - models.base) & k_hash60;
			if (hash)
			{
				address_of.emplace(hash, slot);
			}
		}
		struct job
		{
			uint64_t hash, address;
			std::string name;
		};
		std::vector<job> jobs;
		size_t missing = 0, existing = 0;
		const auto root = ctx.out_dir / "assets" / "models";
		for (const auto& [hash, name] : wanted)
		{
			const auto it = address_of.find(hash);
			if (it == address_of.end())
			{
				++missing;
				continue;
			}
			std::error_code ignored;
			if (std::filesystem::is_regular_file(root / file_safe(name) / (file_safe(name) + ".cast"), ignored))
			{
				++existing;
				continue;
			}
			jobs.push_back({hash, it->second, name});
		}
		ctx.log(std::format("models: {} named, {} to export, {} already exported, {} not loaded", wanted.size(), jobs.size(), existing, missing));
		image_store images(ctx, packs, names, ctx.out_dir / "assets" / "images");
		std::atomic<size_t> done{0}, failed{0};
		parallel(jobs.size(), [&](size_t i) {
			if (ctx.cancel && *ctx.cancel)
			{
				return;
			}
			const auto& j = jobs[i];
			std::string error;
			if (export_model(ctx, packs, names, images, j.address, j.name, root / file_safe(j.name), error))
			{
				const size_t n = ++done;
				if (n % 100 == 0)
				{
					ctx.log(std::format("models: {} / {}", n, jobs.size()));
				}
			}
			else if (++failed <= 40)
			{
				ctx.log(std::format("model {}: {}", j.name, error));
			}
		});
		detail = std::format("{} models ({} failed, {} reused, {} not loaded); {} textures ({} failed)", done.load(), failed.load(), existing, missing,
		    images.written(), images.failed());
		return done + existing > 0 && failed == 0 && missing == 0 && images.failed() == 0;
	}

	bool capture_world_images(context& ctx, const xpak_set& packs, const asset_names& names, std::string& detail)
	{
		auto& game = *ctx.process;
		rapidjson::Document doc;
		if (!load_json(ctx.out_dir / "world" / "materials.json", doc) || !doc.IsObject())
		{
			detail = "world/materials.json missing - run the world step first";
			return false;
		}
		std::set<uint64_t> image_ptrs;
		for (const auto& [key, value] : doc.GetObject())
		{
			const uint64_t address = parse_hex(key.GetString());
			const auto record = is_pointer(address) ? game.read_bytes(address, k_material_size) : std::vector<uint8_t>{};
			if (record.empty())
			{
				continue;
			}
			const uint8_t count = record[mt_image_count];
			const auto table = count ? game.read_bytes(at<uint64_t>(record, mt_images), size_t(count) * k_material_image) : std::vector<uint8_t>{};
			for (size_t i = 0; i + k_material_image <= table.size(); i += k_material_image)
			{
				if (const uint64_t image = at<uint64_t>(table, i); is_pointer(image))
				{
					image_ptrs.insert(image);
				}
			}
		}
		image_store images(ctx, packs, names, ctx.out_dir / "world" / "images");
		bool native_ok = true;
		for (const auto& [key, value] : doc.GetObject())
		{
			const auto address = parse_hex(key.GetString());
			const auto record = game.read_bytes(address, k_material_size);
			if (record.size() != k_material_size) { native_ok = false; continue; }
			const auto folder = ctx.out_dir / "world" / "native_materials" / std::format("{:016x}", at<uint64_t>(record, 0) & k_hash60);
			if (!save_material_native(game, images, record, folder)) { native_ok = false; continue; }
			const size_t count = record[mt_image_count];
			const auto table = count ? game.read_bytes(at<uint64_t>(record, mt_images), count * k_material_image) : std::vector<uint8_t>{};
			if (table.size() != count * k_material_image || !write_bytes(folder / "image_table.bin", table)) native_ok = false;
		}
		const std::vector<uint64_t> list(image_ptrs.begin(), image_ptrs.end());
		parallel(list.size(), [&](size_t i) {
			if (!(ctx.cancel && *ctx.cancel))
			{
				images.get(list[i]);
			}
		});
		detail = std::format("{} textures ({} written, {} failed)", list.size(), images.written(), images.failed());
		return !list.empty() && images.failed() == 0 && native_ok;
	}
}
