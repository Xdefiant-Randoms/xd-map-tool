bcdec = {
	source = path.join(dependencies.basePath, "bcdec"),
}

-- bcdec (github.com/iOrange/bcdec), a single-header BC1-BC7 block decoder
-- under MIT / Unlicense (deps/bcdec/LICENSE). The Capture page decodes the
-- game's streamed textures with it (capture/t9/images.cpp holds the one
-- BCDEC_IMPLEMENTATION).

function bcdec.import()
	externalincludedirs {
		bcdec.source,
	}
end

function bcdec.project()

end

table.insert(dependencies, bcdec)
