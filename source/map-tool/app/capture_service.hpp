#pragma once
#include <string>

#include "app/bridge.hpp"

namespace map_tool::app::capture_service
{
	bool handles(const std::string& method, const std::string& path);
	bridge::result handle(const std::string& method, const std::string& path, const std::string& body);
}
