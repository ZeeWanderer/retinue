module;
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

export module retinue.poe2.companion.trade;
export import retinue.poe2.companion.client;
export import retinue.poe2.companion.workspace;

export namespace retinue::poe2::companion
{
	struct Destination
	{
		std::string url, key;
	};
	std::optional<Destination> trade_site(std::string_view path, std::string_view language, bool live);
	using Operation = decltype(trade::Request::operation);
	inline constexpr std::array<std::string_view, 9> languages{
		"english", "french", "german", "japanese", "portuguese", "russian", "spanish", "thai", "turkish"};
	enum class Interest : unsigned
	{
		item,
		detail,
		estimate,
		factors,
		prices,
		restore,
		search,
		page,
		rates,
		catalog,
		metadata,
		listing_stats,
		link,
		share,
		count
	};
	enum class Picker
	{
		none,
		league,
		base,
		stat,
		have,
		want,
		currency,
		status,
		indexed,
		rarity,
		condition,
		group_mode,
		stat_option
	};
	std::string_view opposite_condition(std::string_view);

	struct Demand
	{
		std::uint64_t revision{};
		std::optional<Operation> request;
	};

	struct Quota
	{
		double usage{};
		std::uint64_t seconds{};
		bool operator==(Quota const&) const = default;
	};

	class TradeBudget
	{
		std::uint64_t stamp_{}, peak_{};
		Time sampled_{}, retry_{};
		std::vector<trade::Window> windows_;

	public:
		void observe(trade::Reply&, Time);
		Time retry_at() const
		{
			return retry_;
		}
		Quota display(Time) const;
		std::optional<Time> expiry(Time) const;
	};

	struct LiveSearch
	{
		std::string name, color;
	};
	struct LiveResult
	{
		LiveSearch search;
		std::string url;
	};
	enum class SearchMode
	{
		edit,
		run,
		live
	};

	struct Equivalent
	{
		std::string currency;
		double amount;
	};

	struct ExchangeLine
	{
		unsigned seller{}, offer{};
		bool heading{};
		bool operator==(ExchangeLine const&) const = default;
	};

	// Rows are a projection over the immutable seller/offer indices of one reply.
	// Sorting and folding never move the quantities selected by the player.
	struct ExchangeBook
	{
		struct Seller
		{
			std::vector<unsigned> lots;
			bool collapsed{};
		};
		std::vector<Seller> sellers;
		std::shared_ptr<std::vector<ExchangeLine> const> rows;
		bool sortable{};
		void load(trade::Reply const&, trade::Draft const&, bool evaluate);
		void arrange(trade::Reply const&, trade::Draft const&, bool evaluate);
		std::vector<Equivalent> costs(trade::Listing const&, unsigned seller) const;
		std::string whisper(trade::Listing const&, unsigned seller) const;
	};

	enum class ModDisplay
	{
		compact,
		expanded,
		exact
	};
	struct ModDisclosure
	{
		ModDisplay mode;
		unsigned hidden{};
		std::string_view exact{};
		bool include(trade::Modifier const&, bool selected);
		std::optional<ModDisplay> next() const;
		std::string label() const;
	};

	class Trade
	{
		enum class Order
		{
			provider,
			ascending,
			descending
		};
		struct Comparison
		{
			Order order{};
			std::vector<std::string> currencies;
			std::vector<trade::Reply::Rate> rates;
			std::string common;
			std::vector<double> equivalents;
			std::shared_ptr<std::vector<unsigned> const> indices;
		} comparison_;
		Order staging_order_{};
		std::array<Demand, unsigned(Interest::count)> slots_;
		std::uint64_t serial_{};
		std::optional<trade::Reply> staging_;
		std::optional<LiveSearch> live_;
		struct Replay
		{
			SearchMode mode;
			LiveSearch alert;
			std::optional<SavedItem> expected;
		};
		std::optional<Replay> replay_;
		std::shared_ptr<TradeBudget> budget_;
		Settings options_;
		std::string item_text_;
		bool evaluating_{}, details_requested_{}, comparison_dirty_{};
		void cancel(Interest);
		void submit(Interest, Operation);
		void predict();
		void page(trade::Reply const&);
		void result_failed(std::string);
		void inspected(trade::Reply, bool);
		bool supports(Rule const&) const;
		void copy_selection(bool broaden);
		void publish(trade::Reply, Order);
		void compare_listings();
		void rank_listings();

	public:
		Trade() : Trade(std::make_shared<TradeBudget>()) {}
		explicit Trade(std::shared_ptr<TradeBudget> const& budget) : budget_(budget) {}
		trade::Draft draft;
		std::optional<trade::Item> item;
		std::vector<trade::Choice> options, stat_info;
		unsigned active_group{}, option_row{};
		bool adding_group{};
		trade::Choice const* definition(std::string_view id) const;
		unsigned stat_count() const;
		std::optional<trade::Reply> results;
		ExchangeBook book;
		std::vector<trade::Price> estimates, prices;
		std::optional<trade::Reply> catalog;
		trade::Collection preview;
		std::optional<trade::Draft> imported;
		std::string transfer_message;
		std::optional<LiveResult> live_result;
		std::string message, result_error, clipboard, link;
		Picker picker{};
		std::string needle;
		bool expanded{}, exchange{}, stale{}, expanded_estimate{};
		std::uint64_t publication{}, draft_revision{};

		void close();
		void inspect(std::string text, bool evaluate, Settings const&);
		bool choosing_variant() const;
		bool choose_variant(unsigned index, Time);
		std::string const& item_name() const;
		void reset(trade::Draft);
		void restore(Saved const&, std::string league, Settings const&, SearchMode, Time);
		void changed();
		void reconcile_comparison(bool valid);
		std::shared_ptr<std::vector<unsigned> const> listing_order() const;
		std::optional<Equivalent> equivalent(unsigned index) const;
		void add_listing_stats(unsigned index);
		void select(unsigned index);
		void toggle_estimate();
		void apply_suggestions();
		Profiles const& profiles() const
		{
			return options_.profiles;
		}
		bool available(Rule const&) const;
		ModDisplay mod_display{};
		std::optional<ProfileId> profile;
		trade::Bounds bounds(trade::Modifier const&) const;
		void preset(ProfileId, Settings const&);
		void preset(Profile which, unsigned id = 0)
		{
			preset({which, id}, options_);
		}
		trade::Filter* filter(std::string_view id);
		std::string const& filter_id(trade::Modifier const&) const;
		void cancel_catalog()
		{
			cancel(Interest::catalog);
			catalog.reset();
		}
		void pick(Picker, std::string filter = {}, unsigned offset = 0);
		bool currency_side() const
		{
			return picker == Picker::have || picker == Picker::want;
		}
		auto const& side(Picker side) const
		{
			return side == Picker::want ? draft.want : draft.have;
		}
		bool opposite_currency(std::string_view id) const;
		void clear_side();
		void choose(unsigned row);
		void search(Time, bool refresh = false, bool automatic = false, std::optional<LiveSearch> live = {});
		static bool page_due(std::size_t count, double end, bool scrolled, bool fits);
		bool request_page();
		bool visible_rows(double end, bool scrolled, bool fits)
		{
			return results && page_due(results->listings.size(), end, scrolled, fits) && request_page();
		}
		void sort(std::string key, Time);
		void cancel_transfer();
		void receive(std::string);
		void share(trade::Collection);
		void url();
		Time not_before(Interest) const;
		bool busy(Interest i) const
		{
			return slots_[unsigned(i)].request.has_value();
		}
		bool fetching() const
		{
			return busy(Interest::search) || busy(Interest::page);
		}
		Demand const& interest(Interest i) const
		{
			return slots_[unsigned(i)];
		}
		void deliver(Interest, trade::Reply, Time);
	};

	class TradePort
	{
		struct Slot
		{
			session::Read read;
			std::uint64_t sent{};
		};
		std::array<Slot, unsigned(Interest::count)> slots_;

	public:
		bool advance(Trade&, Time);
		void watch(Trade const&, session::Poll&, std::optional<Time>&, Time) const;
	};
} // namespace retinue::poe2::companion
