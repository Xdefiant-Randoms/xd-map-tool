#include "test_util.hpp"

#include <atomic>
#include <chrono>
#include <map>
#include <cstdlib>
#include <filesystem>
#include <string>

#include <windows.h>

#include "capture/capture_job.hpp"
#include "capture/t9/collision.hpp"
#include "capture/t9/map_data.hpp"
#include "capture/t9/models.hpp"

using namespace map_tool;

namespace
{
	std::string env(const char* name)
	{
		char* value = nullptr;
		size_t size = 0;
		std::string out;
		if (_dupenv_s(&value, &size, name) == 0 && value)
		{
			out = value;
		}
		std::free(value);
		return out;
	}
}

int capture::context::run(const std::vector<std::wstring>&, const std::filesystem::path&, const std::map<std::wstring, std::wstring>&, const std::filesystem::path&)
{
	return -1;
}

int main()
{
	const auto pid_text = env("XD_CW_LIVE_PID");
	const auto out_text = env("XD_CW_LIVE_OUT");
	if (pid_text.empty() || out_text.empty())
	{
		std::printf("cw_live_test: XD_CW_LIVE_PID / XD_CW_LIVE_OUT not set - skipped\n");
		return 0;
	}
	capture::game_process game;
	std::string error;
	if (!game.open(static_cast<uint32_t>(std::stoul(pid_text)), error))
	{
		std::printf("open: %s\n", error.c_str());
		return 1;
	}
	std::printf("attached to %s (%s), base 0x%llx\n", game.exe().c_str(), game.image_path().string().c_str(), static_cast<unsigned long long>(game.base()));
	std::atomic<bool> cancel{false};
	capture::context ctx;
	ctx.process = &game;
	ctx.out_dir = out_text;
	ctx.log = [](const std::string& line) { std::printf("  %s\n", line.c_str()); };
	ctx.cancel = &cancel;
	std::filesystem::create_directories(ctx.out_dir);

	capture::t9::asset_names names;
	names.load(ctx.out_dir.parent_path() / "names");
	capture::t9::xpak_set packs;
	const auto game_dir = env("XD_CW_GAME").empty() ? game.image_path().parent_path() : std::filesystem::path(env("XD_CW_GAME"));
	CHECK(packs.open(game_dir, error));

	const auto step = [&](const char* title, auto&& run) {
		const auto started = std::chrono::steady_clock::now();
		std::string detail;
		const bool ok = run(detail);
		std::printf("%s %s: %s (%.1f s)\n", ok ? "ok" : "FAILED", title, detail.c_str(),
		    std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
		CHECK(ok);
	};
	step("placements", [&](std::string& d) { return capture::t9::capture_placements(ctx, names, d); });
	step("splines", [&](std::string& d) { return capture::t9::capture_splines(ctx, d); });
	step("terrain", [&](std::string& d) { return capture::t9::capture_terrain(ctx, packs, names, d); });
	if (env("XD_CW_LIVE_SKIP_MODELS").empty())
	{
		step("models", [&](std::string& d) { return capture::t9::capture_models(ctx, packs, names, d); });
	}
	step("collision", [&](std::string& d) { return capture::t9::capture_collision(ctx, names, d); });
	std::printf("read %.1f MB from the game\n", game.bytes_read() / 1048576.0);
	return test::exit_code("cw_live_test");
}
