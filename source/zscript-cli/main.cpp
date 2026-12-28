#include "zscript/compiler.hpp"
#include "zscript/content.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace
{
	std::vector<uint8_t> read(const std::filesystem::path& path)
	{
		const auto size = std::filesystem::file_size(path);
		if (size > 16 * 1024 * 1024)
		{
			throw std::runtime_error("input exceeds 16 MiB");
		}
		std::ifstream stream(path, std::ios::binary);
		if (!stream)
		{
			throw std::runtime_error("cannot open input: " + path.string());
		}
		std::vector<uint8_t> bytes(static_cast<size_t>(size));
		if (!stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size)))
		{
			throw std::runtime_error("cannot read input");
		}
		return bytes;
	}

	void write(const std::filesystem::path& path, std::span<const uint8_t> bytes)
	{
		std::ofstream stream(path, std::ios::binary | std::ios::trunc);
		if (!stream ||
		    !stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
		{
			throw std::runtime_error("cannot write output: " + path.string());
		}
	}
}

int main(int argc, char** argv)
{
	try
	{
		if (argc < 3)
		{
			std::cerr << "Usage: zscript check <source.zs> | build <source.zs> <module.zsc> | disasm <module.zsc> | "
			             "convert-gsc <source.gsc> <source.zs>\n";
			return 2;
		}
		const std::string command = argv[1];
		const auto bytes = read(argv[2]);
		if (command == "disasm")
		{
			zscript::module program;
			std::string error;
			if (!zscript::decode(bytes, program, error))
			{
				throw std::runtime_error(error);
			}
			std::cout << zscript::disassemble(program);
			return 0;
		}
		if (command != "check" && command != "build" && command != "convert-gsc")
		{
			throw std::runtime_error("unknown command");
		}
		if (command != "check" && argc != 4)
		{
			throw std::runtime_error("output path required");
		}
		const zscript::source_file source{argv[2], std::string(bytes.begin(), bytes.end())};
		const auto imports = zscript::zombie_native_imports();
		const auto result = command == "convert-gsc" ? zscript::convert_gsc(source, imports)
		                                             : zscript::compile(std::span(&source, 1), imports);
		for (const auto& d : result.diagnostics)
		{
			std::cerr << d.location.file << ":" << d.location.line << ":" << d.location.column << ": " << d.message
			          << "\n";
		}
		if (!result.diagnostics.empty())
		{
			return 1;
		}
		if (command == "build")
		{
			write(argv[3], zscript::encode(result.program));
		}
		if (command == "convert-gsc")
		{
			write(argv[3], std::span(reinterpret_cast<const uint8_t*>(result.converted_source.data()),
			                         result.converted_source.size()));
		}
		return 0;
	}
	catch (const std::exception& e)
	{
		std::cerr << e.what() << "\n";
		return 1;
	}
}
