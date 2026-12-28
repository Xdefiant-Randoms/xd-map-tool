#include "app/capture_service.hpp"

#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>

#include "capture/capture_job.hpp"
#include "core/json.hpp"
#include "core/settings.hpp"

namespace map_tool::app::capture_service
{
	namespace
	{
		bridge::result ok(std::string body) { return {200, "application/json; charset=utf-8", std::move(body)}; }
		bridge::result fail(int status, const std::string& message) { return {status, "application/json; charset=utf-8", json::error(message)}; }

		std::filesystem::path exe_directory()
		{
			wchar_t buffer[MAX_PATH]{};
			const DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
			return std::filesystem::path(std::wstring(buffer, length)).parent_path();
		}

		std::filesystem::path tools_directory()
		{
			std::error_code ignored;
			for (auto dir = exe_directory(); !dir.empty(); dir = dir.parent_path())
			{
				if (std::filesystem::exists(dir / "tools" / "cw_capture" / "cw_mem.py", ignored))
				{
					return dir / "tools" / "cw_capture";
				}
				if (dir == dir.parent_path())
				{
					break;
				}
			}
			return {};
		}

		capture::settings_paths paths()
		{
			auto& s = settings::get();
			if (s.captures_root.empty())
			{
				s.captures_root = !s.pack_root.empty() ? s.pack_root : exe_directory() / "captures";
			}
			if (s.python_exe.empty())
			{
				s.python_exe = "python";
			}
			return {s.captures_root, s.greyhound_exe, s.python_exe, tools_directory()};
		}

		bridge::result info()
		{
			const auto p = paths();
			std::error_code ignored;
			rapidjson::StringBuffer buffer;
			json::writer w(buffer);
			w.StartObject();
			w.Key("games");
			w.StartArray();
			for (const auto& a : capture::adapters())
			{
				w.StartObject();
				json::field(w, "id", a.id);
				json::field(w, "name", a.name);
				json::field(w, "available", a.available);
				json::field(w, "exeHint", a.exe_hint);
				w.EndObject();
			}
			w.EndArray();
			json::field(w, "captures", p.captures.string());
			json::field(w, "names", (p.captures / "names").string());
			json::field(w, "greyhound", p.greyhound.string());
			json::field(w, "greyhoundFound", std::filesystem::exists(p.greyhound, ignored));
			json::field(w, "python", p.python.string());
			json::field(w, "tools", p.tools.string());
			json::field(w, "toolsFound", !p.tools.empty());
			w.EndObject();
			return ok(buffer.GetString());
		}

		bridge::result save_settings(const std::string& body)
		{
			rapidjson::Document doc;
			doc.Parse(body.c_str());
			auto& s = settings::get();
			if (const auto v = json::get_string(doc, "captures"); !v.empty())
			{
				s.captures_root = v;
			}
			if (const auto v = json::get_string(doc, "greyhound"); !v.empty())
			{
				s.greyhound_exe = v;
			}
			if (const auto v = json::get_string(doc, "python"); !v.empty())
			{
				s.python_exe = v;
			}
			settings::save();
			return info();
		}

		bridge::result processes()
		{
			rapidjson::StringBuffer buffer;
			json::writer w(buffer);
			w.StartArray();
			for (const auto& p : capture::list_processes())
			{
				w.StartObject();
				json::field(w, "pid", static_cast<int>(p.pid));
				json::field(w, "exe", p.exe);
				json::field(w, "title", p.title);
				json::field(w, "memoryMb", static_cast<int>(p.memory_mb));
				w.EndObject();
			}
			w.EndArray();
			return ok(buffer.GetString());
		}

		bridge::result check(const std::string& body)
		{
			rapidjson::Document doc;
			doc.Parse(body.c_str());
			const auto* adapter = capture::find_adapter(json::get_string(doc, "game"));
			const auto pid = doc.IsObject() && doc.HasMember("pid") && doc["pid"].IsUint() ? doc["pid"].GetUint() : 0u;
			if (!adapter || !pid)
			{
				return fail(400, "pick a game and a process first");
			}
			capture::game_process game;
			std::string error, game_map;
			const bool opened = game.open(pid, error);
			const bool loaded = opened && adapter->detect(game, game_map, error);
			rapidjson::StringBuffer buffer;
			json::writer w(buffer);
			w.StartObject();
			json::field(w, "ok", loaded);
			json::field(w, "gameMap", game_map);
			json::field(w, "exe", game.exe());
			json::field(w, "error", error);
			w.EndObject();
			return ok(buffer.GetString());
		}

		bridge::result start(const std::string& body)
		{
			rapidjson::Document doc;
			doc.Parse(body.c_str());
			const auto pid = doc.IsObject() && doc.HasMember("pid") && doc["pid"].IsUint() ? doc["pid"].GetUint() : 0u;
			std::string error;
			if (!capture::start(json::get_string(doc, "game"), json::get_string(doc, "map"), pid, paths(), error))
			{
				return fail(400, error);
			}
			settings::save();
			return ok(capture::status_json());
		}
	}

	bool handles(const std::string&, const std::string& path)
	{
		return path.rfind("/api/tool/capture/", 0) == 0;
	}

	bridge::result handle(const std::string& method, const std::string& path, const std::string& body)
	{
		const auto route = path.substr(std::string("/api/tool/capture/").size());
		if (route == "info" && method == "GET")
		{
			return info();
		}
		if (route == "settings" && method == "POST")
		{
			return save_settings(body);
		}
		if (route == "processes" && method == "GET")
		{
			return processes();
		}
		if (route == "check" && method == "POST")
		{
			return check(body);
		}
		if (route == "start" && method == "POST")
		{
			return start(body);
		}
		if (route == "cancel" && method == "POST")
		{
			capture::cancel();
			return ok(capture::status_json());
		}
		if (route == "status" && method == "GET")
		{
			return ok(capture::status_json());
		}
		return fail(404, "unknown capture route");
	}
}
