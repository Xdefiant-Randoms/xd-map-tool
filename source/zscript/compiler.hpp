#pragma once
#include "module.hpp"
#include <string_view>

namespace zscript
{
	struct source_file
	{
		std::string name, text;
	};

	struct compile_result
	{
		zscript::module program;
		std::vector<diagnostic> diagnostics;
		std::string converted_source;
	};

	compile_result compile(std::span<const source_file> sources, std::span<const native_import> natives = {},
	                       std::string_view entry = "main");
	compile_result convert_gsc(const source_file& source, std::span<const native_import> natives = {});
	compile_result convert_gsc(std::span<const source_file> sources, std::string_view entry_source,
	                           std::span<const native_import> natives = {}, std::string_view entry = "main");
}
