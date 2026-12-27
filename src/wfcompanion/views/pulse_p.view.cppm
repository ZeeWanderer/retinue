module;
#include <cmath>
#include <string>
#include <utility>

module retinue.wf.overlay:pulse_p;
import :model;
import :style_p;

namespace retinue::wf::views
{
	using namespace ui;

	struct Pulse : View
	{
		double seconds;
		bool operator==(Pulse const&) const = default;
		auto body() const
		{
			auto ring = [&](double offset, unsigned rgb)
			{
				auto t = std::fmod(seconds * .52 + offset, 1.);
				auto a = unsigned(std::lround((1 - t) * 255));
				auto diameter = (t * 48 + 6);
				return Rectangle{}
				    .fill(Color{})
				    .frame({.width = diameter, .height = diameter})
				    .border({(a << 24) | rgb}, {.width = 6, .cornerRadius = diameter / 2});
			};
			return ZStack()
			{
				ring(0, 0x93dbe9);
				ring(.5, 0x689cc5);
			}
			.frame({.width = 56, .height = 56});
		}
	};
} // namespace retinue::wf::views
