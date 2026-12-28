#pragma once
#include <memory>
#include <string>

#include <windows.h>

namespace map_tool::scene
{
	struct scene;
}

namespace map_tool::render
{
	struct lighting
	{
		double sun_azimuth = 150, sun_elevation = 60;
		double sun_intensity = 2.6;
		double sun_color[3] = {1, 0.96, 0.88};
		double ambient = 1.1;
		double exposure = 1.0;
		double fog_density = 0;
	};

	class native_view
	{
	public:
		native_view();
		~native_view();
		native_view(const native_view&) = delete;
		native_view& operator=(const native_view&) = delete;

		bool create(HWND parent);
		void destroy();

		void set_rect(int x, int y, int width, int height);
		void set_visible(bool visible);
		bool visible() const;

		void load(std::shared_ptr<const scene::scene> scene);
		void set_lighting(const lighting& light);
		void set_camera(const double eye[3], const double target[3]);
		void set_detail(double min_size_over_distance);

		struct impl;

	private:
		std::unique_ptr<impl> impl_;
	};
}
