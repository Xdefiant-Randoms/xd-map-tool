#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <windows.h>

namespace map_tool::capture
{
	struct process_info
	{
		uint32_t pid = 0;
		std::string exe;
		std::string title;
		uint64_t memory_mb = 0;
	};

	std::vector<process_info> list_processes();

	class game_process
	{
	public:
		game_process() = default;
		~game_process();
		game_process(const game_process&) = delete;
		game_process& operator=(const game_process&) = delete;

		bool open(uint32_t pid, std::string& error);
		bool is_open() const { return handle_ != nullptr; }
		bool alive() const;

		uint32_t pid() const { return pid_; }
		const std::string& exe() const { return exe_; }
		const std::filesystem::path& image_path() const { return image_path_; }
		uint64_t base() const { return base_; }
		uint64_t size() const { return size_; }
		uint64_t bytes_read() const { return bytes_read_; }

		bool read(uint64_t address, void* out, size_t size);
		std::vector<uint8_t> read_bytes(uint64_t address, size_t size);
		std::optional<uint32_t> u32(uint64_t address);
		std::optional<uint64_t> u64(uint64_t address);
		bool readable(uint64_t address, size_t size) const;

		static bool looks_like_pointer(uint64_t p) { return p > 0x10000 && p < 0x7FFFFFFFFFFF; }

	private:
		HANDLE handle_ = nullptr;
		uint32_t pid_ = 0;
		std::string exe_;
		std::filesystem::path image_path_;
		uint64_t base_ = 0, size_ = 0;
		std::atomic<uint64_t> bytes_read_{0};
	};
}
