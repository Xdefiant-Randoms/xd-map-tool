#include "app/window.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <vector>

#include <dwmapi.h>
#include <shellapi.h>

#include "app/bridge.hpp"
#include "core/log.hpp"
#include "resource.hpp"

namespace map_tool::app
{
	namespace
	{
		constexpr const wchar_t* k_class_name = L"XdMapToolWindow";
		constexpr UINT_PTR k_tick_timer = 1;
		constexpr int k_width = 1500;
		constexpr int k_height = 900;
	}

	bool window::create(const HINSTANCE instance, const options& settings)
	{
		options_ = settings;

		WNDCLASSEXW description{};
		description.cbSize = sizeof(description);
		description.lpfnWndProc = &window::proc;
		description.hInstance = instance;
		description.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512) );
		description.hbrBackground = CreateSolidBrush(RGB(0x0b, 0x0c, 0x0f));
		description.lpszClassName = k_class_name;
		description.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP_ICON));
		description.hIconSm = description.hIcon;
		RegisterClassExW(&description);

		const double scale = GetDpiForSystem() / 96.0;
		RECT work{};
		SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
		const int available_w = work.right - work.left;
		const int available_h = work.bottom - work.top;
		const int width = std::min(static_cast<int>(k_width * scale), available_w - 40);
		const int height = std::min(static_cast<int>(k_height * scale), available_h - 40);

		handle_ = CreateWindowExW(0, k_class_name, L"XDefiant Map Tool",
		    WS_POPUP | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_CLIPCHILDREN,
		    work.left + (available_w - width) / 2, work.top + (available_h - height) / 2, width, height, nullptr, nullptr,
		    instance, this);
		if (!handle_)
		{
			log::error("CreateWindowEx failed ({})", GetLastError());
			return false;
		}

		const COLORREF border = 0xFFFFFFFE;
		DwmSetWindowAttribute(handle_, 34 , &border, sizeof(border));
		const DWORD corner = 2;
		DwmSetWindowAttribute(handle_, 33 , &corner, sizeof(corner));
		const MARGINS margins{1, 1, 1, 1};
		DwmExtendFrameIntoClientArea(handle_, &margins);
		SetWindowPos(handle_, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);

		bridge::init(handle_);

		webview_host::options view_options;
		view_options.ui_directory = options_.ui_directory;
		view_options.dev_tools = options_.dev_tools;
		view_options.debug_port = options_.debug_port;
		const bool created = view_.create(handle_, view_options, [this](const std::string& command) { on_command(command); },
		    [this]
		    {
			    ShowWindow(handle_, SW_SHOW);
			    SetForegroundWindow(handle_);
		    });
		if (!created)
		{
			MessageBoxW(nullptr,
			    L"The map tool needs the Microsoft Edge WebView2 runtime, which could not be started.\n\n"
			    L"Windows 11 includes it; on other systems install the Evergreen WebView2 Runtime.",
			    L"XDefiant Map Tool", MB_ICONERROR | MB_OK);
			return false;
		}
		if (!native_.create(handle_))
		{
			log::warn("native viewport unavailable; the page keeps its WebGL view");
		}
		SetTimer(handle_, k_tick_timer, 500, nullptr);
		return true;
	}

	void window::on_command(const std::string& command)
	{
		if (command == "window.minimize")
		{
			ShowWindow(handle_, SW_MINIMIZE);
		}
		else if (command == "window.maximize")
		{
			maximized_ = !maximized_;
			ShowWindow(handle_, maximized_ ? SW_MAXIMIZE : SW_RESTORE);
		}
		else if (command == "window.close")
		{
			PostMessageW(handle_, WM_CLOSE, 0, 0);
		}
		else if (command == "shell.open-export")
		{
			wchar_t buffer[MAX_PATH]{};
			const DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
			const auto folder = std::filesystem::path(std::wstring(buffer, length)).parent_path() / L"export";
			std::error_code ignored;
			std::filesystem::create_directories(folder, ignored);
			ShellExecuteW(handle_, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
		}
		else if (command.rfind("native.", 0) == 0)
		{
			on_native_command(command);
		}
		else if (command.rfind("js.error:", 0) == 0)
		{
			log::error("ui: {}", command.substr(9));
		}
	}

	void window::on_native_command(const std::string& command)
	{
		const auto colon = command.find(':');
		const std::string name = command.substr(7, colon == std::string::npos ? std::string::npos : colon - 7);
		std::vector<double> values;
		if (colon != std::string::npos)
		{
			const char* p = command.c_str() + colon + 1;
			char* end = nullptr;
			for (double v = std::strtod(p, &end); end != p; v = std::strtod(p, &end))
			{
				values.push_back(v);
				p = *end == ',' ? end + 1 : end;
			}
		}
		if (name == "rect" && values.size() >= 4)
		{
			native_.set_rect(static_cast<int>(values[0]), static_cast<int>(values[1]), static_cast<int>(values[2]), static_cast<int>(values[3]));
		}
		else if (name == "show" && !values.empty())
		{
			const bool show = values[0] != 0;
			if (show)
			{
				native_.load(bridge::scene_snapshot());
			}
			native_.set_visible(show);
		}
		else if (name == "load")
		{
			native_.load(bridge::scene_snapshot());
		}
		else if (name == "camera" && values.size() >= 6)
		{
			native_.set_camera(values.data(), values.data() + 3);
		}
		else if (name == "light" && values.size() >= 8)
		{
			render::lighting light;
			light.sun_azimuth = values[0];
			light.sun_elevation = values[1];
			light.sun_intensity = values[2];
			light.sun_color[0] = values[3];
			light.sun_color[1] = values[4];
			light.sun_color[2] = values[5];
			light.ambient = values[6];
			light.exposure = values[7];
			light.fog_density = values.size() > 8 ? values[8] : 0;
			native_.set_lighting(light);
		}
		else if (name == "detail" && !values.empty())
		{
			native_.set_detail(values[0]);
		}
	}

	void window::push_logs()
	{
		if (!view_.ready())
		{
			return;
		}
		uint64_t last = last_log_seq_;
		const auto json = bridge::logs_since_json(last_log_seq_, last);
		if (last != last_log_seq_)
		{
			view_.push("logs", json);
			last_log_seq_ = last;
		}
	}

	LRESULT CALLBACK window::proc(const HWND handle, const UINT message, const WPARAM wparam, const LPARAM lparam)
	{
		if (message == WM_NCCREATE)
		{
			auto* self = static_cast<window*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
			self->handle_ = handle;
			SetWindowLongPtrW(handle, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
		}
		auto* self = reinterpret_cast<window*>(GetWindowLongPtrW(handle, GWLP_USERDATA));
		return self ? self->handle_message(message, wparam, lparam) : DefWindowProcW(handle, message, wparam, lparam);
	}

	LRESULT window::handle_message(const UINT message, const WPARAM wparam, const LPARAM lparam)
	{
		switch (message)
		{
		case WM_NCCALCSIZE:
			if (wparam)
			{
				return 0;
			}
			break;
		case WM_SIZE:
		{
			RECT client{};
			GetClientRect(handle_, &client);
			view_.resize(client);
			return 0;
		}
		case WM_GETMINMAXINFO:
		{
			auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
			info->ptMinTrackSize.x = 1000;
			info->ptMinTrackSize.y = 640;
			return 0;
		}
		case WM_ERASEBKGND:
			return 1;
		case webview_host::k_run_on_ui_thread:
			webview_host::run_posted(lparam);
			return 0;
		case WM_TIMER:
			if (wparam == k_tick_timer)
			{
				push_logs();
			}
			return 0;
		case WM_CLOSE:
			native_.destroy();
			view_.close();
			DestroyWindow(handle_);
			return 0;
		case WM_DESTROY:
			KillTimer(handle_, k_tick_timer);
			PostQuitMessage(0);
			return 0;
		default:
			break;
		}
		return DefWindowProcW(handle_, message, wparam, lparam);
	}

	int window::run()
	{
		MSG message{};
		while (GetMessageW(&message, nullptr, 0, 0) > 0)
		{
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
		return static_cast<int>(message.wParam);
	}
}
