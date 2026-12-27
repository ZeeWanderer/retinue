module;

module retinue.wfgui.app:storage_p;
import :model;
import :style_p;
import :cache_storage_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct Storage : View
	{
		double width;
		auto body() const
		{
			auto w = app();
			auto layers = w->layer_bytes();
			return VStack({.alignment = HorizontalAlignment::leading})
			{
				HStack({.spacing = 10})
				{
					label("Storage", 19);
					tool("ui/refresh", "Refresh storage", [w] { w->refresh_storage(); })
						.disabled(w->storage->loading || w->thumbnails->loading);
				}
				.padding({.bottom = 8});
				VStack({.spacing = 6, .alignment = HorizontalAlignment::leading})
				{
					HStack({.spacing = 10})
					{
						label("Visible images", 15);
						Spacer();
						label(byte_count(w->mounted_bytes()), 14, muted);
						label("In use", 13, muted).width(82);
					}
					.frame({.width = width - 28, .height = 36});
					Rectangle{}.fill(hover).frame({.width = width - 28, .height = 1});
					HStack({.spacing = 10})
					{
						label("Render layers", 15);
						Spacer();
						label(byte_count(layers), 14, muted);
						Button("Clear", [w] { w->clear_layers(); })
							.buttonStyle(Pill{82})
							.disabled(!layers)
							.help("Release reusable layers in this window");
					}
					.frame({.width = width - 28, .height = 36});
					Rectangle{}.fill(hover).frame({.width = width - 28, .height = 1});
					CacheStorage{.width = width - 28, .local = false};
					Rectangle{}.fill(hover).frame({.width = width - 28, .height = 1});
					CacheStorage{.width = width - 28, .local = true};
				}
				.padding({.top = 8, .trailing = 14, .bottom = 8, .leading = 14})
					.background(canvas, {.cornerRadius = 8});
			};
		}
	};
} // namespace retinue::wfgui::views
