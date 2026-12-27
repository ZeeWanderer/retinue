module;
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

export module retinue.wfgui.app:lookup;
export import retinue.wfgui.shell.navigation;
export import retinue.surface;

export namespace retinue::wfgui
{
	// An active lookup is independent of the item and variant beneath it.
	struct MarketLookup
	{
		using Rows = std::vector<MarketItem>;
		ui::TextInput editor;
		ui::FocusState<> editing;
		ui::Observable<std::string> text{""}, term{""};
		ui::Observable<Feed<Rows>> matches{{}};
		ui::Observable<std::optional<unsigned>> selected{std::nullopt};
		std::uint64_t submission{};

		void find();
		void request(bool submit);
		void dismiss();
		void publish(Feed<Rows> const&);
		void move(bool forward);
		ui::Binding<std::string> binding();
	};

	std::string trade_whisper(service::PublicBook::Offer const&, std::string_view item, service::OrderSide);
} // namespace retinue::wfgui
