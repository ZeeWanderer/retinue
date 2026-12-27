module;
#include <memory>
#include <string>

module retinue.wfgui.app:confirm_cleanup_p;
import :model;
import :style_p;
import :cache_storage_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct ConfirmCleanup : View
	{
		std::shared_ptr<service::ArtworkUsage const> usage;
		auto body() const
		{
			auto w = app();
			bool local = w->thumbnails->value == usage;
			return VStack({.spacing = 15})
			{
				label(local ? "Clear thumbnails?" : "Clear downloaded images?", 20);
				label(byte_count(usage->bytes) + " for Warframe", 15, gold);
				label(local ?
						  "Thumbnails will be rebuilt as needed. Downloaded images are kept." :
						  "Images will download again as needed. Thumbnails and images used by other games are kept.",
					14)
					.multiline()
					.width(346);
				HStack({.spacing = 8})
				{
					Button("Cancel", [w] { w->navigate([](Navigation& n) { n.escape(); }); }).buttonStyle(Pill{116});
					Button("Clear", [w] { w->confirm_cleanup(); }).buttonStyle(Pill{140, true});
				};
			}
			.padding(22)
				.background(panel, {.cornerRadius = 10})
				.border(hover, {.cornerRadius = 10})
				.inspectionID<"settings.confirm">()
				.blocksPointerEvents();
		}
	};
} // namespace retinue::wfgui::views
