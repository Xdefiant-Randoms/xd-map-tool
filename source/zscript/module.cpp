#include "module.hpp"
#include <array>
#include <bit>
#include <cmath>
#include <deque>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>

namespace zscript
{
	namespace
	{
		constexpr std::array<instruction_info, static_cast<size_t>(opcode::count)> instructions{
		    {{"push", 1, 0, 1},   {"load", 1, 0, 1},       {"store", 1, 1, 0},   {"level", 0, 0, 1},
		     {"self", 0, 0, 1},   {"get", 0, 2, 1},        {"set", 0, 3, 1},     {"array", 1, 0, 1},
		     {"struct", 0, 0, 1}, {"pop", 0, 1, 0},        {"dup", 0, 1, 2},     {"add", 0, 2, 1},
		     {"sub", 0, 2, 1},    {"mul", 0, 2, 1},        {"div", 0, 2, 1},     {"mod", 0, 2, 1},
		     {"neg", 0, 1, 1},    {"not", 0, 1, 1},        {"eq", 0, 2, 1},      {"ne", 0, 2, 1},
		     {"lt", 0, 2, 1},     {"le", 0, 2, 1},         {"gt", 0, 2, 1},      {"ge", 0, 2, 1},
		     {"jump", 1, 0, 0},   {"jump_false", 1, 1, 0}, {"call", 2, 0, 1},    {"spawn", 2, 0, 1},
		     {"native", 2, 0, 1}, {"return", 0, 1, 0},     {"wait", 0, 1, 1},    {"await_event", 0, 2, 1},
		     {"emit", 1, 0, 1},   {"cancel_on", 0, 2, 1},  {"spawn_on", 2, 1, 1}}};
		constexpr uint32_t max_items = 1 << 20;
		constexpr size_t max_module_bytes = 16 * 1024 * 1024;

		struct writer
		{
			std::vector<uint8_t> bytes;
			void u32(uint32_t v);
			void u64(uint64_t v);
			void text(const std::string& v);
		};

		void writer::u32(uint32_t v)
		{
			if (bytes.size() > max_module_bytes - 4)
			{
				throw std::runtime_error("module exceeds 16 MiB");
			}
			for (unsigned i = 0; i < 4; ++i)
			{
				bytes.push_back(static_cast<uint8_t>(v >> (i * 8)));
			}
		}

		void writer::u64(uint64_t v)
		{
			if (bytes.size() > max_module_bytes - 8)
			{
				throw std::runtime_error("module exceeds 16 MiB");
			}
			for (unsigned i = 0; i < 8; ++i)
			{
				bytes.push_back(static_cast<uint8_t>(v >> (i * 8)));
			}
		}

		void writer::text(const std::string& v)
		{
			if (v.size() > max_items)
			{
				throw std::runtime_error("string too large");
			}
			u32(static_cast<uint32_t>(v.size()));
			if (v.size() > max_module_bytes - bytes.size())
			{
				throw std::runtime_error("module exceeds 16 MiB");
			}
			bytes.insert(bytes.end(), v.begin(), v.end());
		}

		struct reader
		{
			std::span<const uint8_t> bytes;
			size_t at = 0;
			uint32_t u32();
			uint64_t u64();
			uint32_t count();
			std::string text();
		};

		uint32_t reader::u32()
		{
			if (bytes.size() - at < 4)
			{
				throw std::runtime_error("truncated module");
			}
			uint32_t v = 0;
			for (unsigned i = 0; i < 4; ++i)
			{
				v |= uint32_t(bytes[at++]) << (i * 8);
			}
			return v;
		}

		uint64_t reader::u64()
		{
			const auto lo = u32();
			return uint64_t(lo) | (uint64_t(u32()) << 32);
		}

		uint32_t reader::count()
		{
			const auto n = u32();
			if (n > max_items || n > bytes.size() - at)
			{
				throw std::runtime_error("invalid module count");
			}
			return n;
		}

		std::string reader::text()
		{
			const auto n = count();
			std::string s(reinterpret_cast<const char*>(bytes.data() + at), n);
			at += n;
			return s;
		}

		void check_function(const module& m, const function& f)
		{
			if (f.code.empty() || f.locals > 4096 || f.parameters > f.locals || f.locations.size() != f.code.size())
			{
				throw std::runtime_error("invalid function descriptor: " + f.name);
			}
			std::set<uint32_t> boundaries;
			for (uint32_t pc = 0; pc < f.code.size();)
			{
				boundaries.insert(pc);
				const auto op = static_cast<opcode>(f.code[pc]);
				const auto& info = describe(op);
				if (f.code.size() - pc - 1 < info.operands)
				{
					throw std::runtime_error("truncated instruction");
				}
				const auto a = info.operands ? f.code[pc + 1] : 0;
				if (op == opcode::push && a >= m.constants.size())
				{
					throw std::runtime_error("constant index out of range");
				}
				if ((op == opcode::load || op == opcode::store) && a >= f.locals)
				{
					throw std::runtime_error("local index out of range");
				}
				if (op == opcode::call || op == opcode::spawn || op == opcode::spawn_on)
				{
					if (a >= m.functions.size() || f.code[pc + 2] != m.functions[a].parameters)
					{
						throw std::runtime_error("invalid script call");
					}
				}
				if (op == opcode::native && (a >= m.natives.size() || f.code[pc + 2] != m.natives[a].arguments))
				{
					throw std::runtime_error("invalid native call");
				}
				if ((op == opcode::make_array && a > 4096) || (op == opcode::emit && a > 256))
				{
					throw std::runtime_error("operand count too large");
				}
				pc += 1 + info.operands;
			}
			std::vector<int> depths(f.code.size(), -1);
			depths[0] = 0;
			std::deque<uint32_t> pending{0};
			while (!pending.empty())
			{
				const auto pc = pending.front();
				pending.pop_front();
				const auto op = static_cast<opcode>(f.code[pc]);
				const auto& info = describe(op);
				int pops = info.pops;
				if (op == opcode::call || op == opcode::spawn || op == opcode::spawn_on || op == opcode::native)
				{
					pops = static_cast<int>(f.code[pc + 2]) + (op == opcode::spawn_on ? 1 : 0);
				}
				if (op == opcode::make_array)
				{
					pops = static_cast<int>(f.code[pc + 1]);
				}
				if (op == opcode::emit)
				{
					pops = static_cast<int>(f.code[pc + 1]) + 2;
				}
				const int after = depths[pc] - pops + info.pushes;
				if (depths[pc] < pops || after > 4096)
				{
					throw std::runtime_error("invalid operand stack");
				}
				if (op == opcode::return_value)
				{
					if (after != 0)
					{
						throw std::runtime_error("unbalanced return");
					}
					continue;
				}
				auto edge = [&](uint32_t to)
				{
					if (!boundaries.contains(to))
					{
						throw std::runtime_error("invalid branch or fallthrough");
					}
					if (depths[to] >= 0 && depths[to] != after)
					{
						throw std::runtime_error("inconsistent stack at branch");
					}
					if (depths[to] < 0)
					{
						depths[to] = after;
						pending.push_back(to);
					}
				};
				if (op == opcode::jump || op == opcode::jump_false)
				{
					edge(f.code[pc + 1]);
				}
				if (op != opcode::jump)
				{
					edge(pc + 1 + info.operands);
				}
			}
			for (const auto pc : boundaries)
			{
				const auto op = static_cast<opcode>(f.code[pc]);
				if ((op == opcode::jump || op == opcode::jump_false) && !boundaries.contains(f.code[pc + 1]))
				{
					throw std::runtime_error("invalid unreachable branch");
				}
			}
		}
	}

	const instruction_info& describe(opcode code)
	{
		const auto i = static_cast<size_t>(code);
		if (i >= instructions.size())
		{
			throw std::runtime_error("unknown opcode");
		}
		return instructions[i];
	}

	std::vector<diagnostic> verify(const module& input)
	{
		try
		{
			if (input.functions.empty() || input.functions.size() > 4096 || input.entry >= input.functions.size() ||
			    input.constants.size() > max_items || input.natives.size() > 4096 ||
			    input.functions[input.entry].parameters != 0)
			{
				throw std::runtime_error("invalid module descriptor");
			}
			std::set<std::string> names;
			size_t serialized_bytes = 24;
			auto account = [&](size_t bytes)
			{
				if (bytes > max_module_bytes - serialized_bytes)
				{
					throw std::runtime_error("module exceeds 16 MiB");
				}
				serialized_bytes += bytes;
			};
			auto text_size = [&](const std::string& text)
			{
				if (text.size() > max_items)
				{
					throw std::runtime_error("string too large");
				}
				return text.size();
			};
			for (const auto& n : input.natives)
			{
				if (n.name.empty() || n.version != 1 || n.arguments > 256 || !names.insert(n.name).second)
				{
					throw std::runtime_error("invalid native manifest");
				}
				account(12 + text_size(n.name));
			}
			names.clear();
			for (const auto& c : input.constants)
			{
				if (c.valueless_by_exception())
				{
					throw std::runtime_error("invalid constant value");
				}
				constexpr size_t encoded_value_sizes[] = {4, 8, 12, 12, 8};
				account(encoded_value_sizes[c.index()]);
				if (const auto text = std::get_if<std::string>(&c))
				{
					account(text_size(*text));
				}
				if (const auto* d = std::get_if<double>(&c); d && !std::isfinite(*d))
				{
					throw std::runtime_error("nonfinite constant");
				}
			}
			for (const auto& f : input.functions)
			{
				if (f.name.empty() || !names.insert(f.name).second || f.code.size() > max_items)
				{
					throw std::runtime_error("invalid function table");
				}
				account(16 + text_size(f.name));
				account(f.code.size() * 4);
				for (const auto& location : f.locations)
				{
					account(12 + text_size(location.file));
				}
				check_function(input, f);
			}
			return {};
		}
		catch (const std::exception& e)
		{
			return {{{}, e.what()}};
		}
	}

	std::vector<uint8_t> encode(const module& input)
	{
		const auto errors = verify(input);
		if (!errors.empty())
		{
			throw std::runtime_error(errors.front().message);
		}
		writer w;
		w.u32(0x4243535a);
		w.u32(bytecode_version);
		w.u32(input.entry);
		w.u32(static_cast<uint32_t>(input.constants.size()));
		for (const auto& c : input.constants)
		{
			w.u32(static_cast<uint32_t>(c.index()));
			if (const auto* v = std::get_if<bool>(&c))
			{
				w.u32(*v ? 1 : 0);
			}
			if (const auto* v = std::get_if<int64_t>(&c))
			{
				w.u64(std::bit_cast<uint64_t>(*v));
			}
			if (const auto* v = std::get_if<double>(&c))
			{
				w.u64(std::bit_cast<uint64_t>(*v));
			}
			if (const auto* v = std::get_if<std::string>(&c))
			{
				w.text(*v);
			}
		}
		w.u32(static_cast<uint32_t>(input.natives.size()));
		for (const auto& n : input.natives)
		{
			w.text(n.name);
			w.u32(n.version);
			w.u32(n.arguments);
		}
		w.u32(static_cast<uint32_t>(input.functions.size()));
		for (const auto& f : input.functions)
		{
			w.text(f.name);
			w.u32(f.parameters);
			w.u32(f.locals);
			w.u32(static_cast<uint32_t>(f.code.size()));
			for (auto v : f.code)
			{
				w.u32(v);
			}
			for (const auto& p : f.locations)
			{
				w.text(p.file);
				w.u32(p.line);
				w.u32(p.column);
			}
		}
		if (w.bytes.size() > 16 * 1024 * 1024)
		{
			throw std::runtime_error("module exceeds 16 MiB");
		}
		return w.bytes;
	}

	bool decode(std::span<const uint8_t> bytes, module& output, std::string& error)
	{
		try
		{
			if (bytes.size() > 16 * 1024 * 1024)
			{
				throw std::runtime_error("module exceeds 16 MiB");
			}
			reader r{bytes};
			zscript::module m;
			if (r.u32() != 0x4243535a || r.u32() != bytecode_version)
			{
				throw std::runtime_error("unsupported ZSCB module");
			}
			m.entry = r.u32();
			auto n = r.count();
			for (uint32_t i = 0; i < n; ++i)
			{
				const auto tag = r.u32();
				if (tag > 4)
				{
					throw std::runtime_error("unknown constant tag");
				}
				if (tag == 0)
				{
					m.constants.emplace_back();
				}
				if (tag == 1)
				{
					const auto b = r.u32();
					if (b > 1)
					{
						throw std::runtime_error("invalid bool");
					}
					m.constants.emplace_back(b != 0);
				}
				if (tag == 2)
				{
					m.constants.emplace_back(std::bit_cast<int64_t>(r.u64()));
				}
				if (tag == 3)
				{
					m.constants.emplace_back(std::bit_cast<double>(r.u64()));
				}
				if (tag == 4)
				{
					m.constants.emplace_back(r.text());
				}
			}
			n = r.count();
			if (n > 4096)
			{
				throw std::runtime_error("too many native imports");
			}
			for (uint32_t i = 0; i < n; ++i)
			{
				native_import v;
				v.name = r.text();
				v.version = r.u32();
				v.arguments = r.u32();
				m.natives.push_back(std::move(v));
			}
			n = r.count();
			if (n > 4096)
			{
				throw std::runtime_error("too many functions");
			}
			for (uint32_t i = 0; i < n; ++i)
			{
				function f;
				f.name = r.text();
				f.parameters = r.u32();
				f.locals = r.u32();
				const auto size = r.count();
				for (uint32_t j = 0; j < size; ++j)
				{
					f.code.push_back(r.u32());
				}
				for (uint32_t j = 0; j < size; ++j)
				{
					source_location p;
					p.file = r.text();
					p.line = r.u32();
					p.column = r.u32();
					f.locations.push_back(std::move(p));
				}
				m.functions.push_back(std::move(f));
			}
			if (r.at != bytes.size())
			{
				throw std::runtime_error("trailing module bytes");
			}
			const auto errors = verify(m);
			if (!errors.empty())
			{
				throw std::runtime_error(errors.front().message);
			}
			output = std::move(m);
			error.clear();
			return true;
		}
		catch (const std::exception& e)
		{
			error = e.what();
			return false;
		}
	}

	std::string disassemble(const module& input)
	{
		const auto errors = verify(input);
		if (!errors.empty())
		{
			return "invalid: " + errors.front().message;
		}
		std::ostringstream out;
		for (const auto& f : input.functions)
		{
			out << "fn " << f.name << " locals=" << f.locals << '\n';
			for (size_t pc = 0; pc < f.code.size();)
			{
				const auto& d = describe(static_cast<opcode>(f.code[pc]));
				out << pc << " " << d.name;
				for (uint32_t i = 0; i < d.operands; ++i)
				{
					out << " " << f.code[pc + 1 + i];
				}
				out << "  " << f.locations[pc].file << ":" << f.locations[pc].line << '\n';
				pc += 1 + d.operands;
			}
		}
		return out.str();
	}
}
