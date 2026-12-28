webview2 = {
	source = path.join(dependencies.basePath, "webview2"),
}

function webview2.import()
	libdirs {
		path.join(webview2.source, "x64"),
	}
	links { "WebView2LoaderStatic" }
	webview2.includes()
end

function webview2.includes()
	externalincludedirs {
		path.join(webview2.source, "include"),
	}
end

function webview2.project()

end

table.insert(dependencies, webview2)
