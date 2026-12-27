module;
#include <algorithm>
#include <functional>
#include <string>
#include <utility>
#include <vector>

module retinue.poe2.companion.overlay:variant_choices_p;
import retinue.poe2.companion.presentation;
import :form_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	struct VariantChoices : View
	{
		double available;
		auto body() const
		{
			auto& m = windowState();
			auto& item = *m.trade_view.item;
			auto count = unsigned(item.variants.size());
			return ScrollView({.limit = {400, available}, .track = 2, .thumb = dim, .fit = ScrollFit::proposal}, m.rows)
			{
				VStack({.spacing = 8})
				{
					ForEach(indices((count + 2) / 3), std::identity{},
						[&](unsigned row)
						{
							return HStack({.spacing = 8})
							{
								ForEach(indices(std::min(3u, count - row * 3)), std::identity{},
									[&](unsigned column)
									{
										auto index = row * 3 + column;
										auto& name = item.variants[index];
										return Button(perform(&Model::choose_variant, index))
										{
											VStack({.spacing = 2})
											{
												caption(name, ink).minimumScaleFactor(.8).multiline().width(110);
												caption(item.base, dim).minimumScaleFactor(.8).width(110);
											}
											.frame({.width = 118, .height = 58}).clipped();
										}
										.buttonStyle(DropDownStyle{}).help(name);
									});
							};
						});
				}
				.width(398);
			};
		}
	};
} // namespace retinue::poe2::companion::views
