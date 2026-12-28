#include "core/log.hpp"

#include <chrono>
#include <deque>
#include <fstream>
#include <mutex>

#include <windows.h>

namespace map_tool::log
{
	namespace
	{
		constexpr size_t k_ring_size = 2000;

		std::mutex mutex;
		std::ofstream file_stream;
		std::deque<entry> ring;
		uint64_t next_seq = 1;
	}

	const char* name(const level severity)
	{
		switch (severity)
		{
		case level::debug:
			return "debug";
		case level::info:
			return "info";
		case level::warn:
			return "warn";
		case level::error:
			return "error";
		}
		return "info";
	}

	void init(const std::filesystem::path& file)
	{
		std::lock_guard lock(mutex);
		std::error_code ignored;
		std::filesystem::create_directories(file.parent_path(), ignored);
		file_stream.open(file, std::ios::out | std::ios::trunc);
	}

	void write(const level severity, std::string text)
	{
		const auto now = std::chrono::system_clock::now();
		const auto line = std::format("[{:%H:%M:%S}] [{}] {}", std::chrono::floor<std::chrono::seconds>(now), name(severity), text);

		std::lock_guard lock(mutex);
		OutputDebugStringA((line + "\n").c_str());
		if (file_stream.is_open())
		{
			file_stream << line << '\n';
			file_stream.flush();
		}
		ring.push_back(entry{next_seq++, severity, std::move(text)});
		while (ring.size() > k_ring_size)
		{
			ring.pop_front();
		}
	}

	std::vector<entry> since(const uint64_t after, uint64_t& out_last)
	{
		std::lock_guard lock(mutex);
		std::vector<entry> out;
		out_last = after;
		for (const auto& item : ring)
		{
			if (item.seq > after)
			{
				out.push_back(item);
				out_last = item.seq;
			}
		}
		return out;
	}
}
