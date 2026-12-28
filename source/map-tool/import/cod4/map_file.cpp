#include "import/cod4/map_file.hpp"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <format>

namespace map_tool::cod4
{
	namespace
	{
		struct token
		{
			std::string_view text;
			int line = 0;
			bool quoted = false;
		};

		std::vector<token> tokenize(const std::string_view text)
		{
			std::vector<token> out;
			out.reserve(text.size() / 6);
			int line = 1;
			size_t i = 0;
			while (i < text.size())
			{
				const char c = text[i];
				if (c == '\n')
				{
					++line;
					++i;
					continue;
				}
				if (c == ' ' || c == '\t' || c == '\r')
				{
					++i;
					continue;
				}
				if (c == '/' && i + 1 < text.size() && text[i + 1] == '/')
				{
					while (i < text.size() && text[i] != '\n')
					{
						++i;
					}
					continue;
				}
				if (c == '"')
				{
					const size_t start = ++i;
					while (i < text.size() && text[i] != '"' && text[i] != '\n')
					{
						++i;
					}
					out.push_back({text.substr(start, i - start), line, true});
					if (i < text.size() && text[i] == '"')
					{
						++i;
					}
					continue;
				}
				const size_t start = i;
				while (i < text.size() && text[i] != ' ' && text[i] != '\t' && text[i] != '\r' && text[i] != '\n')
				{
					++i;
				}
				out.push_back({text.substr(start, i - start), line, false});
			}
			return out;
		}

		bool to_double(std::string_view text, double& out)
		{
			if (!text.empty() && text.back() == ';')
			{
				text.remove_suffix(1);
			}
			const auto* end = text.data() + text.size();
			const auto result = std::from_chars(text.data(), end, out);
			return result.ec == std::errc() && result.ptr == end;
		}

		std::string strip_semicolon(std::string_view text)
		{
			if (!text.empty() && text.back() == ';')
			{
				text.remove_suffix(1);
			}
			return std::string(text);
		}

		class parser
		{
		  public:
			explicit parser(std::vector<token> tokens) : tokens_(std::move(tokens)) {}

			parse_result run()
			{
				parse_result result;
				map_file map;

				if (at_end() || peek().text != "iwmap")
				{
					return fail("expected 'iwmap' header");
				}
				next();
				double version = 0;
				if (at_end() || !to_double(peek().text, version))
				{
					return fail("expected iwmap version");
				}
				next();
				map.version = static_cast<int>(version);

				while (!at_end())
				{
					if (!peek().quoted && peek().text == "{")
					{
						entity parsed;
						if (!parse_entity(parsed))
						{
							return fail(error_);
						}
						map.entities.push_back(std::move(parsed));
					}
					else
					{
						next();
					}
				}

				result.map = std::move(map);
				return result;
			}

		  private:
			bool at_end() const
			{
				return pos_ >= tokens_.size();
			}

			const token& peek() const
			{
				return tokens_[pos_];
			}

			const token& next()
			{
				return tokens_[pos_++];
			}

			parse_result fail(const std::string& message)
			{
				parse_result result;
				const int line = at_end() ? (tokens_.empty() ? 0 : tokens_.back().line) : peek().line;
				result.error = std::format("line {}: {}", line, message);
				return result;
			}

			bool set_error(std::string message)
			{
				error_ = std::move(message);
				return false;
			}

			bool expect(const std::string_view text)
			{
				if (at_end() || peek().quoted || peek().text != text)
				{
					return set_error(std::format("expected '{}'", text));
				}
				next();
				return true;
			}

			bool parse_entity(entity& out)
			{
				out.source_line = peek().line;
				if (!expect("{"))
				{
					return false;
				}
				while (true)
				{
					if (at_end())
					{
						return set_error("unterminated entity");
					}
					const token& t = peek();
					if (t.quoted)
					{
						const auto key = next();
						if (at_end() || !peek().quoted)
						{
							return set_error(std::format("key '{}' has no quoted value", key.text));
						}
						const auto value = next();
						out.keys.emplace_back(std::string(key.text), std::string(value.text));
						continue;
					}
					if (t.text == "}")
					{
						next();
						return true;
					}
					if (t.text == "{")
					{
						if (!parse_primitive(out))
						{
							return false;
						}
						continue;
					}
					return set_error(std::format("unexpected '{}' in entity", t.text));
				}
			}

			bool parse_primitive(entity& owner)
			{
				next();
				if (!at_end() && !peek().quoted && (peek().text == "curve" || peek().text == "mesh"))
				{
					patch parsed;
					parsed.kind = peek().text == "curve" ? patch::kind_type::curve : patch::kind_type::mesh;
					next();
					if (!parse_patch(parsed))
					{
						return false;
					}
					owner.patches.push_back(std::move(parsed));
					return expect("}");
				}

				brush parsed;
				while (true)
				{
					if (at_end())
					{
						return set_error("unterminated brush");
					}
					const token& t = peek();
					if (t.text == "}")
					{
						next();
						break;
					}
					if (is_prelude_keyword(t))
					{
						std::string unused_smoothing;
						std::string* const prelude[] = {&parsed.contents, &parsed.tool_flags, &parsed.layer,
						                                &unused_smoothing};
						if (!parse_prelude(prelude))
						{
							return false;
						}
						continue;
					}
					if (t.text == "(")
					{
						brush_face face;
						if (!parse_face(face))
						{
							return false;
						}
						parsed.faces.push_back(std::move(face));
						continue;
					}
					return set_error(std::format("unexpected '{}' in brush", t.text));
				}
				owner.brushes.push_back(std::move(parsed));
				return true;
			}

			static std::string_view keyword_of(const token& t)
			{
				auto text = t.text;
				if (!text.empty() && text.back() == ';')
				{
					text.remove_suffix(1);
				}
				return text;
			}

			static bool is_prelude_keyword(const token& t)
			{
				const auto k = keyword_of(t);
				return !t.quoted && (k == "contents" || k == "toolFlags" || k == "layer" || k == "smoothing");
			}

			bool parse_prelude(std::string* const (&targets)[4])
			{
				while (!at_end() && is_prelude_keyword(peek()))
				{
					const auto& keyword_token = next();
					const auto keyword = keyword_of(keyword_token);
					const int slot = keyword == "contents"    ? 0
					                 : keyword == "toolFlags" ? 1
					                 : keyword == "layer"     ? 2
					                                          : 3;
					if (keyword_token.text.back() == ';')
					{
						targets[slot]->clear();
						continue;
					}
					if (at_end() || peek().line != keyword_token.line)
					{
						return set_error(std::format("missing value after '{}'", keyword));
					}
					if (slot != 1)
					{
						*targets[slot] = strip_semicolon(next().text);
						continue;
					}
					auto& value = *targets[slot];
					value.clear();
					while (!at_end() && peek().line == keyword_token.line && !is_prelude_keyword(peek()) &&
					       peek().text != "{" && peek().text != "}" && peek().text != "(")
					{
						const auto part = next().text;
						if (!value.empty())
						{
							value += ' ';
						}
						value += strip_semicolon(part);
						if (!part.empty() && part.back() == ';')
						{
							break;
						}
					}
				}
				return true;
			}

			bool parse_point(vec3& out)
			{
				if (!expect("("))
				{
					return false;
				}
				double v[3];
				for (double& component : v)
				{
					if (at_end() || !to_double(next().text, component))
					{
						return set_error("bad plane point");
					}
				}
				out = {v[0], v[1], v[2]};
				return expect(")");
			}

			bool parse_face(brush_face& out)
			{
				const int line = peek().line;
				for (vec3& point : out.points)
				{
					if (!parse_point(point))
					{
						return false;
					}
				}
				if (at_end() || peek().line != line)
				{
					return set_error("face has no material");
				}
				out.material = std::string(next().text);
				double* fields[] = {&out.size_x, &out.size_y, &out.shift_x, &out.shift_y, &out.rotation};
				for (double* field : fields)
				{
					if (at_end() || peek().line != line)
					{
						break;
					}
					double value = 0;
					if (!to_double(peek().text, value))
					{
						break;
					}
					*field = value;
					next();
				}
				while (!at_end() && peek().line == line)
				{
					next();
				}
				return true;
			}

			bool parse_patch(patch& out)
			{
				if (!expect("{"))
				{
					return false;
				}
				std::string* const prelude[] = {&out.contents, &out.tool_flags, &out.layer, &out.smoothing};
				if (!parse_prelude(prelude))
				{
					return false;
				}
				if (at_end())
				{
					return set_error("patch has no material");
				}
				out.material = std::string(next().text);
				if (at_end())
				{
					return set_error("patch has no lightmap material");
				}
				out.lightmap_material = std::string(next().text);
				if (!parse_prelude(prelude))
				{
					return false;
				}

				double header[4]{};
				for (double& value : header)
				{
					if (at_end() || !to_double(next().text, value))
					{
						return set_error("bad patch header");
					}
				}
				out.rows = static_cast<int>(header[0]);
				out.cols = static_cast<int>(header[1]);
				if (out.rows <= 0 || out.cols <= 0 || out.rows > 4096 || out.cols > 4096)
				{
					return set_error(std::format("bad patch size {}x{}", out.rows, out.cols));
				}
				out.vertices.reserve(static_cast<size_t>(out.rows) * out.cols);

				for (int row = 0; row < out.rows; ++row)
				{
					if (!expect("("))
					{
						return false;
					}
					for (int col = 0; col < out.cols; ++col)
					{
						patch_vertex vertex;
						if (!parse_patch_vertex(vertex))
						{
							return false;
						}
						out.vertices.push_back(vertex);
					}
					if (!expect(")"))
					{
						return false;
					}
				}
				return expect("}");
			}

			bool read_numbers(double* out, const int count)
			{
				for (int i = 0; i < count; ++i)
				{
					if (at_end() || !to_double(next().text, out[i]))
					{
						return false;
					}
				}
				return true;
			}

			bool parse_patch_vertex(patch_vertex& out)
			{
				if (!expect("v"))
				{
					return false;
				}
				const int line = tokens_[pos_ - 1].line;
				double position[3];
				if (!read_numbers(position, 3))
				{
					return set_error("bad patch vertex position");
				}
				out.position = {position[0], position[1], position[2]};

				while (!at_end() && peek().line == line)
				{
					const auto tag = next().text;
					if (tag == "c")
					{
						double color[4];
						if (!read_numbers(color, 4))
						{
							return set_error("bad patch vertex color");
						}
						for (int i = 0; i < 4; ++i)
						{
							out.color[i] = static_cast<uint8_t>(std::clamp(color[i], 0.0, 255.0));
						}
						out.has_color = true;
					}
					else if (tag == "t")
					{
						double values[4]{};
						int count = 0;
						while (count < 4 && !at_end() && peek().line == line && to_double(peek().text, values[count]))
						{
							next();
							++count;
						}
						if (count < 2)
						{
							return set_error("bad patch vertex texcoord");
						}
						out.uv = {values[0], values[1]};
						if (count >= 4)
						{
							out.lightmap_uv = {values[2], values[3]};
						}
					}
				}
				return true;
			}

			std::vector<token> tokens_;
			size_t pos_ = 0;
			std::string error_;
		};
	}

	std::string_view entity::get(const std::string_view key) const
	{
		for (const auto& [k, v] : keys)
		{
			if (k == key)
			{
				return v;
			}
		}
		return {};
	}

	std::optional<vec3> entity::get_vec3(const std::string_view key) const
	{
		const auto value = get(key);
		if (value.empty())
		{
			return std::nullopt;
		}
		const std::string text(value);
		char* cursor = nullptr;
		vec3 out;
		out.x = std::strtod(text.c_str(), &cursor);
		out.y = std::strtod(cursor, &cursor);
		out.z = std::strtod(cursor, &cursor);
		return out;
	}

	double entity::get_double(const std::string_view key, const double fallback) const
	{
		const auto value = get(key);
		double out = 0;
		return !value.empty() && to_double(value, out) ? out : fallback;
	}

	parse_result parse_map(const std::string_view text)
	{
		parser instance(tokenize(text));
		return instance.run();
	}
}
