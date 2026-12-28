#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace zscript
{
	struct source_location
	{
		std::string file;
		uint32_t line = 1, column = 1;
	};

	struct diagnostic
	{
		source_location location;
		std::string message;
	};

	using constant = std::variant<std::monostate, bool, int64_t, double, std::string>;
	enum class opcode : uint32_t
	{
		push,
		load,
		store,
		level,
		self,
		get,
		set,
		make_array,
		make_struct,
		pop,
		duplicate,
		add,
		subtract,
		multiply,
		divide,
		modulo,
		negate,
		logical_not,
		equal,
		not_equal,
		less,
		less_equal,
		greater,
		greater_equal,
		jump,
		jump_false,
		call,
		spawn,
		native,
		return_value,
		wait,
		await_event,
		emit,
		cancel_on,
		spawn_on,
		count
	};

	struct instruction_info
	{
		const char* name;
		uint32_t operands;
		int pops, pushes;
	};

	const instruction_info& describe(opcode code);

	struct function
	{
		std::string name;
		uint32_t parameters = 0, locals = 0;
		std::vector<uint32_t> code;
		std::vector<source_location> locations;
	};

	struct native_import
	{
		std::string name;
		uint32_t version = 1, arguments = 0;
	};

	struct module
	{
		std::vector<constant> constants;
		std::vector<function> functions;
		std::vector<native_import> natives;
		uint32_t entry = 0;
	};

	inline constexpr uint32_t bytecode_version = 1;
	std::vector<diagnostic> verify(const module& input);
	std::vector<uint8_t> encode(const module& input);
	bool decode(std::span<const uint8_t> bytes, module& output, std::string& error);
	std::string disassemble(const module& input);
}
