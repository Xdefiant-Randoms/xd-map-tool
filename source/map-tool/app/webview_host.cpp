#include "app/webview_host.hpp"

#include <algorithm>
#include <fstream>
#include <optional>
#include <span>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <vector>

#include <shlwapi.h>
#include <WebView2EnvironmentOptions.h>
#include <wrl/event.h>

#include "app/bridge.hpp"
#include "core/json.hpp"
#include "core/log.hpp"
#include "core/settings.hpp"

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace map_tool::app
{
	namespace
	{
		constexpr const wchar_t* k_origin = L"https://maptool.xdi/";
		constexpr int k_index_resource = 999;

		std::wstring widen(const std::string& text)
		{
			if (text.empty())
			{
				return {};
			}
			const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
			std::wstring out(size, L'\0');
			MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
			return out;
		}

		std::string narrow(const std::wstring& text)
		{
			if (text.empty())
			{
				return {};
			}
			const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
			std::string out(size, '\0');
			WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
			return out;
		}

		std::string content_type_for(const std::string& relative_path)
		{
			const auto dot = relative_path.find_last_of('.');
			if (dot == std::string::npos)
			{
				return "application/octet-stream";
			}
			std::string extension;
			for (const char c : relative_path.substr(dot + 1))
			{
				extension.push_back(static_cast<char>(tolower(static_cast<unsigned char>(c))));
			}
			static const std::unordered_map<std::string, std::string> types = {
			    {"html", "text/html; charset=utf-8"}, {"css", "text/css; charset=utf-8"},
			    {"js", "text/javascript; charset=utf-8"}, {"json", "application/json; charset=utf-8"},
			    {"svg", "image/svg+xml"}, {"png", "image/png"}, {"jpg", "image/jpeg"}, {"jpeg", "image/jpeg"},
			    {"webp", "image/webp"}, {"woff2", "font/woff2"}, {"ttf", "font/ttf"}, {"otf", "font/otf"},
			    {"glb", "model/gltf-binary"},
			};
			const auto found = types.find(extension);
			return found == types.end() ? "application/octet-stream" : found->second;
		}

		std::string path_from_uri(const std::wstring& uri, std::string& out_query)
		{
			const std::wstring prefix = k_origin;
			if (uri.rfind(prefix, 0) != 0)
			{
				return {};
			}
			auto relative = narrow(uri.substr(prefix.size()));
			if (const auto hash = relative.find('#'); hash != std::string::npos)
			{
				relative.erase(hash);
			}
			if (const auto question = relative.find('?'); question != std::string::npos)
			{
				out_query = relative.substr(question + 1);
				relative.erase(question);
			}
			if (relative.empty())
			{
				relative = "index.html";
			}
			if (relative.find("..") != std::string::npos || relative.find(':') != std::string::npos)
			{
				return {};
			}
			std::string decoded;
			for (size_t i = 0; i < relative.size(); ++i)
			{
				if (relative[i] == '%' && i + 2 < relative.size())
				{
					decoded.push_back(static_cast<char>(std::stoi(relative.substr(i + 1, 2), nullptr, 16)));
					i += 2;
				}
				else
				{
					decoded.push_back(relative[i]);
				}
			}
			return decoded;
		}

		std::optional<std::string> read_file(const std::filesystem::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			if (!stream.is_open())
			{
				return std::nullopt;
			}
			std::ostringstream buffer;
			buffer << stream.rdbuf();
			return buffer.str();
		}

		std::span<const uint8_t> raw_resource(const int id)
		{
			const HMODULE self = GetModuleHandleW(nullptr);
			const HRSRC found = FindResourceW(self, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10) );
			if (!found)
			{
				return {};
			}
			const DWORD size = SizeofResource(self, found);
			const HGLOBAL loaded = LoadResource(self, found);
			const auto* data = loaded ? static_cast<const uint8_t*>(LockResource(loaded)) : nullptr;
			return data && size ? std::span<const uint8_t>{data, size} : std::span<const uint8_t>{};
		}

		const std::unordered_map<std::string, int>& embedded_index()
		{
			static const std::unordered_map<std::string, int> index = []
			{
				std::unordered_map<std::string, int> out;
				const auto raw = raw_resource(k_index_resource);
				std::istringstream stream(std::string(reinterpret_cast<const char*>(raw.data()), raw.size()));
				std::string line;
				while (std::getline(stream, line))
				{
					if (!line.empty() && line.back() == '\r')
					{
						line.pop_back();
					}
					const auto space = line.find(' ');
					if (space == std::string::npos)
					{
						continue;
					}
					auto relative = line.substr(space + 1);
					std::replace(relative.begin(), relative.end(), '\\', '/');
					out.emplace(std::move(relative), atoi(line.substr(0, space).c_str()));
				}
				return out;
			}();
			return index;
		}

		std::optional<std::string> read_embedded(const std::string& relative)
		{
			const auto& index = embedded_index();
			const auto found = index.find(relative);
			if (found == index.end())
			{
				return std::nullopt;
			}
			const auto bytes = raw_resource(found->second);
			return bytes.empty() ? std::nullopt : std::optional<std::string>(std::string(bytes.begin(), bytes.end()));
		}
	}

	bool webview_host::create(const HWND parent, const options& settings, command_handler on_command, std::function<void()> on_ready)
	{
		options_ = settings;
		on_command_ = std::move(on_command);
		parent_ = parent;

		auto environment_options = Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
		std::wstring arguments = L"--disable-features=msWebOOUI,msPdfOOUI,msSmartScreenProtection --disable-backgrounding-occluded-windows";
		if (options_.debug_port > 0)
		{
			arguments += L" --remote-debugging-port=" + std::to_wstring(options_.debug_port);
		}
		environment_options->put_AdditionalBrowserArguments(arguments.c_str());

		const auto hr = CreateCoreWebView2EnvironmentWithOptions(nullptr, L"webview2", environment_options.Get(),
		    Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
		        [this, parent, on_ready](const HRESULT result, ICoreWebView2Environment* environment) -> HRESULT
		        {
			        if (FAILED(result) || !environment)
			        {
				        log::error("WebView2 environment failed (0x{:08X})", static_cast<uint32_t>(result));
				        return result;
			        }
			        environment_ = environment;
			        return environment->CreateCoreWebView2Controller(parent,
			            Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
			                [this, parent, on_ready](const HRESULT controller_result, ICoreWebView2Controller* controller) -> HRESULT
			                {
				                if (FAILED(controller_result) || !controller)
				                {
					                log::error("WebView2 controller failed (0x{:08X})", static_cast<uint32_t>(controller_result));
					                return controller_result;
				                }
				                controller_ = controller;
				                controller_->get_CoreWebView2(&webview_);

				                ComPtr<ICoreWebView2Settings> page_settings;
				                if (SUCCEEDED(webview_->get_Settings(&page_settings)))
				                {
					                page_settings->put_AreDefaultContextMenusEnabled(options_.dev_tools);
					                page_settings->put_AreDevToolsEnabled(options_.dev_tools);
					                page_settings->put_IsStatusBarEnabled(FALSE);
					                page_settings->put_IsZoomControlEnabled(FALSE);
					                ComPtr<ICoreWebView2Settings9> region_settings;
					                if (SUCCEEDED(page_settings.As(&region_settings)) && region_settings)
					                {
						                region_settings->put_IsNonClientRegionSupportEnabled(TRUE);
					                }
				                }

				                webview_->AddWebResourceRequestedFilter((std::wstring(k_origin) + L"*").c_str(), COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
				                EventRegistrationToken token{};
				                webview_->add_WebResourceRequested(
				                    Callback<ICoreWebView2WebResourceRequestedEventHandler>(
				                        [this](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) { return on_resource_requested(args); })
				                        .Get(),
				                    &token);
				                webview_->add_WebMessageReceived(
				                    Callback<ICoreWebView2WebMessageReceivedEventHandler>(
				                        [this](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) { return on_message(args); })
				                        .Get(),
				                    &token);
				                webview_->add_NewWindowRequested(
				                    Callback<ICoreWebView2NewWindowRequestedEventHandler>(
				                        [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT
				                        {
					                        args->put_Handled(TRUE);
					                        return S_OK;
				                        })
				                        .Get(),
				                    &token);

				                RECT client{};
				                GetClientRect(parent, &client);
				                controller_->put_Bounds(client);
				                controller_->put_IsVisible(TRUE);
				                webview_->Navigate((std::wstring(k_origin) + L"index.html").c_str());
				                if (on_ready)
				                {
					                on_ready();
				                }
				                return S_OK;
			                })
			                .Get());
		        })
		        .Get());

		if (FAILED(hr))
		{
			log::error("CreateCoreWebView2EnvironmentWithOptions failed (0x{:08X})", static_cast<uint32_t>(hr));
			return false;
		}
		return true;
	}

	void webview_host::write_response(ICoreWebView2WebResourceRequestedEventArgs* args, const int status,
	                                  const std::string& content_type, const std::string& body)
	{
		if (!environment_)
		{
			return;
		}
		ComPtr<IStream> stream;
		stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(body.data()), static_cast<UINT>(body.size())));
		const std::wstring headers = L"Content-Type: " + widen(content_type) +
		    L"\r\nCache-Control: no-cache\r\n"
		    L"Content-Security-Policy: default-src 'none'; img-src 'self' data: blob:; style-src 'self' 'unsafe-inline'; "
		    L"font-src 'self'; script-src 'self' 'wasm-unsafe-eval'; connect-src 'self' blob: data:; worker-src 'self' blob:; "
		    L"form-action 'none'; base-uri 'none'\r\n";
		const std::wstring reason = status == 200 ? L"OK" : status == 404 ? L"Not Found" : status == 400 ? L"Bad Request" : L"Error";
		ComPtr<ICoreWebView2WebResourceResponse> response;
		if (SUCCEEDED(environment_->CreateWebResourceResponse(stream.Get(), status, reason.c_str(), headers.c_str(), &response)))
		{
			args->put_Response(response.Get());
		}
	}

	void webview_host::answer_api(ICoreWebView2WebResourceRequestedEventArgs* args, const std::string& method,
	                              const std::string& path, const std::string& query, const std::string& body)
	{
		if (!bridge::is_async(method, path))
		{
			const auto result = bridge::handle(method, path, query, body);
			write_response(args, result.status, result.content_type, result.body);
			return;
		}

		ComPtr<ICoreWebView2WebResourceRequestedEventArgs> held_args(args);
		ComPtr<ICoreWebView2Deferral> deferral;
		if (FAILED(args->GetDeferral(&deferral)))
		{
			return;
		}
		std::thread(
		    [this, held_args = std::move(held_args), deferral = std::move(deferral), method, path, query, body]() mutable
		    {
			    auto result = bridge::handle(method, path, query, body);
			    auto* finish = new std::function<void()>(
			        [this, held_args = std::move(held_args), deferral = std::move(deferral), result = std::move(result)]()
			        {
				        write_response(held_args.Get(), result.status, result.content_type, result.body);
				        deferral->Complete();
			        });
			    if (!PostMessageW(parent_, k_run_on_ui_thread, 0, reinterpret_cast<LPARAM>(finish)))
			    {
				    log::warn("{} finished after the window closed; response dropped", path);
			    }
		    })
		    .detach();
	}

	void webview_host::run_posted(const LPARAM lparam)
	{
		auto* finish = reinterpret_cast<std::function<void()>*>(lparam);
		(*finish)();
		delete finish;
	}

	HRESULT webview_host::on_resource_requested(ICoreWebView2WebResourceRequestedEventArgs* args)
	{
		ComPtr<ICoreWebView2WebResourceRequest> request;
		if (FAILED(args->get_Request(&request)))
		{
			return S_OK;
		}
		LPWSTR raw_uri = nullptr;
		if (FAILED(request->get_Uri(&raw_uri)) || !raw_uri)
		{
			return S_OK;
		}
		const std::wstring uri(raw_uri);
		CoTaskMemFree(raw_uri);

		LPWSTR raw_method = nullptr;
		request->get_Method(&raw_method);
		const std::string method = raw_method ? narrow(raw_method) : "GET";
		if (raw_method)
		{
			CoTaskMemFree(raw_method);
		}

		std::string query;
		const auto relative = path_from_uri(uri, query);

		if (relative.rfind("api/", 0) == 0)
		{
			std::string body;
			ComPtr<IStream> body_stream;
			if (SUCCEEDED(request->get_Content(&body_stream)) && body_stream)
			{
				char buffer[4096];
				ULONG read = 0;
				while (SUCCEEDED(body_stream->Read(buffer, sizeof(buffer), &read)) && read > 0)
				{
					body.append(buffer, read);
				}
			}
			answer_api(args, method, "/" + relative, query, body);
			return S_OK;
		}

		const auto serve_disk = [&](const std::filesystem::path& file)
		{
			std::error_code error;
			if (!std::filesystem::is_regular_file(file, error))
			{
				write_response(args, 404, "text/plain; charset=utf-8", "not found");
				return;
			}
			if (method == "HEAD")
			{
				write_response(args, 200, content_type_for(relative), {});
				return;
			}
			const auto data = read_file(file);
			write_response(args, data ? 200 : 404, content_type_for(relative), data.value_or(std::string{}));
		};
		if (relative.rfind("assets/scene/", 0) == 0)
		{
			serve_disk(settings::scene_dir() / std::filesystem::path(relative.substr(13)));
			return S_OK;
		}
		if (relative.rfind("assets/atlas/", 0) == 0)
		{
			serve_disk(settings::atlas_dir() / std::filesystem::path(relative.substr(13)));
			return S_OK;
		}

		if (!relative.empty() && !options_.ui_directory.empty())
		{
			const auto file = std::filesystem::path(options_.ui_directory) / L"source" / L"map-tool" / L"ui" / widen(relative);
			if (const auto data = read_file(file))
			{
				write_response(args, 200, content_type_for(relative), *data);
				return S_OK;
			}
		}
		if (!relative.empty())
		{
			if (const auto data = read_embedded(relative))
			{
				write_response(args, 200, content_type_for(relative), *data);
				return S_OK;
			}
		}
		write_response(args, 404, "text/plain", "not found");
		log::debug("ui 404: {}", relative);
		return S_OK;
	}

	HRESULT webview_host::on_message(ICoreWebView2WebMessageReceivedEventArgs* args)
	{
		LPWSTR raw_source = nullptr;
		if (SUCCEEDED(args->get_Source(&raw_source)) && raw_source)
		{
			const std::wstring source(raw_source);
			CoTaskMemFree(raw_source);
			if (source.rfind(k_origin, 0) != 0)
			{
				return S_OK;
			}
		}
		LPWSTR raw_message = nullptr;
		if (FAILED(args->TryGetWebMessageAsString(&raw_message)) || !raw_message)
		{
			return S_OK;
		}
		const auto message = narrow(raw_message);
		CoTaskMemFree(raw_message);

		rapidjson::Document doc;
		doc.Parse(message.data(), message.size());
		const auto action = json::get_string(doc, "action");
		if (!action.empty() && on_command_)
		{
			on_command_(action);
		}
		return S_OK;
	}

	void webview_host::resize(const RECT& client)
	{
		if (controller_)
		{
			controller_->put_Bounds(client);
		}
	}

	void webview_host::push(const std::string& event, const std::string& json_body)
	{
		if (!webview_)
		{
			return;
		}
		std::string message = "{\"event\":\"" + event + "\",\"data\":" + (json_body.empty() ? "null" : json_body) + "}";
		webview_->PostWebMessageAsString(widen(message).c_str());
	}

	void webview_host::close()
	{
		if (controller_)
		{
			controller_->Close();
		}
		controller_.Reset();
		webview_.Reset();
		environment_.Reset();
	}
}
