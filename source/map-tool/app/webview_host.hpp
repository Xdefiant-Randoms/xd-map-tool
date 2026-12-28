#pragma once
#include <filesystem>
#include <functional>
#include <string>

#include <windows.h>
#include <wrl/client.h>
#include <WebView2.h>

namespace map_tool::app
{
	class webview_host
	{
	public:
		struct options
		{
			std::wstring ui_directory;
			bool dev_tools = false;
			int debug_port = 0;
		};

		using command_handler = std::function<void(const std::string& command)>;

		bool create(HWND parent, const options& settings, command_handler on_command, std::function<void()> on_ready);
		void resize(const RECT& client);
		void push(const std::string& event, const std::string& json);
		bool ready() const { return controller_ != nullptr; }
		void close();

		static constexpr UINT k_run_on_ui_thread = WM_APP + 1;
		static void run_posted(LPARAM lparam);

	private:
		HRESULT on_resource_requested(ICoreWebView2WebResourceRequestedEventArgs* args);
		HRESULT on_message(ICoreWebView2WebMessageReceivedEventArgs* args);
		void answer_api(ICoreWebView2WebResourceRequestedEventArgs* args, const std::string& method, const std::string& path,
		                const std::string& query, const std::string& body);
		void write_response(ICoreWebView2WebResourceRequestedEventArgs* args, int status, const std::string& content_type,
		                    const std::string& body);

		Microsoft::WRL::ComPtr<ICoreWebView2Controller> controller_;
		Microsoft::WRL::ComPtr<ICoreWebView2> webview_;
		Microsoft::WRL::ComPtr<ICoreWebView2Environment> environment_;
		command_handler on_command_;
		options options_;
		HWND parent_ = nullptr;
	};
}
