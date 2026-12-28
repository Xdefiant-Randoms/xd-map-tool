#include "import/cast/cast_file.hpp"

#include <cmath>
#include <cstring>
#include <format>
#include <fstream>
#include <unordered_map>

namespace map_tool::cast
{
	namespace
	{
		struct prop
		{
			char type[2]{};
			uint32_t count = 0;
			const uint8_t* data = nullptr;
			size_t bytes = 0;
		};

		struct node
		{
			char id[4]{};
			uint64_t hash = 0;
			std::unordered_map<std::string, prop> props;
			std::vector<node> children;

			bool is(const char* name) const { return std::memcmp(id, name, 4) == 0; }

			const prop* find(const std::string& name) const
			{
				const auto it = props.find(name);
				return it == props.end() ? nullptr : &it->second;
			}

			std::string string(const std::string& name) const
			{
				const auto* p = find(name);
				if (!p || p->type[0] != 's' || !p->bytes)
				{
					return {};
				}
				const auto* end = static_cast<const uint8_t*>(std::memchr(p->data, 0, p->bytes));
				return std::string(reinterpret_cast<const char*>(p->data), end ? static_cast<size_t>(end - p->data) : p->bytes);
			}

			uint64_t integer(const std::string& name, const uint64_t fallback = 0) const
			{
				const auto* p = find(name);
				if (!p || !p->count)
				{
					return fallback;
				}
				switch (p->type[0])
				{
				case 'b':
					return p->data[0];
				case 'h':
				{
					uint16_t v;
					std::memcpy(&v, p->data, 2);
					return v;
				}
				case 'i':
				{
					uint32_t v;
					std::memcpy(&v, p->data, 4);
					return v;
				}
				case 'l':
				{
					uint64_t v;
					std::memcpy(&v, p->data, 8);
					return v;
				}
				default:
					return fallback;
				}
			}
		};

		size_t element_size(const char type[2])
		{
			if (type[1] == 'v')
			{
				return type[0] == '2' ? 8 : type[0] == '3' ? 12 : type[0] == '4' ? 16 : 0;
			}
			switch (type[0])
			{
			case 'b':
				return 1;
			case 'h':
				return 2;
			case 'i':
			case 'f':
				return 4;
			case 'l':
			case 'd':
				return 8;
			default:
				return 0;
			}
		}

		class reader
		{
		public:
			reader(const std::vector<uint8_t>& bytes) : data_(bytes.data()), size_(bytes.size()) {}

			bool parse_node(size_t& pos, const size_t end, node& out, int depth)
			{
				if (depth > 32 || pos + 24 > end)
				{
					return fail("truncated node header");
				}
				const size_t start = pos;
				std::memcpy(out.id, data_ + pos, 4);
				uint32_t node_size, prop_count, child_count;
				std::memcpy(&node_size, data_ + pos + 4, 4);
				std::memcpy(&out.hash, data_ + pos + 8, 8);
				std::memcpy(&prop_count, data_ + pos + 16, 4);
				std::memcpy(&child_count, data_ + pos + 20, 4);
				if (node_size < 24 || start + node_size > end)
				{
					return fail("bad node size");
				}
				const size_t node_end = start + node_size;
				pos += 24;
				for (uint32_t i = 0; i < prop_count; ++i)
				{
					if (pos + 8 > node_end)
					{
						return fail("truncated property header");
					}
					prop p;
					std::memcpy(p.type, data_ + pos, 2);
					uint16_t name_size;
					std::memcpy(&name_size, data_ + pos + 2, 2);
					std::memcpy(&p.count, data_ + pos + 4, 4);
					pos += 8;
					if (pos + name_size > node_end)
					{
						return fail("truncated property name");
					}
					std::string name(reinterpret_cast<const char*>(data_ + pos), name_size);
					pos += name_size;
					p.data = data_ + pos;
					if (p.type[0] == 's' && p.type[1] == 0)
					{
						size_t scan = pos;
						for (uint32_t s = 0; s < p.count; ++s)
						{
							while (scan < node_end && data_[scan] != 0)
							{
								++scan;
							}
							if (scan >= node_end)
							{
								return fail("unterminated string");
							}
							++scan;
						}
						p.bytes = scan - pos;
					}
					else
					{
						const size_t element = element_size(p.type);
						if (!element)
						{
							return fail(std::format("unknown property type {:c}{:c}", p.type[0], p.type[1] ? p.type[1] : ' '));
						}
						p.bytes = element * static_cast<size_t>(p.count);
					}
					if (pos + p.bytes > node_end)
					{
						return fail("truncated property data");
					}
					pos += p.bytes;
					out.props.emplace(std::move(name), p);
				}
				out.children.reserve(child_count);
				for (uint32_t i = 0; i < child_count; ++i)
				{
					node child;
					if (!parse_node(pos, node_end, child, depth + 1))
					{
						return false;
					}
					out.children.push_back(std::move(child));
				}
				pos = node_end;
				return true;
			}

			bool fail(std::string message)
			{
				error = std::move(message);
				return false;
			}

			const uint8_t* data_;
			size_t size_;
			std::string error;
		};

		std::vector<float> floats(const prop* p, const int components)
		{
			std::vector<float> out;
			if (!p || element_size(p->type) != static_cast<size_t>(components) * 4)
			{
				return out;
			}
			out.resize(static_cast<size_t>(p->count) * components);
			std::memcpy(out.data(), p->data, out.size() * 4);
			return out;
		}

		std::vector<uint32_t> indices(const prop* p)
		{
			std::vector<uint32_t> out;
			if (!p)
			{
				return out;
			}
			out.resize(p->count);
			for (uint32_t i = 0; i < p->count; ++i)
			{
				switch (p->type[0])
				{
				case 'b':
					out[i] = p->data[i];
					break;
				case 'h':
				{
					uint16_t v;
					std::memcpy(&v, p->data + i * 2, 2);
					out[i] = v;
					break;
				}
				case 'i':
				{
					uint32_t v;
					std::memcpy(&v, p->data + i * 4, 4);
					out[i] = v;
					break;
				}
				default:
					return {};
				}
			}
			return out;
		}

		double to_inches(const units u)
		{
			switch (u)
			{
			case units::centimetres:
				return 1.0 / 2.54;
			case units::metres:
				return 100.0 / 2.54;
			default:
				return 1.0;
			}
		}
	}

	bool parse(const std::vector<uint8_t>& bytes, const units source_units, file& out, std::string& error)
	{
		out = file{};
		if (bytes.size() < 16 || std::memcmp(bytes.data(), "cast", 4) != 0)
		{
			error = "not a cast file";
			return false;
		}
		uint32_t roots = 0;
		std::memcpy(&roots, bytes.data() + 8, 4);
		reader r(bytes);
		size_t pos = 16;
		std::vector<node> root_nodes;
		for (uint32_t i = 0; i < roots && pos < bytes.size(); ++i)
		{
			node n;
			if (!r.parse_node(pos, bytes.size(), n, 0))
			{
				error = r.error;
				return false;
			}
			root_nodes.push_back(std::move(n));
		}

		const double scale = to_inches(source_units);
		for (const auto& root : root_nodes)
		{
			for (const auto& child : root.children)
			{
				if (child.is("meta"))
				{
					out.author = child.string("a");
					const auto up = child.string("up");
					if (!up.empty())
					{
						out.up = up;
					}
				}
				if (!child.is("modl"))
				{
					continue;
				}
				std::unordered_map<uint64_t, std::string> material_by_hash;
				for (const auto& m : child.children)
				{
					if (!m.is("matl"))
					{
						continue;
					}
					material mat;
					mat.name = m.string("n");
					std::unordered_map<uint64_t, std::string> file_paths;
					for (const auto& f : m.children)
					{
						if (f.is("file"))
						{
							file_paths[f.hash] = f.string("p");
						}
					}
					const auto slot = [&](const char* name) -> std::string
					{
						const auto h = m.integer(name, 0);
						const auto it = file_paths.find(h);
						return it == file_paths.end() ? std::string{} : it->second;
					};
					mat.albedo = slot("albedo");
					if (mat.albedo.empty())
					{
						mat.albedo = slot("diffuse");
					}
					mat.normal = slot("normal");
					mat.specular = slot("specular");
					material_by_hash[m.hash] = mat.name;
					out.materials.push_back(std::move(mat));
				}

				for (const auto& m : child.children)
				{
					if (!m.is("mesh"))
					{
						continue;
					}
					const auto positions = floats(m.find("vp"), 3);
					if (positions.empty())
					{
						continue;
					}
					const size_t n = positions.size() / 3;
					cod4::model_mesh mesh;
					mesh.positions.resize(positions.size());
					for (size_t i = 0; i < positions.size(); ++i)
					{
						mesh.positions[i] = static_cast<float>(positions[i] * scale);
					}
					mesh.normals = floats(m.find("vn"), 3);
					if (mesh.normals.size() != positions.size())
					{
						mesh.normals.assign(positions.size(), 0.0f);
					}
					for (size_t i = 0; i < n; ++i)
					{
						float* v = &mesh.normals[i * 3];
						const double len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
						if (len > 1e-8)
						{
							v[0] = static_cast<float>(v[0] / len);
							v[1] = static_cast<float>(v[1] / len);
							v[2] = static_cast<float>(v[2] / len);
						}
						else
						{
							v[2] = 1.0f;
						}
					}
					mesh.uvs = floats(m.find("u0"), 2);
					if (mesh.uvs.size() != n * 2)
					{
						mesh.uvs.assign(n * 2, 0.0f);
					}
					mesh.colors.assign(n * 4, 255);
					if (const auto* c = m.find("c0"); c && c->type[0] == 'i' && c->count == n)
					{
						std::memcpy(mesh.colors.data(), c->data, n * 4);
					}
					else if (const auto* vc = m.find("vc"); vc && vc->type[0] == 'i' && vc->count == n)
					{
						std::memcpy(mesh.colors.data(), vc->data, n * 4);
					}
					const auto faces = indices(m.find("f"));
					mesh.indices.reserve(faces.size());
					for (size_t t = 0; t + 2 < faces.size(); t += 3)
					{
						const uint32_t a = faces[t], b = faces[t + 1], c = faces[t + 2];
						if (a >= n || b >= n || c >= n || a == b || b == c || a == c)
						{
							continue;
						}
						mesh.indices.insert(mesh.indices.end(), {a, b, c});
					}
					const auto it = material_by_hash.find(m.integer("m", 0));
					mesh.material = it == material_by_hash.end() ? m.string("n") : it->second;
					out.meshes.push_back(std::move(mesh));
				}
			}
		}
		if (out.meshes.empty())
		{
			error = "no meshes";
			return false;
		}
		return true;
	}

	bool load(const std::filesystem::path& path, const units source_units, file& out, std::string& error)
	{
		std::ifstream stream(path, std::ios::binary);
		if (!stream)
		{
			error = std::format("cannot open {}", path.string());
			return false;
		}
		const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
		return parse(bytes, source_units, out, error);
	}
}
