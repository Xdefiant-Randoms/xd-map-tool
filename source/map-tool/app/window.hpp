#pragma once
#include <cstdint>
#include <string>

#include "app/webview_host.hpp"
#include "render/native_view.hpp"

namespace map_tool::app
{
	class window
	{
	public:
		struct options
		{
			std::wstring ui_directory;
			bool dev_tools = false;
			int debug_port = 0;
		};

		bool create(HINSTANCE instance, const options& settings);
		int run();
		HWND handle() const { return handle_; }

	private:
		static LRESULT CALLBACK proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
		LRESULT handle_message(UINT message, WPARAM wparam, LPARAM lparam);
		void on_command(const std::string& command);
		void push_logs();

		void on_native_command(const std::string& command);

		HWND handle_ = nullptr;
		webview_host view_;
		render::native_view native_;
		options options_;
		uint64_t last_log_seq_ = 0;
		bool maximized_ = false;
	};
}
