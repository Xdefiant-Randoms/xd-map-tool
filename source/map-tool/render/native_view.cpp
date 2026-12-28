#include "render/native_view.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <numbers>
#include <thread>
#include <unordered_map>
#include <vector>

#include <windowsx.h>

#include <filament/Camera.h>
#include <filament/ColorGrading.h>
#include <filament/Engine.h>
#include <filament/IndexBuffer.h>
#include <filament/IndirectLight.h>
#include <filament/InstanceBuffer.h>
#include <filament/LightManager.h>
#include <filament/Material.h>
#include <filament/MaterialInstance.h>
#include <filament/RenderableManager.h>
#include <filament/Renderer.h>
#include <filament/Scene.h>
#include <filament/Skybox.h>
#include <filament/SwapChain.h>
#include <filament/Texture.h>
#include <filament/TextureSampler.h>
#include <filament/ToneMapper.h>
#include <filament/TransformManager.h>
#include <filament/VertexBuffer.h>
#include <filament/View.h>
#include <filament/Viewport.h>
#include <filament-iblprefilter/IBLPrefilterContext.h>
#include <geometry/SurfaceOrientation.h>
#include <math/half.h>
#include <math/mat4.h>
#include <math/vec3.h>
#include <math/vec4.h>
#include <utils/EntityManager.h>

#include "core/log.hpp"
#include "render/image_decode.hpp"
#include "scene/scene.hpp"

using namespace filament;
using namespace filament::math;

namespace map_tool::render
{
	namespace
	{
		constexpr const wchar_t* k_class_name = L"XdMapToolNativeView";
		constexpr double k_inch = 0.0254;
		constexpr size_t k_chunk = 64;
		constexpr double k_cell = 2400.0;
		constexpr uint32_t k_colour_size = 1024, k_normal_size = 1024, k_mask_size = 512;
		constexpr uint32_t k_dds_colour_size = 4096, k_dds_normal_size = 2048, k_dds_mask_size = 1024;

		bool compressed_format(uint32_t dxgi, bool srgb, Texture::InternalFormat& internal, backend::CompressedPixelDataType& type)
		{
			using IF = Texture::InternalFormat;
			using CT = backend::CompressedPixelDataType;
			switch (dxgi)
			{
			case 71: case 72: internal = srgb ? IF::DXT1_SRGBA : IF::DXT1_RGBA; type = srgb ? CT::DXT1_SRGBA : CT::DXT1_RGBA; return true;
			case 74: case 75: internal = srgb ? IF::DXT3_SRGBA : IF::DXT3_RGBA; type = srgb ? CT::DXT3_SRGBA : CT::DXT3_RGBA; return true;
			case 77: case 78: internal = srgb ? IF::DXT5_SRGBA : IF::DXT5_RGBA; type = srgb ? CT::DXT5_SRGBA : CT::DXT5_RGBA; return true;
			case 80: internal = IF::RED_RGTC1; type = CT::RED_RGTC1; return true;
			case 83: internal = IF::RED_GREEN_RGTC2; type = CT::RED_GREEN_RGTC2; return true;
			case 98: case 99: internal = srgb ? IF::SRGB_ALPHA_BPTC_UNORM : IF::RGBA_BPTC_UNORM; type = srgb ? CT::SRGB_ALPHA_BPTC_UNORM : CT::RGBA_BPTC_UNORM; return true;
			default: return false;
			}
		}

		bool dds_fits(uint32_t dxgi, bool srgb, bool single)
		{
			if (single)
			{
				return dxgi == 80;
			}
			if (srgb)
			{
				return dxgi == 71 || dxgi == 72 || dxgi == 74 || dxgi == 75 || dxgi == 77 || dxgi == 78 || dxgi == 98 || dxgi == 99;
			}
			return dxgi == 83 || dxgi == 98 || dxgi == 99 || dxgi == 77 || dxgi == 78;
		}
		constexpr int k_decode_threads = 6;

		float3 to_view(const vec3& p) { return float3(p.x * k_inch, p.z * k_inch, -p.y * k_inch); }
		float3 to_view_direction(const vec3& d) { return float3(d.x, d.z, -d.y); }

		mat4f placement_matrix(const transform& t)
		{
			const mat4f c(float4(k_inch, 0, 0, 0), float4(0, 0, -k_inch, 0), float4(0, k_inch, 0, 0), float4(0, 0, 0, 1));
			const mat4f m(float4(t.m[0][0], t.m[1][0], t.m[2][0], 0), float4(t.m[0][1], t.m[1][1], t.m[2][1], 0),
			    float4(t.m[0][2], t.m[1][2], t.m[2][2], 0), float4(t.m[0][3], t.m[1][3], t.m[2][3], 1));
			return c * m;
		}

		std::string resource_bytes(const wchar_t* name)
		{
			const HRSRC found = FindResourceW(nullptr, name, MAKEINTRESOURCEW(10) );
			if (!found)
			{
				return {};
			}
			const HGLOBAL loaded = LoadResource(nullptr, found);
			const DWORD size = SizeofResource(nullptr, found);
			const void* data = loaded ? LockResource(loaded) : nullptr;
			return data ? std::string(static_cast<const char*>(data), size) : std::string{};
		}

		float3 srgb_to_linear(float3 c)
		{
			const auto f = [](float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
			return float3(f(c.x), f(c.y), f(c.z));
		}

		float3 sky_radiance(float3 d)
		{
			static const float3 zenith = srgb_to_linear(float3(0.52f, 0.64f, 0.82f));
			static const float3 horizon = srgb_to_linear(float3(0.84f, 0.86f, 0.88f));
			static const float3 ground = srgb_to_linear(float3(0.58f, 0.50f, 0.40f));
			const float y = d.y;
			return y > 0 ? mix(horizon, zenith, std::pow(y, 0.6f)) : mix(horizon, ground, std::pow(-y, 0.35f));
		}

		float3 cube_direction(int face, float u, float v)
		{
			switch (face)
			{
			case 0: return normalize(float3(1, -v, -u));
			case 1: return normalize(float3(-1, -v, u));
			case 2: return normalize(float3(u, 1, v));
			case 3: return normalize(float3(u, -1, -v));
			case 4: return normalize(float3(u, -v, 1));
			default: return normalize(float3(-u, -v, -1));
			}
		}
	}

	struct native_view::impl
	{
		HWND window = nullptr;
		std::atomic<bool> shown{false};
		std::atomic<bool> running{false};
		std::thread thread;

		std::mutex queue_mutex;
		std::condition_variable queue_signal;
		std::deque<std::function<void()>> queue;

		void post(std::function<void()> job)
		{
			{
				std::lock_guard lock(queue_mutex);
				queue.push_back(std::move(job));
			}
			queue_signal.notify_one();
		}

		std::mutex camera_mutex;
		double3 target{0, 0, 0};
		double yaw = 0.8, pitch = 0.5, distance = 40;
		bool flying = false;
		bool keys[256]{};
		POINT last_mouse{};
		int drag_button = 0;

		double3 eye_locked() const
		{
			return target + distance * double3(std::cos(pitch) * std::sin(yaw), std::sin(pitch), std::cos(pitch) * std::cos(yaw));
		}

		Engine* engine = nullptr;
		SwapChain* swap_chain = nullptr;
		Renderer* renderer = nullptr;
		Scene* scene = nullptr;
		View* view = nullptr;
		Camera* camera = nullptr;
		utils::Entity camera_entity, sun_entity;
		ColorGrading* grading = nullptr;
		Skybox* skybox = nullptr;
		IndirectLight* ibl = nullptr;
		Texture* sky_cube = nullptr;
		Texture* reflections = nullptr;
		Material* materials[3]{};
		Texture* white = nullptr;
		Texture* flat_normal = nullptr;
		TextureSampler sampler{TextureSampler::MinFilter::LINEAR_MIPMAP_LINEAR, TextureSampler::MagFilter::LINEAR, TextureSampler::WrapMode::REPEAT};
		lighting light;
		double detail = 0.004;

		struct gpu_mesh
		{
			VertexBuffer* vertices = nullptr;
			IndexBuffer* indices = nullptr;
			MaterialInstance* material = nullptr;
			Box box;
			bool casts = true;
		};
		struct renderable
		{
			utils::Entity entity;
			InstanceBuffer* instances = nullptr;
			float3 centre;
			float radius = 0;
			float3 lo, hi;
			float object_radius = 0;
			size_t triangles = 0;
			bool casts = true;
			bool casting = true;
			float cull_scale = 1;
			bool visible = true;
		};
		std::vector<VertexBuffer*> vertex_buffers;
		std::vector<IndexBuffer*> index_buffers;
		std::vector<renderable> renderables;
		std::unordered_map<std::string, MaterialInstance*> material_instances;
		std::shared_ptr<const scene::scene> loaded;

		struct texture_request
		{
			std::filesystem::path file;
			bool srgb = true;
			bool single = false;
			uint32_t max_size = 1024;
			bool allow_dds = true;
		};
		struct texture_result
		{
			std::filesystem::path file;
			bool srgb = true;
			bool single = false;
			uint32_t max_size = 1024;
			rgba_image image;
			compressed_image dds;
		};
		std::mutex texture_mutex;
		std::condition_variable texture_signal;
		std::deque<texture_request> texture_requests;
		std::deque<texture_result> texture_results;
		std::vector<std::thread> decoders;
		std::map<std::pair<std::string, bool>, Texture*> textures;
		std::map<std::pair<std::string, bool>, std::vector<std::pair<MaterialInstance*, std::string>>> waiting;

		void request_texture(const std::filesystem::path& file, bool srgb, uint32_t max_size, MaterialInstance* mi, const char* parameter)
		{
			const bool single = !srgb && std::string_view(parameter) != "normalMap";
			const auto key = std::pair{file.filename().string(), srgb};
			if (const auto it = textures.find(key); it != textures.end())
			{
				mi->setParameter(parameter, it->second, sampler);
				return;
			}
			auto& list = waiting[key];
			list.emplace_back(mi, parameter);
			if (list.size() == 1)
			{
				std::lock_guard lock(texture_mutex);
				texture_requests.push_back({file, srgb, single, max_size});
				texture_signal.notify_one();
			}
		}

		void decoder_loop()
		{
			while (running)
			{
				texture_request request;
				{
					std::unique_lock lock(texture_mutex);
					texture_signal.wait(lock, [this] { return !running || !texture_requests.empty(); });
					if (!running)
					{
						return;
					}
					request = std::move(texture_requests.front());
					texture_requests.pop_front();
				}
				texture_result result{request.file, request.srgb, request.single, request.max_size, {}, {}};
				const auto dds = std::filesystem::path(request.file).replace_extension(".dds");
				const uint32_t dds_size = request.srgb ? k_dds_colour_size : request.single ? k_dds_mask_size : k_dds_normal_size;
				std::error_code ignored;
				if (!(request.allow_dds && request.file.extension() != ".dds" && std::filesystem::is_regular_file(dds, ignored) &&
				        load_dds(dds, dds_size, result.dds) && dds_fits(result.dds.dxgi, request.srgb, request.single)))
				{
					result.dds = {};
					decode_image(request.file, request.max_size, result.image);
				}
				std::lock_guard lock(texture_mutex);
				texture_results.push_back(std::move(result));
			}
		}

		Texture* make_texture(const rgba_image& image, bool srgb, bool single_channel)
		{
			Texture* texture = Texture::Builder()
			                       .width(image.width)
			                       .height(image.height)
			                       .levels(0xFF)
			                       .sampler(Texture::Sampler::SAMPLER_2D)
			                       .format(srgb ? Texture::InternalFormat::SRGB8_A8 : single_channel ? Texture::InternalFormat::R8 : Texture::InternalFormat::RGBA8)
			                       .usage(Texture::Usage::DEFAULT | Texture::Usage::GEN_MIPMAPPABLE)
			                       .build(*engine);
			std::vector<uint8_t>* copy = nullptr;
			if (single_channel)
			{
				copy = new std::vector<uint8_t>(static_cast<size_t>(image.width) * image.height);
				for (size_t i = 0; i < copy->size(); ++i)
				{
					(*copy)[i] = image.pixels[i * 4 + 1];
				}
			}
			else
			{
				copy = new std::vector<uint8_t>(image.pixels);
			}
			if (single_channel)
			{
				texture->setImage(*engine, 0,
				    Texture::PixelBufferDescriptor(copy->data(), copy->size(), Texture::Format::R, Texture::Type::UBYTE,
				        [](void*, size_t, void* user) { delete static_cast<std::vector<uint8_t>*>(user); }, copy));
			}
			else
			{
				texture->setImage(*engine, 0,
				    Texture::PixelBufferDescriptor(copy->data(), copy->size(), Texture::Format::RGBA, Texture::Type::UBYTE,
				        [](void*, size_t, void* user) { delete static_cast<std::vector<uint8_t>*>(user); }, copy));
			}
			texture->generateMipmaps(*engine);
			return texture;
		}

		Texture* make_compressed_texture(const compressed_image& image, bool srgb)
		{
			Texture::InternalFormat internal;
			backend::CompressedPixelDataType type;
			if (!compressed_format(image.dxgi, srgb, internal, type) || !Texture::isTextureFormatSupported(*engine, internal))
			{
				return nullptr;
			}
			Texture* texture = Texture::Builder()
			                       .width(image.width)
			                       .height(image.height)
			                       .levels(static_cast<uint8_t>(image.levels.size()))
			                       .sampler(Texture::Sampler::SAMPLER_2D)
			                       .format(internal)
			                       .build(*engine);
			for (size_t level = 0; level < image.levels.size(); ++level)
			{
				auto* copy = new std::vector<uint8_t>(image.levels[level]);
				texture->setImage(*engine, level,
				    Texture::PixelBufferDescriptor(copy->data(), copy->size(), type, static_cast<uint32_t>(copy->size()),
				        [](void*, size_t, void* user) { delete static_cast<std::vector<uint8_t>*>(user); }, copy));
			}
			return texture;
		}

		void upload_finished_textures()
		{
			std::deque<texture_result> done;
			{
				std::lock_guard lock(texture_mutex);
				const size_t take = std::min<size_t>(texture_results.size(), 24);
				for (size_t i = 0; i < take; ++i)
				{
					done.push_back(std::move(texture_results.front()));
					texture_results.pop_front();
				}
			}
			for (auto& result : done)
			{
				const auto key = std::pair{result.file.filename().string(), result.srgb};
				Texture* texture = nullptr;
				if (!result.dds.levels.empty())
				{
					texture = make_compressed_texture(result.dds, result.srgb);
					if (!texture)
					{
						std::lock_guard lock(texture_mutex);
						texture_requests.push_back({result.file, result.srgb, result.single, result.max_size, false});
						texture_signal.notify_one();
						continue;
					}
				}
				else if (!result.image.pixels.empty())
				{
					texture = make_texture(result.image, result.srgb, result.single);
				}
				if (!texture)
				{
					waiting.erase(key);
					continue;
				}
				textures[key] = texture;
				for (const auto& [mi, parameter] : waiting[key])
				{
					mi->setParameter(parameter.c_str(), texture, sampler);
				}
				waiting.erase(key);
			}
		}

		static std::filesystem::path stem_path(const scene::scene& s, const std::string& stem)
		{
			return stem.empty() || !s.assets ? std::filesystem::path{} : s.assets->image_path(stem);
		}

		MaterialInstance* material_for(const scene::scene& s, const std::string& name, bool& hidden)
		{
			const auto& m = s.assets->load_material(name);
			hidden = m.hidden;
			if (const auto it = material_instances.find(name); it != material_instances.end())
			{
				return it->second;
			}
			const int kind = m.blend == cod4::blend_mode::alpha_test ? 1
			    : (m.blend == cod4::blend_mode::blend || m.blend == cod4::blend_mode::multiply || m.blend == cod4::blend_mode::add) ? 2 : 0;
			MaterialInstance* mi = materials[kind]->createInstance(name.c_str());
			for (const char* map : {"baseColorMap", "tintMap", "glossMap", "aoMap", "revealMap", "alphaMap"})
			{
				mi->setParameter(map, white, sampler);
			}
			mi->setParameter("normalMap", flat_normal, sampler);
			mi->setParameter("tint", m.tinted ? float3(m.tint[0], m.tint[1], m.tint[2]) : float3(1));
			const auto colour = stem_path(s, m.color_map);
			const auto normal = stem_path(s, m.normal_map);
			const auto gloss = stem_path(s, m.gloss_map);
			const auto ao = stem_path(s, m.ao_map);
			const auto alpha = stem_path(s, m.alpha_map);
			const auto reveal = stem_path(s, m.reveal_map);
			const auto tint = stem_path(s, m.tint_map);
			const auto is_constant = [](const std::filesystem::path& p) { return p.filename().string().rfind("$", 0) == 0; };
			mi->setParameter("flags", float4(m.tint_from_colour_alpha ? 1 : 0, m.vertex_colour ? 1 : 0, m.vertex_alpha ? 1 : 0, m.alpha_scalar));
			const bool use_normal = !normal.empty() && !is_constant(normal);
			const bool use_gloss = !gloss.empty();
			const bool use_ao = !ao.empty() && !is_constant(ao);
			mi->setParameter("maps", float4(use_normal ? 1 : 0, use_gloss ? 1 : 0, use_ao ? 1 : 0, alpha.empty() ? 0 : 1));
			mi->setParameter("reveal", float4(m.reveal_ramp, m.reveal_soft_edge, m.reveal_invert ? 1 : 0, reveal.empty() ? 0 : 1));
			mi->setParameter("roughness", 0.85f);
			if (!colour.empty())
			{
				request_texture(colour, true, k_colour_size, mi, "baseColorMap");
			}
			if (use_normal)
			{
				request_texture(normal, false, k_normal_size, mi, "normalMap");
			}
			if (use_gloss)
			{
				request_texture(gloss, false, k_mask_size, mi, "glossMap");
			}
			if (use_ao)
			{
				request_texture(ao, false, k_mask_size, mi, "aoMap");
			}
			if (!alpha.empty())
			{
				request_texture(alpha, false, k_mask_size, mi, "alphaMap");
			}
			if (!reveal.empty())
			{
				request_texture(reveal, false, k_mask_size, mi, "revealMap");
			}
			if (!tint.empty() && !m.tint_from_colour_alpha)
			{
				request_texture(tint, false, k_mask_size, mi, "tintMap");
			}
			material_instances.emplace(name, mi);
			return mi;
		}

		gpu_mesh make_mesh(std::vector<float3>&& positions, std::vector<float3>&& normals, std::vector<float2>&& uvs,
		                   std::vector<ubyte4>&& colours, std::vector<uint32_t>&& indices, MaterialInstance* mi)
		{
			gpu_mesh mesh;
			const size_t count = positions.size();
			auto* orientation = geometry::SurfaceOrientation::Builder()
			                        .vertexCount(count)
			                        .normals(normals.data())
			                        .uvs(uvs.data())
			                        .positions(positions.data())
			                        .triangleCount(indices.size() / 3)
			                        .triangles(reinterpret_cast<const uint3*>(indices.data()))
			                        .build();
			auto* quats = new std::vector<short4>(count);
			orientation->getQuats(quats->data(), count);
			delete orientation;

			float3 lo(1e30f), hi(-1e30f);
			for (const auto& p : positions)
			{
				lo = min(lo, p);
				hi = max(hi, p);
			}
			mesh.box = Box().set(lo, hi);
			mesh.vertices = VertexBuffer::Builder()
			                    .vertexCount(static_cast<uint32_t>(count))
			                    .bufferCount(4)
			                    .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3)
			                    .attribute(VertexAttribute::TANGENTS, 1, VertexBuffer::AttributeType::SHORT4)
			                    .normalized(VertexAttribute::TANGENTS)
			                    .attribute(VertexAttribute::UV0, 2, VertexBuffer::AttributeType::FLOAT2)
			                    .attribute(VertexAttribute::COLOR, 3, VertexBuffer::AttributeType::UBYTE4)
			                    .normalized(VertexAttribute::COLOR)
			                    .build(*engine);
			const auto own = [](auto* vector) {
				return [](void*, size_t, void* user) { delete static_cast<std::remove_pointer_t<decltype(vector)>*>(user); };
			};
			auto* p = new std::vector<float3>(std::move(positions));
			auto* t = new std::vector<float2>(std::move(uvs));
			auto* c = new std::vector<ubyte4>(std::move(colours));
			mesh.vertices->setBufferAt(*engine, 0, VertexBuffer::BufferDescriptor(p->data(), p->size() * sizeof(float3), own(p), p));
			mesh.vertices->setBufferAt(*engine, 1, VertexBuffer::BufferDescriptor(quats->data(), quats->size() * sizeof(short4), own(quats), quats));
			mesh.vertices->setBufferAt(*engine, 2, VertexBuffer::BufferDescriptor(t->data(), t->size() * sizeof(float2), own(t), t));
			mesh.vertices->setBufferAt(*engine, 3, VertexBuffer::BufferDescriptor(c->data(), c->size() * sizeof(ubyte4), own(c), c));
			auto* i = new std::vector<uint32_t>(std::move(indices));
			mesh.indices = IndexBuffer::Builder().indexCount(static_cast<uint32_t>(i->size())).bufferType(IndexBuffer::IndexType::UINT).build(*engine);
			mesh.indices->setBuffer(*engine, IndexBuffer::BufferDescriptor(i->data(), i->size() * sizeof(uint32_t), own(i), i));
			mesh.material = mi;
			vertex_buffers.push_back(mesh.vertices);
			index_buffers.push_back(mesh.indices);
			return mesh;
		}

		void add_renderable(const gpu_mesh& mesh, const mat4f* transforms, size_t count, float cull_scale)
		{
			renderable r;
			r.entity = utils::EntityManager::get().create();
			float3 lo = mesh.box.getMin(), hi = mesh.box.getMax();
			const float3 bmin = lo, bmax = hi;
			if (transforms)
			{
				lo = float3(1e30f);
				hi = float3(-1e30f);
			}
			for (size_t i = 0; transforms && i < count; ++i)
			{
				for (int corner = 0; corner < 8; ++corner)
				{
					const float3 local((corner & 1) ? bmax.x : bmin.x, (corner & 2) ? bmax.y : bmin.y, (corner & 4) ? bmax.z : bmin.z);
					const float4 w = transforms[i] * float4(local, 1);
					lo = min(lo, w.xyz);
					hi = max(hi, w.xyz);
				}
			}
			RenderableManager::Builder builder(1);
			builder.geometry(0, RenderableManager::PrimitiveType::TRIANGLES, mesh.vertices, mesh.indices)
			    .material(0, mesh.material)
			    .culling(true)
			    .castShadows(mesh.casts)
			    .receiveShadows(true)
			    .layerMask(0xFF, 1);
			if (count > 1 || transforms)
			{
				r.instances = InstanceBuffer::Builder(count).localTransforms(transforms).build(*engine);
				builder.instances(count, r.instances).boundingBox(Box().set(lo, hi));
			}
			else
			{
				builder.boundingBox(mesh.box);
			}
			builder.build(*engine, r.entity);
			scene->addEntity(r.entity);
			r.centre = (lo + hi) * 0.5f;
			r.radius = length(hi - lo) * 0.5f;
			r.lo = lo;
			r.hi = hi;
			const float mesh_radius = length(bmax - bmin) * 0.5f;
			const float scale = transforms ? length(transforms[0][0].xyz) : 1.0f;
			r.object_radius = transforms ? mesh_radius * scale : r.radius;
			r.cull_scale = cull_scale;
			r.triangles = static_cast<size_t>(mesh.indices->getIndexCount() / 3) * count;
			r.casts = r.casting = mesh.casts;
			renderables.push_back(r);
		}

		void clear_scene()
		{
			auto& manager = utils::EntityManager::get();
			for (auto& r : renderables)
			{
				scene->remove(r.entity);
				engine->destroy(r.entity);
				if (r.instances)
				{
					engine->destroy(r.instances);
				}
				manager.destroy(r.entity);
			}
			renderables.clear();
			for (auto* v : vertex_buffers)
			{
				engine->destroy(v);
			}
			for (auto* i : index_buffers)
			{
				engine->destroy(i);
			}
			vertex_buffers.clear();
			index_buffers.clear();
			for (auto& [name, mi] : material_instances)
			{
				engine->destroy(mi);
			}
			material_instances.clear();
			for (auto& [key, texture] : textures)
			{
				engine->destroy(texture);
			}
			textures.clear();
			waiting.clear();
			std::lock_guard lock(texture_mutex);
			texture_requests.clear();
			texture_results.clear();
		}

		void build_scene(const std::shared_ptr<const scene::scene>& s)
		{
			log::info("native view: uploading scene");
			clear_scene();
			loaded = s;
			if (!s || !s->assets)
			{
				return;
			}
			const auto started = std::chrono::steady_clock::now();
			size_t triangles = 0;
			for (const auto& [name, batch] : s->batches)
			{
				bool hidden = false;
				MaterialInstance* mi = material_for(*s, name, hidden);
				const size_t count = batch.positions.size() / 3;
				if (hidden || count == 0 || batch.indices.empty())
				{
					continue;
				}
				std::vector<float3> positions(count), normals(count);
				std::vector<float2> uvs(count);
				std::vector<ubyte4> colours(count);
				for (size_t v = 0; v < count; ++v)
				{
					positions[v] = to_view({batch.positions[v * 3], batch.positions[v * 3 + 1], batch.positions[v * 3 + 2]});
					normals[v] = normalize(to_view_direction({batch.normals[v * 3], batch.normals[v * 3 + 1], batch.normals[v * 3 + 2]}));
					uvs[v] = float2(batch.uvs[v * 2], batch.uvs[v * 2 + 1]);
					colours[v] = v * 4 + 3 < batch.colors.size() ? ubyte4(batch.colors[v * 4], batch.colors[v * 4 + 1], batch.colors[v * 4 + 2], batch.colors[v * 4 + 3])
					                                             : ubyte4(255);
				}
				std::vector<uint32_t> indices(batch.indices.begin(), batch.indices.end());
				triangles += indices.size() / 3;
				auto mesh = make_mesh(std::move(positions), std::move(normals), std::move(uvs), std::move(colours), std::move(indices), mi);
				mesh.casts = name.rfind("terrain_", 0) != 0;
				add_renderable(mesh, nullptr, 1, 1.0f);
			}

			std::map<std::string, std::vector<const scene::model_instance*>> by_model;
			for (const auto& instance : s->models)
			{
				by_model[instance.model].push_back(&instance);
			}
			for (auto& [name, instances] : by_model)
			{
				const auto model = s->assets->load_model(name);
				if (!model || model->meshes.empty())
				{
					continue;
				}
				const auto kind = s->kind_of(name);
				const bool grass = kind == scene::model_kind::grass;
				const bool clutter = kind != scene::model_kind::structure;
				std::sort(instances.begin(), instances.end(), [](const auto* a, const auto* b) {
					const auto key = [](const scene::model_instance* m) {
						return std::pair{static_cast<long>(std::floor(m->placement.m[0][3] / k_cell)), static_cast<long>(std::floor(m->placement.m[1][3] / k_cell))};
					};
					return key(a) < key(b);
				});
				std::vector<mat4f> transforms;
				transforms.reserve(instances.size());
				for (const auto* instance : instances)
				{
					transforms.push_back(placement_matrix(instance->placement));
				}
				for (const auto& part : model->meshes)
				{
					bool hidden = false;
					MaterialInstance* mi = material_for(*s, part.material, hidden);
					const size_t count = part.positions.size() / 3;
					if (hidden || count == 0 || part.indices.empty())
					{
						continue;
					}
					std::vector<float3> positions(count), normals(count);
					std::vector<float2> uvs(count);
					std::vector<ubyte4> colours(count, ubyte4(255));
					for (size_t v = 0; v < count; ++v)
					{
						positions[v] = float3(part.positions[v * 3], part.positions[v * 3 + 1], part.positions[v * 3 + 2]);
						normals[v] = v * 3 + 2 < part.normals.size() ? normalize(float3(part.normals[v * 3], part.normals[v * 3 + 1], part.normals[v * 3 + 2])) : float3(0, 0, 1);
						uvs[v] = v * 2 + 1 < part.uvs.size() ? float2(part.uvs[v * 2], part.uvs[v * 2 + 1]) : float2(0);
						if (v * 4 + 3 < part.colors.size())
						{
							colours[v] = ubyte4(part.colors[v * 4], part.colors[v * 4 + 1], part.colors[v * 4 + 2], part.colors[v * 4 + 3]);
						}
					}
					std::vector<uint32_t> indices(part.indices.begin(), part.indices.end());
					auto mesh = make_mesh(std::move(positions), std::move(normals), std::move(uvs), std::move(colours), std::move(indices), mi);
					mesh.casts = !grass;
					for (size_t first = 0; first < transforms.size(); first += k_chunk)
					{
						const size_t n = std::min(k_chunk, transforms.size() - first);
						add_renderable(mesh, &transforms[first], n, grass ? 8.0f : clutter ? 4.0f : 1.0f);
						triangles += part.indices.size() / 3 * n;
					}
				}
			}
			const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
			log::info("native view: {} renderables, {} triangles, {} materials uploaded in {} ms", renderables.size(), triangles, material_instances.size(), ms);
		}

		void build_sky()
		{
			constexpr uint32_t size = 64;
			sky_cube = Texture::Builder()
			               .width(size)
			               .height(size)
			               .levels(0xFF)
			               .sampler(Texture::Sampler::SAMPLER_CUBEMAP)
			               .format(Texture::InternalFormat::RGBA16F)
			               .usage(Texture::Usage::DEFAULT | Texture::Usage::GEN_MIPMAPPABLE)
			               .build(*engine);
			auto* texels = new std::vector<half4>(size * size * 6);
			for (int face = 0; face < 6; ++face)
			{
				for (uint32_t y = 0; y < size; ++y)
				{
					for (uint32_t x = 0; x < size; ++x)
					{
						const float u = (x + 0.5f) / size * 2 - 1, v = (y + 0.5f) / size * 2 - 1;
						const float3 c = sky_radiance(cube_direction(face, u, v));
						(*texels)[(face * size + y) * size + x] = half4(c.x, c.y, c.z, 1);
					}
				}
			}
			sky_cube->setImage(*engine, 0, 0, 0, 0, size, size, 6,
			    Texture::PixelBufferDescriptor(texels->data(), texels->size() * sizeof(half4), Texture::Format::RGBA, Texture::Type::HALF,
			        [](void*, size_t, void* user) { delete static_cast<std::vector<half4>*>(user); }, texels));
			IBLPrefilterContext context(*engine);
			IBLPrefilterContext::SpecularFilter filter(context);
			reflections = filter(sky_cube);

			float3 sh[9]{};
			constexpr int samples = 64;
			for (int i = 0; i < samples; ++i)
			{
				for (int j = 0; j < samples * 2; ++j)
				{
					const float theta = (i + 0.5f) / samples * static_cast<float>(std::numbers::pi);
					const float phi = (j + 0.5f) / (samples * 2) * 2 * static_cast<float>(std::numbers::pi);
					const float3 d(std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi));
					const float w = std::sin(theta) * (static_cast<float>(std::numbers::pi) / samples) * (static_cast<float>(std::numbers::pi) / samples);
					const float3 c = sky_radiance(d) * w;
					const float basis[9] = {0.282095f, 0.488603f * d.y, 0.488603f * d.z, 0.488603f * d.x, 1.092548f * d.x * d.y,
					    1.092548f * d.y * d.z, 0.315392f * (3 * d.z * d.z - 1), 1.092548f * d.x * d.z, 0.546274f * (d.x * d.x - d.y * d.y)};
					for (int k = 0; k < 9; ++k)
					{
						sh[k] += c * basis[k];
					}
				}
			}
			const float bands[9] = {1, 2.0f / 3, 2.0f / 3, 2.0f / 3, 0.25f, 0.25f, 0.25f, 0.25f, 0.25f};
			const float norm[9] = {0.282095f, -0.325735f, 0.325735f, -0.325735f, 0.273137f, -0.273137f, 0.078848f, -0.273137f, 0.136569f};
			for (int k = 0; k < 9; ++k)
			{
				sh[k] *= bands[k] * norm[k] / 0.282095f * 0.282095f;
			}
			ibl = IndirectLight::Builder().reflections(reflections).irradiance(3, sh).intensity(18000).build(*engine);
			scene->setIndirectLight(ibl);
			skybox = Skybox::Builder().environment(sky_cube).intensity(30000).showSun(true).build(*engine);
			scene->setSkybox(skybox);
		}

		void apply_lighting()
		{
			auto& lights = engine->getLightManager();
			const double az = light.sun_azimuth * std::numbers::pi / 180, el = light.sun_elevation * std::numbers::pi / 180;
			const float3 towards_sun(static_cast<float>(std::cos(el) * std::cos(az)), static_cast<float>(std::sin(el)), static_cast<float>(-std::cos(el) * std::sin(az)));
			const auto instance = lights.getInstance(sun_entity);
			lights.setDirection(instance, -normalize(towards_sun));
			const float3 colour = srgb_to_linear(float3(light.sun_color[0], light.sun_color[1], light.sun_color[2]));
			lights.setColor(instance, colour);
			lights.setIntensity(instance, static_cast<float>(110000.0 * light.sun_intensity / 2.6));
			if (ibl)
			{
				ibl->setIntensity(static_cast<float>(18000.0 * light.ambient / 1.1));
			}
			camera->setExposure(16.0f, 1.0f / 125.0f, static_cast<float>(100.0 * light.exposure));
		}

		void create_engine()
		{
			log::info("native view: starting Filament (Vulkan)");
			Engine::Config config;
			config.driverHandleArenaSizeMB = 64;
			config.commandBufferSizeMB = 64;
			config.minCommandBufferSizeMB = 16;
			config.perRenderPassArenaSizeMB = 64;
			config.perFrameCommandsSizeMB = 32;
			engine = Engine::Builder().backend(Engine::Backend::VULKAN).config(&config).build();
			if (!engine)
			{
				log::error("native view: Vulkan engine could not be created");
				return;
			}
			log::info("native view: engine up");
			swap_chain = engine->createSwapChain(window);
			renderer = engine->createRenderer();
			Renderer::ClearOptions clear;
			clear.clear = true;
			renderer->setClearOptions(clear);
			scene = engine->createScene();
			view = engine->createView();
			view->setScene(scene);
			camera_entity = utils::EntityManager::get().create();
			camera = engine->createCamera(camera_entity);
			view->setCamera(camera);
			view->setVisibleLayers(0xFF, 1);

			AmbientOcclusionOptions ao;
			ao.enabled = true;
			ao.aoType = AmbientOcclusionOptions::AmbientOcclusionType::GTAO;
			ao.radius = 0.6f;
			ao.intensity = 1.0f;
			ao.quality = QualityLevel::HIGH;
			ao.lowPassFilter = QualityLevel::HIGH;
			view->setAmbientOcclusionOptions(ao);
			BloomOptions bloom;
			bloom.enabled = true;
			bloom.strength = 0.06f;
			view->setBloomOptions(bloom);
			TemporalAntiAliasingOptions taa;
			taa.enabled = true;
			view->setTemporalAntiAliasingOptions(taa);
			view->setAntiAliasing(AntiAliasing::NONE);
			view->setShadowType(ShadowType::DPCF);
			SoftShadowOptions soft;
			soft.penumbraScale = 1.5f;
			view->setSoftShadowOptions(soft);
			static PBRNeutralToneMapper tone_mapper;
			grading = ColorGrading::Builder().toneMapper(&tone_mapper).build(*engine);
			view->setColorGrading(grading);
			char* safe = nullptr;
			size_t safe_size = 0;
			if (_dupenv_s(&safe, &safe_size, "XD_NATIVE_SAFE") == 0 && safe && *safe == '1')
			{
				log::warn("native view: safe mode (no shadows, AO, TAA, bloom)");
				view->setShadowingEnabled(false);
				ao.enabled = false;
				view->setAmbientOcclusionOptions(ao);
				taa.enabled = false;
				view->setTemporalAntiAliasingOptions(taa);
				bloom.enabled = false;
				view->setBloomOptions(bloom);
			}
			free(safe);

			const char* names[3] = {"CW_LIT_OPAQUE", "CW_LIT_MASKED", "CW_LIT_TRANSPARENT"};
			const wchar_t* wide[3] = {L"CW_LIT_OPAQUE", L"CW_LIT_MASKED", L"CW_LIT_TRANSPARENT"};
			for (int i = 0; i < 3; ++i)
			{
				const auto bytes = resource_bytes(wide[i]);
				if (bytes.empty())
				{
					log::error("native view: material {} missing from the exe", names[i]);
					continue;
				}
				materials[i] = Material::Builder().package(bytes.data(), bytes.size()).build(*engine);
			}
			const auto solid = [this](ubyte4 c) {
				Texture* t = Texture::Builder().width(1).height(1).levels(1).format(Texture::InternalFormat::RGBA8).build(*engine);
				auto* px = new ubyte4(c);
				t->setImage(*engine, 0, Texture::PixelBufferDescriptor(px, 4, Texture::Format::RGBA, Texture::Type::UBYTE,
				                                     [](void*, size_t, void* user) { delete static_cast<ubyte4*>(user); }, px));
				return t;
			};
			white = solid(ubyte4(255));
			flat_normal = solid(ubyte4(128, 128, 255, 255));
			sampler.setAnisotropy(16);

			sun_entity = utils::EntityManager::get().create();
			LightManager::ShadowOptions shadows;
			shadows.mapSize = 2048;
			shadows.shadowCascades = 3;
			LightManager::ShadowCascades::computePracticalSplits(shadows.cascadeSplitPositions, 3, 0.1f, 150.0f, 0.7f);
			shadows.shadowFar = 150.0f;
			shadows.stable = true;
			shadows.screenSpaceContactShadows = true;
			LightManager::Builder(LightManager::Type::SUN)
			    .color(float3(1))
			    .intensity(110000)
			    .direction(float3(0, -1, 0))
			    .sunAngularRadius(1.9f)
			    .castShadows(true)
			    .shadowOptions(shadows)
			    .build(*engine, sun_entity);
			scene->addEntity(sun_entity);
			log::info("native view: building sky");
			build_sky();
			apply_lighting();
			log::info("native view: ready");
		}

		void destroy_engine()
		{
			if (!engine)
			{
				return;
			}
			clear_scene();
			auto& manager = utils::EntityManager::get();
			engine->destroy(sun_entity);
			manager.destroy(sun_entity);
			for (auto* m : materials)
			{
				if (m)
				{
					engine->destroy(m);
				}
			}
			engine->destroy(white);
			engine->destroy(flat_normal);
			engine->destroy(ibl);
			engine->destroy(skybox);
			engine->destroy(reflections);
			engine->destroy(sky_cube);
			engine->destroy(grading);
			engine->destroyCameraComponent(camera_entity);
			manager.destroy(camera_entity);
			engine->destroy(view);
			engine->destroy(scene);
			engine->destroy(renderer);
			engine->destroy(swap_chain);
			Engine::destroy(&engine);
		}

		size_t visible_count = 0, visible_triangles = 0;
		void update_visibility(const float3& eye)
		{
			auto& manager = engine->getRenderableManager();
			visible_count = visible_triangles = 0;
			for (auto& r : renderables)
			{
				const float3 nearest = clamp(eye, r.lo, r.hi);
				const float d = length(nearest - eye);
				const bool show = d <= 0.01f || r.object_radius / d >= detail * r.cull_scale;
				if (show != r.visible)
				{
					manager.setLayerMask(manager.getInstance(r.entity), 0xFF, show ? 1 : 0);
					r.visible = show;
				}
				if (show)
				{
					++visible_count;
					visible_triangles += r.triangles;
				}
				const bool cast = r.casts && show && d < 150.0f;
				if (cast != r.casting)
				{
					manager.setCastShadows(manager.getInstance(r.entity), cast);
					r.casting = cast;
				}
			}
		}

		uint64_t frame_number = 0;
		void render_loop()
		{
			create_engine();
			auto last = std::chrono::steady_clock::now();
			while (running)
			{
				std::deque<std::function<void()>> jobs;
				{
					std::unique_lock lock(queue_mutex);
					if (!shown && queue.empty())
					{
						queue_signal.wait_for(lock, std::chrono::milliseconds(100));
					}
					jobs.swap(queue);
				}
				for (auto& job : jobs)
				{
					job();
				}
				if (!engine || !shown)
				{
					continue;
				}
				upload_finished_textures();

				const auto now = std::chrono::steady_clock::now();
				const double dt = std::min(0.1, std::chrono::duration<double>(now - last).count());
				last = now;
				double3 eye, centre;
				{
					std::lock_guard lock(camera_mutex);
					if (flying)
					{
						const double speed = (keys[VK_SHIFT] ? 40.0 : 10.0) * dt;
						const double3 forward(-std::cos(pitch) * std::sin(yaw), -std::sin(pitch), -std::cos(pitch) * std::cos(yaw));
						const double3 right = normalize(cross(forward, double3(0, 1, 0)));
						double3 move(0);
						if (keys['W']) move += forward;
						if (keys['S']) move -= forward;
						if (keys['D']) move += right;
						if (keys['A']) move -= right;
						if (keys['E']) move.y += 1;
						if (keys['Q']) move.y -= 1;
						target += move * speed;
					}
					eye = eye_locked();
					centre = target;
				}
				RECT client{};
				GetClientRect(window, &client);
				const uint32_t w = std::max<LONG>(1, client.right), h = std::max<LONG>(1, client.bottom);
				view->setViewport({0, 0, w, h});
				camera->setProjection(55.0, static_cast<double>(w) / h, 0.05, 6000.0, Camera::Fov::VERTICAL);
				camera->lookAt(eye, centre, double3(0, 1, 0));
				update_visibility(float3(eye));
				if (++frame_number % 120 == 1)
				{
					log::info("native view: frame {} - {} of {} renderables visible, {} triangles before frustum culling",
					    frame_number, visible_count, renderables.size(), visible_triangles);
				}
				if (renderer->beginFrame(swap_chain))
				{
					renderer->render(view);
					renderer->endFrame();
				}
				else
				{
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
				}
			}
			destroy_engine();
		}

		LRESULT handle(UINT message, WPARAM wparam, LPARAM lparam)
		{
			switch (message)
			{
			case WM_LBUTTONDOWN:
			case WM_RBUTTONDOWN:
			case WM_MBUTTONDOWN:
				SetFocus(window);
				SetCapture(window);
				drag_button = message == WM_LBUTTONDOWN ? 1 : message == WM_RBUTTONDOWN ? 2 : 3;
				last_mouse = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
				if (drag_button == 2)
				{
					std::lock_guard lock(camera_mutex);
					flying = true;
				}
				return 0;
			case WM_LBUTTONUP:
			case WM_RBUTTONUP:
			case WM_MBUTTONUP:
			{
				ReleaseCapture();
				drag_button = 0;
				std::lock_guard lock(camera_mutex);
				flying = false;
				return 0;
			}
			case WM_MOUSEMOVE:
			{
				if (!drag_button)
				{
					return 0;
				}
				const POINT p{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
				const double dx = p.x - last_mouse.x, dy = p.y - last_mouse.y;
				last_mouse = p;
				std::lock_guard lock(camera_mutex);
				if (drag_button == 1 || drag_button == 2)
				{
					yaw -= dx * 0.005;
					pitch = std::clamp(pitch + dy * 0.005, -1.5, 1.5);
					if (drag_button == 2)
					{
						const double3 eye = eye_locked();
						(void)eye;
					}
				}
				else
				{
					const double3 forward(-std::cos(pitch) * std::sin(yaw), -std::sin(pitch), -std::cos(pitch) * std::cos(yaw));
					const double3 right = normalize(cross(forward, double3(0, 1, 0)));
					const double3 up = cross(right, forward);
					const double scale = distance * 0.0015;
					target += (-right * dx + up * dy) * scale;
				}
				return 0;
			}
			case WM_MOUSEWHEEL:
			{
				std::lock_guard lock(camera_mutex);
				const double steps = GET_WHEEL_DELTA_WPARAM(wparam) / 120.0;
				distance = std::clamp(distance * std::pow(0.85, steps), 0.5, 5000.0);
				return 0;
			}
			case WM_KEYDOWN:
			case WM_KEYUP:
			{
				std::lock_guard lock(camera_mutex);
				keys[wparam & 0xFF] = message == WM_KEYDOWN;
				return 0;
			}
			case WM_KILLFOCUS:
			{
				std::lock_guard lock(camera_mutex);
				std::fill(std::begin(keys), std::end(keys), false);
				flying = false;
				return 0;
			}
			case WM_ERASEBKGND:
				return 1;
			default:
				break;
			}
			return DefWindowProcW(window, message, wparam, lparam);
		}

		static LRESULT CALLBACK proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
		{
			if (message == WM_NCCREATE)
			{
				SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams));
			}
			auto* self = reinterpret_cast<impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
			if (self && self->window)
			{
				return self->handle(message, wparam, lparam);
			}
			return DefWindowProcW(hwnd, message, wparam, lparam);
		}
	};

	native_view::native_view() : impl_(std::make_unique<impl>()) {}

	native_view::~native_view() { destroy(); }

	bool native_view::create(const HWND parent)
	{
		WNDCLASSEXW description{};
		description.cbSize = sizeof(description);
		description.lpfnWndProc = &impl::proc;
		description.hInstance = GetModuleHandleW(nullptr);
		description.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
		description.lpszClassName = k_class_name;
		description.style = CS_OWNDC;
		RegisterClassExW(&description);
		impl_->window = CreateWindowExW(0, k_class_name, L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 16, 16, parent, nullptr,
		    GetModuleHandleW(nullptr), impl_.get());
		if (!impl_->window)
		{
			log::error("native view: child window failed ({})", GetLastError());
			return false;
		}
		impl_->running = true;
		for (int i = 0; i < k_decode_threads; ++i)
		{
			impl_->decoders.emplace_back([this] { impl_->decoder_loop(); });
		}
		impl_->thread = std::thread([this] { impl_->render_loop(); });
		return true;
	}

	void native_view::destroy()
	{
		if (!impl_ || !impl_->running)
		{
			return;
		}
		impl_->running = false;
		impl_->queue_signal.notify_all();
		impl_->texture_signal.notify_all();
		if (impl_->thread.joinable())
		{
			impl_->thread.join();
		}
		for (auto& t : impl_->decoders)
		{
			if (t.joinable())
			{
				t.join();
			}
		}
		impl_->decoders.clear();
		if (impl_->window)
		{
			DestroyWindow(impl_->window);
			impl_->window = nullptr;
		}
	}

	void native_view::set_rect(const int x, const int y, const int width, const int height)
	{
		if (impl_->window)
		{
			SetWindowPos(impl_->window, HWND_TOP, x, y, std::max(1, width), std::max(1, height), SWP_NOACTIVATE);
		}
	}

	void native_view::set_visible(const bool visible)
	{
		impl_->shown = visible;
		if (impl_->window)
		{
			ShowWindow(impl_->window, visible ? SW_SHOWNA : SW_HIDE);
			if (visible)
			{
				SetWindowPos(impl_->window, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
			}
		}
		impl_->queue_signal.notify_one();
	}

	bool native_view::visible() const { return impl_->shown; }

	void native_view::load(std::shared_ptr<const scene::scene> scene)
	{
		impl_->post([this, scene] {
			if (impl_->engine && scene != impl_->loaded)
			{
				impl_->build_scene(scene);
			}
		});
	}

	void native_view::set_lighting(const lighting& light)
	{
		impl_->post([this, light] {
			impl_->light = light;
			if (impl_->engine)
			{
				impl_->apply_lighting();
			}
		});
	}

	void native_view::set_camera(const double eye[3], const double target[3])
	{
		std::lock_guard lock(impl_->camera_mutex);
		const double3 e(eye[0], eye[1], eye[2]), t(target[0], target[1], target[2]);
		const double3 offset = e - t;
		impl_->target = t;
		impl_->distance = std::max(0.5, length(offset));
		impl_->pitch = std::asin(std::clamp(offset.y / impl_->distance, -1.0, 1.0));
		impl_->yaw = std::atan2(offset.x, offset.z);
	}

	void native_view::set_detail(const double min_size_over_distance)
	{
		impl_->post([this, min_size_over_distance] { impl_->detail = min_size_over_distance; });
	}
}
