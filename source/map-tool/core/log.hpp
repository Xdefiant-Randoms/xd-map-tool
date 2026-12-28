#pragma once
#include <cstdint>
#include <filesystem>
#include <format>
#include <string>
#include <vector>

namespace map_tool::log
{
	enum class level : uint8_t
	{
		debug,
		info,
		warn,
		error,
	};

	struct entry
	{
		uint64_t seq = 0;
		level severity = level::info;
		std::string text;
	};

	void init(const std::filesystem::path& file);

	void write(level severity, std::string text);

	std::vector<entry> since(uint64_t after, uint64_t& out_last);

	const char* name(level severity);

	template <typename... Args>
	void debug(std::format_string<Args...> format, Args&&... args)
	{
		write(level::debug, std::format(format, std::forward<Args>(args)...));
	}

	template <typename... Args>
	void info(std::format_string<Args...> format, Args&&... args)
	{
		write(level::info, std::format(format, std::forward<Args>(args)...));
	}

	template <typename... Args>
	void warn(std::format_string<Args...> format, Args&&... args)
	{
		write(level::warn, std::format(format, std::forward<Args>(args)...));
	}

	template <typename... Args>
	void error(std::format_string<Args...> format, Args&&... args)
	{
		write(level::error, std::format(format, std::forward<Args>(args)...));
	}
}
