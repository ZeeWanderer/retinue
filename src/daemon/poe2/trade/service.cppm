module;
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <uv.h>

export module retinue.daemon.poe2.trade.service;
import retinue.operations;
import retinue.document;
import retinue.compute;
import retinue.daemon.http;
import retinue.daemon.jobs;
import retinue.daemon.reads;

export namespace retinue::service
{
	class Trade
	{
		struct State;
		std::unique_ptr<State> state_;

	public:
		Trade();
		~Trade();
		using Report = std::function<void(Check)>;
		void start(uv_loop_t&, Jobs&, Http&, Reads&, std::uint64_t, std::string, bool managed, Report);
		void read(std::uint64_t, trade::Request, std::string observed);
		void tick();
		void stop();
	};
} // namespace retinue::service

namespace retinue::service::trade
{
	enum class Section
	{
		leagues,
		filters,
		items,
		stats,
		currencies,
		count
	};
	struct Index
	{
		Section section{};
		std::vector<Choice> entries;
		std::vector<std::string> search_keys;
		std::map<std::string, std::vector<unsigned>, std::less<>> matches;
		std::map<std::string, unsigned, std::less<>> by_id;
	};
	using Pin = std::shared_ptr<Index const>;
	struct Details;
	struct Enrichment
	{
		std::shared_ptr<Details const> data;
		bool loading{}, stale{};
	};
	class Ranking
	{
		struct State;
		std::unique_ptr<State> state_;

	public:
		Ranking(uv_loop_t&, Jobs&, Http&, std::string cache, std::string origin);
		~Ranking();
		void acquire(bool refresh, bool wait, compute::Completion<Enrichment>);
		void retire();
		void stop();
	};
	struct Book
	{
		Enrichment details;
		std::array<Pin, unsigned(Section::count)> pins;
		bool incomplete{};
		Index const& operator[](Section section) const;
		bool base_has_tag(std::string const& name, std::string const& tag) const;
	};
	struct Intent
	{
		Request input;
		std::string observed;
		std::string error;
		std::optional<Draft> imported;
		Collection decoded;
		Draft const* comparison() const;
		Collection const* collection() const;
	};
	struct Query
	{
		Reply reply;
		Pin currencies;
		std::vector<Modifier> factors;
		std::string body;
		bool exchange{};
		bool refresh{}, automatic{};
		std::vector<std::string> have, want;
	};
	struct Results
	{
		Reply reply;
		std::vector<std::string> ids;
		std::string_view problem;
	};
	using ResultPin = std::shared_ptr<Results const>;
	std::string clean(std::string_view);
	std::string lower(std::string);
	std::string compact_key(std::string_view);
	std::string escape(std::string_view);
	bool token(std::string_view, std::size_t limit = 256);
	std::string shape(std::string_view);
	bool resolve(Modifier&, Index const&);
	std::optional<Section> section_for(std::string_view);
	std::string category(std::string_view);
	Pin index(Section, std::string_view);
	enum class ItemPurpose
	{
		inspect,
		evaluate,
		estimate,
		listing
	};
	std::optional<Item> inspect(std::string_view, Book const&, ItemPurpose, std::span<Recipe const> recipes = {});
	void enrich(Item&, Book const&, std::string const& base);
	void properties(Item&, ItemPurpose);
	double maximum_quality(Item const&);
	bool locked(Item const&);
	void derive(Item&, Index const& stats);
	std::optional<double> warning_roll(std::string_view);
	std::optional<std::string> prediction_line(std::string_view);
	void profiles(Item&, Book const&, std::span<Recipe const>);
	Query prepare(Intent const&, Book const&);
	Results results(Query const&, std::string_view);
	std::vector<Listing> listings(std::string_view, bool& valid);
	std::string encode_link(std::string_view, bool, std::string_view);
	std::optional<Draft> decode_link(std::string_view);
	Collection decode_share(std::string_view);
	std::string encode_share(std::string_view);
	bool valid_collection(Collection const&);
	bool shared_query(json::Object, Draft const&, Book const&);
	void convert(Reply&, Collection const&, bool preview, Book const&);
	std::string history_path(std::string_view);
	std::optional<unsigned> prediction_frame(Item const&);
	std::string prediction(Item const&, Index const&, std::string const&, bool);
	void price_rows(Reply&, Prices const&, std::string_view, Index const*);
	void estimate(Reply&, std::string_view, std::span<Modifier const>);
} // namespace retinue::service::trade
