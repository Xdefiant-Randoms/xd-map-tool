#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "capture/game_process.hpp"

namespace map_tool::capture
{
	enum class step_state
	{
		pending,
		running,
		done,
		failed,
		skipped,
	};

	struct context
	{
		game_process* process = nullptr;
		std::filesystem::path out_dir;
		std::string map_name;
		std::string game_map;
		std::filesystem::path greyhound;
		std::filesystem::path python;
		std::filesystem::path tools;
		std::function<void(const std::string&)> log;
		const std::atomic<bool>* cancel = nullptr;

		int run(const std::vector<std::wstring>& args, const std::filesystem::path& cwd, const std::map<std::wstring, std::wstring>& env = {},
		        const std::filesystem::path& stdout_file = {});
	};

	struct step
	{
		std::string id;
		std::string title;
		std::string hint;
		bool optional = false;
		std::function<bool(context&, std::string& detail)> run;
	};

	struct game_adapter
	{
		std::string id;
		std::string name;
		std::string exe_hint;
		bool available = true;
		std::function<bool(game_process&, std::string& game_map, std::string& error)> detect;
		std::function<std::vector<step>()> steps;
	};

	const std::vector<game_adapter>& adapters();
	const game_adapter* find_adapter(const std::string& id);

	struct settings_paths
	{
		std::filesystem::path captures, greyhound, python, tools;
	};
	bool start(const std::string& game, const std::string& map_name, uint32_t pid, const settings_paths& paths, std::string& error);
	void cancel();
	std::string status_json();
}
