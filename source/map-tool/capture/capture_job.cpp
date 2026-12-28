#include "capture/capture_job.hpp"

#include <chrono>
#include <deque>
#include <fstream>
#include <mutex>
#include <thread>

#include <rapidjson/stringbuffer.h>

#include "core/json.hpp"
#include "core/log.hpp"

namespace map_tool::capture
{
	namespace t9
	{
		game_adapter adapter();
	}

	namespace
	{
		std::wstring quote(const std::wstring& arg)
		{
			if (!arg.empty() && arg.find_first_of(L" \t\"") == std::wstring::npos)
			{
				return arg;
			}
			std::wstring out = L"\"";
			for (size_t i = 0; i < arg.size(); ++i)
			{
				size_t backslashes = 0;
				while (i < arg.size() && arg[i] == L'\\')
				{
					++backslashes;
					++i;
				}
				if (i == arg.size())
				{
					out.append(backslashes * 2, L'\\');
					break;
				}
				if (arg[i] == L'"')
				{
					out.append(backslashes * 2 + 1, L'\\');
				}
				else
				{
					out.append(backslashes, L'\\');
				}
				out.push_back(arg[i]);
			}
			return out + L"\"";
		}

		std::string narrow(const std::wstring& text)
		{
			const int length = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
			std::string out(length, '\0');
			WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(), length, nullptr, nullptr);
			return out;
		}

		const char* state_name(const step_state s)
		{
			switch (s)
			{
			case step_state::running: return "running";
			case step_state::done: return "done";
			case step_state::failed: return "failed";
			case step_state::skipped: return "skipped";
			default: return "pending";
			}
		}

		struct step_status
		{
			std::string id, title, hint, detail;
			bool optional = false;
			step_state state = step_state::pending;
			double seconds = 0;
		};

		std::mutex mutex;
		std::string job_state = "idle";
		std::string job_game, job_map, job_game_map, job_error;
		std::filesystem::path job_dir;
		std::vector<step_status> job_steps;
		std::deque<std::string> job_log;
		std::atomic<bool> cancel_flag{false};
		std::thread worker;
		std::ofstream log_file;

		void append_log(const std::string& text)
		{
			std::lock_guard lock(mutex);
			size_t start = 0;
			while (start <= text.size())
			{
				const size_t end = text.find('\n', start);
				std::string line = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
				if (!line.empty() && line.back() == '\r')
				{
					line.pop_back();
				}
				if (!line.empty())
				{
					job_log.push_back(line);
					if (job_log.size() > 400)
					{
						job_log.pop_front();
					}
					if (log_file)
					{
						log_file << line << '\n';
						log_file.flush();
					}
				}
				if (end == std::string::npos)
				{
					break;
				}
				start = end + 1;
			}
		}

		void set_step(size_t index, step_state state, const std::string& detail, double seconds)
		{
			std::lock_guard lock(mutex);
			if (index < job_steps.size())
			{
				job_steps[index].state = state;
				job_steps[index].detail = detail;
				job_steps[index].seconds = seconds;
			}
		}
	}

	int context::run(const std::vector<std::wstring>& args, const std::filesystem::path& cwd, const std::map<std::wstring, std::wstring>& env,
	    const std::filesystem::path& stdout_file)
	{
		std::wstring command_line;
		for (const auto& arg : args)
		{
			command_line += (command_line.empty() ? L"" : L" ") + quote(arg);
		}
		if (log)
		{
			log("> " + narrow(command_line));
		}
		SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
		HANDLE read_end = nullptr, write_end = nullptr;
		if (!CreatePipe(&read_end, &write_end, &inherit, 0))
		{
			return -1;
		}
		SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);

		std::wstring block;
		{
			std::map<std::wstring, std::wstring> vars;
			if (wchar_t* current = GetEnvironmentStringsW())
			{
				for (const wchar_t* p = current; *p; p += wcslen(p) + 1)
				{
					const std::wstring entry(p);
					const size_t eq = entry.find(L'=', 1);
					if (eq != std::wstring::npos)
					{
						vars[entry.substr(0, eq)] = entry.substr(eq + 1);
					}
				}
				FreeEnvironmentStringsW(current);
			}
			vars[L"PYTHONIOENCODING"] = L"utf-8";
			vars[L"PYTHONUNBUFFERED"] = L"1";
			for (const auto& [key, value] : env)
			{
				vars[key] = value;
			}
			for (const auto& [key, value] : vars)
			{
				block += key + L"=" + value;
				block.push_back(L'\0');
			}
			block.push_back(L'\0');
		}

		STARTUPINFOW startup{};
		startup.cb = sizeof(startup);
		startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
		startup.wShowWindow = SW_HIDE;
		HANDLE file_out = nullptr;
		if (!stdout_file.empty())
		{
			file_out = CreateFileW(stdout_file.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		}
		startup.hStdOutput = file_out && file_out != INVALID_HANDLE_VALUE ? file_out : write_end;
		startup.hStdError = write_end;
		startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
		PROCESS_INFORMATION info{};
		std::wstring mutable_line = command_line;
		const BOOL started = CreateProcessW(nullptr, mutable_line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
		    block.data(), cwd.empty() ? nullptr : cwd.c_str(), &startup, &info);
		CloseHandle(write_end);
		if (file_out && file_out != INVALID_HANDLE_VALUE)
		{
			CloseHandle(file_out);
		}
		if (!started)
		{
			if (log)
			{
				log("could not start (error " + std::to_string(GetLastError()) + ")");
			}
			CloseHandle(read_end);
			return -1;
		}
		std::string pending;
		bool cancelled = false;
		for (;;)
		{
			DWORD available = 0;
			while (PeekNamedPipe(read_end, nullptr, 0, nullptr, &available, nullptr) && available)
			{
				char buffer[4096];
				DWORD got = 0;
				if (!ReadFile(read_end, buffer, std::min<DWORD>(available, sizeof(buffer)), &got, nullptr) || !got)
				{
					break;
				}
				pending.append(buffer, got);
				const size_t last = pending.rfind('\n');
				if (last != std::string::npos && log)
				{
					log(pending.substr(0, last));
					pending.erase(0, last + 1);
				}
			}
			if (WaitForSingleObject(info.hProcess, 100) == WAIT_OBJECT_0)
			{
				break;
			}
			if (cancel && *cancel)
			{
				TerminateProcess(info.hProcess, 1);
				cancelled = true;
				break;
			}
		}
		char buffer[4096];
		DWORD got = 0;
		while (ReadFile(read_end, buffer, sizeof(buffer), &got, nullptr) && got)
		{
			pending.append(buffer, got);
		}
		if (!pending.empty() && log)
		{
			log(pending);
		}
		DWORD code = 0;
		GetExitCodeProcess(info.hProcess, &code);
		CloseHandle(info.hProcess);
		CloseHandle(info.hThread);
		CloseHandle(read_end);
		if (log)
		{
			log(cancelled ? "cancelled" : "exit " + std::to_string(code));
		}
		return cancelled ? -2 : static_cast<int>(code);
	}

	const std::vector<game_adapter>& adapters()
	{
		static const std::vector<game_adapter> list = [] {
			std::vector<game_adapter> out;
			out.push_back(t9::adapter());
			for (const auto& [id, name] : {std::pair{"t8", "Call of Duty: Black Ops 4"}, std::pair{"iw8", "Call of Duty: Modern Warfare (2019)"},
			         std::pair{"t7", "Call of Duty: Black Ops III"}})
			{
				game_adapter planned;
				planned.id = id;
				planned.name = name;
				planned.available = false;
				out.push_back(planned);
			}
			return out;
		}();
		return list;
	}

	const game_adapter* find_adapter(const std::string& id)
	{
		for (const auto& a : adapters())
		{
			if (a.id == id && a.available)
			{
				return &a;
			}
		}
		return nullptr;
	}

	bool start(const std::string& game, const std::string& map_name, const uint32_t pid, const settings_paths& paths, std::string& error)
	{
		const auto* adapter = find_adapter(game);
		if (!adapter)
		{
			error = "unsupported game";
			return false;
		}
		if (map_name.empty() || map_name.find_first_of("\\/:*?\"<>|") != std::string::npos)
		{
			error = "the map name is used as a folder name: no \\ / : * ? \" < > |";
			return false;
		}
		{
			std::lock_guard lock(mutex);
			if (job_state == "running")
			{
				error = "a capture is already running";
				return false;
			}
		}
		if (worker.joinable())
		{
			worker.join();
		}
		auto process = std::make_shared<game_process>();
		if (!process->open(pid, error))
		{
			return false;
		}
		std::string game_map;
		if (!adapter->detect(*process, game_map, error))
		{
			return false;
		}
		const auto out_dir = paths.captures / map_name;
		std::error_code ignored;
		if (game == "t9" && std::filesystem::exists(out_dir, ignored) && !std::filesystem::is_empty(out_dir, ignored))
		{
			error = "Choose a new capture name: the destination already contains files. A clean capture cannot reuse old assets.";
			return false;
		}
		std::filesystem::create_directories(out_dir, ignored);
		if (ignored)
		{
			error = "Cannot create capture directory: " + ignored.message();
			return false;
		}
		const auto steps = adapter->steps();
		{
			std::lock_guard lock(mutex);
			job_state = "running";
			job_game = game;
			job_map = map_name;
			job_game_map = game_map;
			job_error.clear();
			job_dir = out_dir;
			job_log.clear();
			job_steps.clear();
			for (const auto& s : steps)
			{
				job_steps.push_back({s.id, s.title, s.hint, {}, s.optional, step_state::pending, 0});
			}
			log_file = std::ofstream(out_dir / "capture.log", std::ios::app);
		}
		cancel_flag = false;
		worker = std::thread([process, steps, out_dir, map_name, game_map, paths] {
			context ctx;
			ctx.process = process.get();
			ctx.out_dir = out_dir;
			ctx.map_name = map_name;
			ctx.game_map = game_map;
			ctx.greyhound = paths.greyhound;
			ctx.python = paths.python;
			ctx.tools = paths.tools;
			ctx.log = append_log;
			ctx.cancel = &cancel_flag;
			append_log("capture " + map_name + " (" + game_map + ") from " + process->exe() + " pid " + std::to_string(process->pid()));
			bool failed = false;
			for (size_t i = 0; i < steps.size(); ++i)
			{
				if (cancel_flag)
				{
					set_step(i, step_state::skipped, "cancelled", 0);
					continue;
				}
				if (!process->alive())
				{
					set_step(i, step_state::failed, "the game closed", 0);
					failed = true;
					continue;
				}
				set_step(i, step_state::running, "", 0);
				append_log("== " + steps[i].title);
				const auto started = std::chrono::steady_clock::now();
				std::string detail;
				bool ok = false;
				try
				{
					ok = steps[i].run(ctx, detail);
				}
				catch (const std::exception& e)
				{
					detail = e.what();
				}
				const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
				set_step(i, ok ? step_state::done : step_state::failed, detail, seconds);
				append_log((ok ? "ok: " : "FAILED: ") + steps[i].title + (detail.empty() ? "" : " - " + detail));
				if (!ok && !steps[i].optional)
				{
					failed = true;
				}
			}
			std::lock_guard lock(mutex);
			job_state = cancel_flag ? "cancelled" : failed ? "failed" : "done";
			log::info("capture {}: {}", map_name, job_state);
		});
		return true;
	}

	void cancel()
	{
		cancel_flag = true;
	}

	std::string status_json()
	{
		std::lock_guard lock(mutex);
		rapidjson::StringBuffer buffer;
		json::writer w(buffer);
		w.StartObject();
		json::field(w, "state", job_state);
		json::field(w, "game", job_game);
		json::field(w, "map", job_map);
		json::field(w, "gameMap", job_game_map);
		json::field(w, "folder", job_dir.string());
		json::field(w, "error", job_error);
		w.Key("steps");
		w.StartArray();
		for (const auto& s : job_steps)
		{
			w.StartObject();
			json::field(w, "id", s.id);
			json::field(w, "title", s.title);
			json::field(w, "hint", s.hint);
			json::field(w, "detail", s.detail);
			json::field(w, "optional", s.optional);
			json::field(w, "state", std::string_view(state_name(s.state)));
			json::field(w, "seconds", s.seconds);
			w.EndObject();
		}
		w.EndArray();
		w.Key("log");
		w.StartArray();
		for (const auto& line : job_log)
		{
			w.String(line.c_str(), static_cast<rapidjson::SizeType>(line.size()));
		}
		w.EndArray();
		w.EndObject();
		return buffer.GetString();
	}
}
