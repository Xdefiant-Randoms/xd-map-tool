#pragma once
#include <rapidjson/document.h>
#include "zscript/compiler.hpp"
#include "zscript/content.hpp"

namespace map_tool::zombies
{
	struct authored_content
	{
		bool enabled = false;
		zscript::mode_definition mode;
		std::vector<uint8_t> metadata, bytecode;
		std::vector<zscript::diagnostic> diagnostics;
	};

	void make_default(rapidjson::Value& out, rapidjson::Document::AllocatorType& allocator);
	zscript::compile_result compile_scripts(const rapidjson::Value& project);

	authored_content compile_project(const rapidjson::Value& project);
}
