filament = {
	source = path.join(dependencies.basePath, "filament"),
}

function filament.import()
	filament.includes()
end

function filament.includes()
	externalincludedirs {
		path.join(filament.source, "include"),
	}
end

function filament.link()
	filter "configurations:Release"
		libdirs { path.join(filament.source, "lib/x86_64/mt") }
	filter "configurations:Debug"
		libdirs { path.join(filament.source, "lib/x86_64/mtd") }
	filter {}
	linkoptions { "/IGNORE:4099" }
	links {
		"filament", "backend", "bluevk", "bluegl", "filabridge", "filaflat", "utils", "geometry",
		"smol-v", "ibl", "ibl-lite", "filament-iblprefilter", "filament-generatePrefilterMipmap",
		"shaders", "zstd", "abseil", "perfetto",
		"opengl32", "gdi32", "user32",
	}
end

function filament.project()

end

table.insert(dependencies, filament)
