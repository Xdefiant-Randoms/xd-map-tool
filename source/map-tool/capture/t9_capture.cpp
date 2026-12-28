#include <format>
#include <fstream>
#include <memory>
#include <mutex>
#include <set>
#include <unordered_map>

#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>

#include "capture/capture_job.hpp"
#include "capture/t9/assets.hpp"
#include "capture/t9/collision.hpp"
#include "capture/t9/map_data.hpp"
#include "capture/t9/models.hpp"
#include "capture/t9/xpak.hpp"
#include "core/json.hpp"

#ifdef GetObject
#undef GetObject
#endif

namespace map_tool::capture::t9
{
	namespace
	{
		constexpr uint32_t k_gfx_map_pool = 0x1B;
		constexpr uint32_t k_gfx_map_size = 7976;
		constexpr uint64_t k_name_mask = 0x0FFFFFFFFFFFFFFFull;
		constexpr const char* k_exe = "BlackOpsColdWar.exe";

		constexpr size_t h_name = 0x08, h_surface_count = 0x10, h_draw = 0xD0, h_static_surfaces = 0x1BC, h_surfaces = 0x3B0;
		constexpr size_t h_models = 0x178, h_sorted = 0x388, h_sortkeys = 0x420, h_xmodels = 0x400, h_decals = 0x578;
		constexpr size_t d_vertex_count = 0x10, d_positions = 0x18, d_positions_gpu = 0x20, d_vertex_data = 0x38, d_vertex_data_gpu = 0x40;
		constexpr size_t d_index_count = 0x58, d_indices = 0x60, d_indices_gpu = 0x68;
		constexpr size_t k_surface_stride = 96, k_surface_material = 0x48, k_decal_stride = 216;
		constexpr size_t k_material_read = 344, k_image_entry = 24;

		struct world_map
		{
			uint64_t address = 0;
			std::vector<uint8_t> header;
		};

		bool find_gfx_map(game_process& game, world_map& out, std::string& error)
		{
			const uint64_t descriptor = game.base() + k_pool_table_rva + k_gfx_map_pool * 0x20;
			const auto d = game.read_bytes(descriptor, 32);
			if (d.size() != 32)
			{
				error = "cannot read the asset pool table - is this Black Ops Cold War?";
				return false;
			}
			const uint64_t pool = at<uint64_t>(d, 0), free_head = at<uint64_t>(d, 24);
			const uint32_t item_size = at<uint32_t>(d, 8), capacity = at<uint32_t>(d, 12);
			if (item_size != k_gfx_map_size || capacity == 0 || capacity > 64)
			{
				error = "this Cold War build is not supported yet (the asset pool table moved)";
				return false;
			}
			std::set<uint64_t> free;
			for (uint64_t node = free_head; node >= pool && node < pool + uint64_t(capacity) * item_size && free.size() <= capacity;)
			{
				free.insert(node);
				node = game.u64(node).value_or(0);
			}
			for (uint32_t slot = 0; slot < capacity; ++slot)
			{
				const uint64_t address = pool + uint64_t(slot) * item_size;
				if (!free.count(address))
				{
					out.address = address;
					out.header = game.read_bytes(address, item_size);
					return out.header.size() == item_size;
				}
			}
			error = "no map is loaded - load into the map (a private match keeps it up)";
			return false;
		}

		bool detect(game_process& game, std::string& game_map, std::string& error)
		{
			world_map map;
			if (!find_gfx_map(game, map, error))
			{
				return false;
			}
			game_map = read_string(game, at<uint64_t>(map.header, h_name));
			if (game_map.empty())
			{
				error = "a map asset is loaded but has no name yet - wait until you are in the match";
				return false;
			}
			return true;
		}

		bool write_file(const std::filesystem::path& file, const std::vector<uint8_t>& bytes)
		{
			std::ofstream stream(file, std::ios::binary);
			stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
			return static_cast<bool>(stream);
		}

		bool capture_world(context& ctx, std::string& detail)
		{
			auto& game = *ctx.process;
			world_map map;
			if (!find_gfx_map(game, map, detail))
			{
				return false;
			}
			const auto& h = map.header;
			const uint32_t vertices = at<uint32_t>(h, h_draw + d_vertex_count), indices = at<uint32_t>(h, h_draw + d_index_count);
			const uint64_t pos = at<uint64_t>(h, h_draw + d_positions), data = at<uint64_t>(h, h_draw + d_vertex_data), idx = at<uint64_t>(h, h_draw + d_indices);
			if (at<uint32_t>(h, h_draw + d_positions_gpu + 8) != 12 * vertices || at<uint32_t>(h, h_draw + d_vertex_data_gpu + 8) != 20 * vertices ||
			    at<uint32_t>(h, h_draw + d_indices_gpu + 8) != 2 * indices)
			{
				detail = "world buffer layout does not match this build";
				return false;
			}
			const auto dir = ctx.out_dir / "world";
			std::filesystem::create_directories(dir);
			write_file(dir / "header.bin", h);
			const auto dump = [&](const char* name, uint64_t address, size_t size) {
				if (!game_process::looks_like_pointer(address) || !size)
				{
					return std::vector<uint8_t>{};
				}
				auto bytes = game.read_bytes(address, size);
				if (!bytes.empty())
				{
					write_file(dir / name, bytes);
				}
				return bytes;
			};
			if (dump("draw_pos.bin", pos, size_t(12) * vertices).empty() || dump("draw_nonpos.bin", data, size_t(20) * vertices).empty() ||
			    dump("draw_idx.bin", idx, size_t(2) * indices).empty())
			{
				detail = "world vertex/index buffers unreadable";
				return false;
			}
			const uint32_t static_surfaces = at<uint32_t>(h, h_static_surfaces);
			const auto surfaces = dump("surfaces.bin", at<uint64_t>(h, h_surfaces), k_surface_stride * at<uint32_t>(h, h_surface_count));
			dump("models.bin", at<uint64_t>(h, h_models + 8), size_t(80) * at<uint32_t>(h, h_models));
			dump("sorted_surf_idx.bin", at<uint64_t>(h, h_sorted), size_t(2) * static_surfaces);
			dump("surf_sortkeys.bin", at<uint64_t>(h, h_sortkeys), size_t(8) * static_surfaces);
			dump("xmodel_table.bin", at<uint64_t>(h, h_xmodels + 8), size_t(8) * at<uint32_t>(h, h_xmodels));
			const uint32_t decal_count = at<uint32_t>(h, h_decals);
			const auto decals = dump("decals.bin", at<uint64_t>(h, h_decals + 8), k_decal_stride * decal_count);

			std::set<uint64_t> materials;
			for (uint32_t i = 0; i < static_surfaces; ++i)
			{
				materials.insert(at<uint64_t>(surfaces, i * k_surface_stride + k_surface_material));
			}
			for (uint32_t i = 0; i < decal_count; ++i)
			{
				materials.insert(at<uint64_t>(decals, i * k_decal_stride + 184));
				materials.insert(at<uint64_t>(decals, i * k_decal_stride + 192));
			}
			rapidjson::StringBuffer buffer;
			json::writer w(buffer);
			w.StartObject();
			for (const uint64_t m : materials)
			{
				if (!game_process::looks_like_pointer(m))
				{
					continue;
				}
				const auto record = game.read_bytes(m, k_material_read);
				if (record.empty())
				{
					continue;
				}
				json::key(w, std::format("0x{:X}", m));
				w.StartObject();
				json::field(w, "name_hash", std::format("0x{:X}", at<uint64_t>(record, 0) & k_name_mask));
				const uint64_t techset = at<uint64_t>(record, 0x28);
				json::field(w, "techset_hash", std::format("0x{:X}", game_process::looks_like_pointer(techset) ? game.u64(techset).value_or(0) : 0));
				w.Key("images");
				w.StartArray();
				const uint64_t table = at<uint64_t>(record, 0x30);
				const uint8_t count = record[k_material_read - 16];
				if (game_process::looks_like_pointer(table) && count > 0 && count < 64)
				{
					const auto images = game.read_bytes(table, size_t(count) * k_image_entry);
					for (size_t i = 0; i + k_image_entry <= images.size(); i += k_image_entry)
					{
						const uint64_t image = at<uint64_t>(images, i);
						const uint64_t hash = game_process::looks_like_pointer(image) ? game.u64(image).value_or(0) & k_name_mask : 0;
						w.StartObject();
						json::field(w, "semantic", std::format("0x{:08X}", at<uint32_t>(images, i + 8)));
						json::field(w, "image_hash", std::format("0x{:X}", hash));
						w.EndObject();
					}
				}
				w.EndArray();
				w.EndObject();
			}
			w.EndObject();
			std::ofstream(dir / "materials.json", std::ios::binary) << buffer.GetString();
			detail = std::format("{} vertices, {} triangles, {} surfaces, {} materials", vertices, indices / 3, static_surfaces, materials.size());
			return true;
		}

		struct shared_state
		{
			std::mutex mutex;
			xpak_set packs;
			bool packs_tried = false;
			std::string packs_error;
			asset_names names;
			bool names_loaded = false;

			const xpak_set* open_packs(context& ctx, std::string& detail)
			{
				std::lock_guard lock(mutex);
				if (!packs_tried)
				{
					packs_tried = true;
					const auto game_dir = ctx.process->image_path().parent_path();
					if (packs.open(game_dir, packs_error))
					{
						ctx.log(std::format("packages: {} xpak indexes, {} entries ({})", packs.pack_count(), packs.record_count(), (game_dir / "zone").string()));
					}
				}
				if (!packs.is_open())
				{
					detail = packs_error;
					return nullptr;
				}
				return &packs;
			}

			const asset_names& load_names(context& ctx)
			{
				std::lock_guard lock(mutex);
				if (!names_loaded)
				{
					names_loaded = true;
					const auto folder = ctx.out_dir.parent_path() / "names";
					if (const size_t n = names.load(folder))
					{
						ctx.log(std::format("names: {} from {}", n, folder.string()));
					}
					else
					{
						ctx.log(std::format("names: none in {} - models and textures are named by hash", folder.string()));
					}
				}
				return names;
			}
		};

		std::wstring wide(const std::filesystem::path& p) { return p.wstring(); }

		int python(context& ctx, const std::filesystem::path& script, std::vector<std::wstring> args)
		{
			args.insert(args.begin(), script.wstring());
			args.insert(args.begin(), ctx.python.wstring());
			return ctx.run(args, script.parent_path());
		}

		std::vector<step> steps()
		{
			auto shared = std::make_shared<shared_state>();
			std::vector<step> out;
			out.push_back({"world", "World geometry (building shells)", "The compiled surfaces placed models don't cover.", false, capture_world});

			out.push_back({"placements", "Model placements", "Every static, spline, entity and physics model with its transform, plus spawns and objectives.", false,
			    [shared](context& ctx, std::string& detail) { return capture_placements(ctx, shared->load_names(ctx), detail); }});

			out.push_back({"vehicles", "Vehicles", "Cars, trucks and the bus the game spawns at runtime, assembled from their parts (tools/cw_capture).", false,
			    [](context& ctx, std::string& detail) {
				    const auto run = latest_run(ctx.out_dir);
				    if (run.empty())
				    {
					    detail = "no placements yet";
					    return false;
				    }
				    const auto raw = run / "models" / "vehicles_raw.json";
				    python(ctx, ctx.tools / "clean_room" / "vehicles.py",
				        {L"live", L"--out", wide(raw), L"--static-json", wide(run / "models" / "static.json")});
				    python(ctx, ctx.tools / "clean_room" / "vehicle_rows.py", {wide(raw), wide(run / "models" / "vehicles.json")});
				    std::error_code ignored;
				    detail = "models/vehicles.json";
				    return std::filesystem::exists(run / "models" / "vehicles.json", ignored);
			    }});

			out.push_back({"splines", "Spline curves", "Roads, kerbs, fences and cables are bent along these at load.", false,
			    [](context& ctx, std::string& detail) { return capture_splines(ctx, detail); }});

			out.push_back({"terrain", "Terrain", "Height atlas, holes, colour and layer textures.", false, [shared](context& ctx, std::string& detail) {
				const auto* packs = shared->open_packs(ctx, detail);
				return packs && capture_terrain(ctx, *packs, shared->load_names(ctx), detail);
			}});

			out.push_back({"models", "Models and textures", "Every placed model with its materials, textures and vertex colours (the longest step).", false,
			    [shared](context& ctx, std::string& detail) {
				    const auto* packs = shared->open_packs(ctx, detail);
				    return packs && capture_models(ctx, *packs, shared->load_names(ctx), detail);
			    }});

			out.push_back({"world_images", "World textures", "The building shells' textures.", false, [shared](context& ctx, std::string& detail) {
				const auto* packs = shared->open_packs(ctx, detail);
				return packs && capture_world_images(ctx, *packs, shared->load_names(ctx), detail);
			}});

			out.push_back({"tints", "Material colours", "Every loaded material's real tint and parameters (tools/cw_capture).", false,
			    [](context& ctx, std::string& detail) {
				    python(ctx, ctx.tools / "capture_tints.py",
				        {L"--all", L"--pid", std::to_wstring(ctx.process->pid()), L"--out", wide(ctx.out_dir / "tints"), L"--models-root", wide(ctx.out_dir / "assets" / "models")});
				    std::error_code ignored;
				    detail = "tints/materials.jsonl";
				    return std::filesystem::exists(ctx.out_dir / "tints" / "materials.jsonl", ignored);
			    }});

			out.push_back({"unreadable", "Legacy materials", "Materials without bindless constants: their shaders and constant regions, read live (colour, glass, blend).", false,
			    [](context& ctx, std::string& detail) {
				    python(ctx, ctx.tools / "shading" / "build_shading_table.py", {wide(ctx.out_dir)});
				    python(ctx, ctx.tools / "shading" / "live_read_unreadable.py",
				        {L"--pid", std::to_wstring(ctx.process->pid()), L"--table", wide(ctx.out_dir / "tints" / "shading_table.json"), L"--out",
				            wide(ctx.out_dir / "tints" / "live_unreadable")});
				    const auto live = ctx.out_dir / "tints" / "live_unreadable";
				    const auto legacy = ctx.out_dir / "tints" / "legacy";
				    std::error_code ignored;
				    std::filesystem::create_directories(legacy, ignored);
				    const auto consts = ctx.tools / "clean_room" / "legacy_consts.py";
				    const std::vector<std::wstring> common{L"--unreadable", wide(live / "unreadable.jsonl"), L"--shaders", wide(live / "shaders")};
				    auto args = std::vector<std::wstring>{L"live-dump", wide(legacy / "live_p88.jsonl")};
				    args.insert(args.end(), common.begin(), common.end());
				    python(ctx, consts, args);
				    args = {L"ff-recover", wide(legacy / "ff_p88.jsonl"), L"--live", wide(legacy / "live_p88.jsonl")};
				    args.insert(args.end(), common.begin(), common.end());
				    python(ctx, consts, args);
				    args = {L"decode", wide(legacy / "live_p88.jsonl"), wide(legacy / "ff_p88.jsonl"), L"--out", wide(legacy / "consts.json")};
				    args.insert(args.end(), common.begin(), common.end());
				    python(ctx, consts, args);
				    detail = std::filesystem::exists(legacy / "consts.json", ignored) ? "tints/live_unreadable + legacy constants" : "tints/live_unreadable (legacy constants not decoded)";
				    return std::filesystem::exists(live / "unreadable.jsonl", ignored);
			    }});

			out.push_back({"collision", "Collision", "The game's own per-model collision, read and decoded.", false,
			    [shared](context& ctx, std::string& detail) { return capture_collision(ctx, shared->load_names(ctx), detail); }});

			out.push_back({"lighting", "Lighting", "Sun, sky and the baked light-probe layout, read live (tools/cw_capture).", true,
			    [](context& ctx, std::string& detail) {
				    python(ctx, ctx.tools / "capture_lighting.py", {wide(ctx.out_dir / "lighting")});
				    std::error_code ignored;
				    detail = "lighting/";
				    return std::filesystem::exists(ctx.out_dir / "lighting", ignored) && !std::filesystem::is_empty(ctx.out_dir / "lighting", ignored);
			    }});

			out.push_back({"shading", "Shading table", "Per-material tint, masks, blend and vertex-colour use from the game's shaders (offline).", false,
			    [](context& ctx, std::string& detail) {
				    python(ctx, ctx.tools / "shading" / "build_shading_table.py", {wide(ctx.out_dir)});
				    std::error_code ignored;
				    detail = "tints/shading_table.json";
				    return std::filesystem::exists(ctx.out_dir / "tints" / "shading_table.json", ignored);
			    }});
			out.push_back({"verify", "Capture verification", "Check preserved mesh streams, native collision and resolved material data.", false,
			    [](context& ctx, std::string& detail) {
				    const int result = python(ctx, ctx.tools / "validate_capture.py", {wide(ctx.out_dir)});
				    detail = result == 0 ? "capture_manifest.json: preservation checks passed" : "capture_manifest.json: incomplete capture; see errors";
				    return result == 0;
			    }});
			return out;
		}
	}

	game_adapter adapter()
	{
		game_adapter a;
		a.id = "t9";
		a.name = "Call of Duty: Black Ops Cold War";
		a.exe_hint = k_exe;
		a.detect = detect;
		a.steps = steps;
		return a;
	}
}
