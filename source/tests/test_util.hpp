#pragma once
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace test
{
	inline int failures = 0;

	inline int exit_code(const char* name)
	{
		if (failures)
		{
			std::printf("%s: %d check(s) failed\n", name, failures);
			return 1;
		}
		std::printf("%s: ok\n", name);
		return 0;
	}

	inline bool near(const double a, const double b, const double eps = 1e-4) { return std::fabs(a - b) <= eps; }
}

#define CHECK(expr)                                                                       \
	do                                                                                    \
	{                                                                                     \
		if (!(expr))                                                                      \
		{                                                                                 \
			std::printf("%s(%d): CHECK failed: %s\n", __FILE__, __LINE__, #expr);         \
			++test::failures;                                                             \
		}                                                                                 \
	} while (false)
