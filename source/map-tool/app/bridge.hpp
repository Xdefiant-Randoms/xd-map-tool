#pragma once
#include <memory>
#include <string>
#include <windows.h>

namespace map_tool::scene
{
	struct scene;
}

namespace map_tool::app::bridge
{
	struct result
	{
		int status = 200;
		std::string content_type = "application/json; charset=utf-8";
		std::string body;
	};

	void init(HWND owner);

	bool is_async(const std::string& method, const std::string& path);

	result handle(const std::string& method, const std::string& path, const std::string& query, const std::string& body);

	std::shared_ptr<const scene::scene> scene_snapshot();

	std::string logs_since_json(uint64_t after, uint64_t& out_last);
}
