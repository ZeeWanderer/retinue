module;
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
#include <yyjson.h>

export module retinue.daemon.warframe.world;
export import retinue.operations;
import retinue.daemon.http;
import retinue.daemon.reads;
import retinue.daemon.jobs;
import retinue.compute;
import retinue.daemon.query;
import retinue.daemon.warframe.catalog;

export namespace retinue::service
{
	class World
	{
		struct State;
		std::unique_ptr<State> state_;

	public:
		struct Edition
		{
			Cursor cursor;
			std::uint64_t stale_observed_ms;
			std::uint64_t world_revision{cursor.revision};
			Answer stamp(Answer) const;
		};
		struct Loadout
		{
			std::string_view status, warning;
			std::optional<std::int32_t> seed;
			bool offline{};
			std::map<std::string_view, std::string> choices;
		};
		struct ChallengeLabels;
		using Send = std::function<void(std::uint64_t, Answer)>;
		struct Document
		{
			Edition edition;
			std::shared_ptr<std::string const> bytes;
			std::shared_ptr<ChallengeLabels const> labels{};
			Answer challenges(
				compute::Team&, ReadDataset const&, query::Scan&, yyjson_val*, std::span<Loadout const>) const;
		};
		using Projection = std::function<void(std::uint64_t, ReadDataset, compute::Graph, compute::Product<Document>)>;
		World();
		~World();
		void start(uv_loop_t&, Jobs&, Http&, Reads&, ItemSource&, std::string const&, std::uint64_t, Send,
			std::function<void(char const*)>);
		void policy(Notifications const&, bool desktop);
		void read(std::uint64_t, ReadDataset, Projection = {});
		compute::Product<AssetNamesPin> cached_nodes(compute::Graph&) const;
		void refresh(std::uint64_t, RefreshKnowledge);
		void watch(std::uint64_t, Cursor);
		void calendar(std::uint64_t, Cursor);
		void cancel(std::uint64_t);
		void tick();
		void stop();
	};
} // namespace retinue::service

namespace retinue::service
{
	struct NodeLabel
	{
		std::string name, type;
	};
	using Nodes = std::shared_ptr<std::map<std::string, NodeLabel, std::less<>> const>;
	struct Schedule
	{
		std::uint64_t cetus{};
		std::vector<Calendar::Entry> windows;
	};
	struct Observation
	{
		std::vector<Fissure> items;
		Nodes nodes;
		std::optional<Schedule> schedule;
		std::shared_ptr<std::string const> document;
		bool missions_valid{};
	};
	Nodes decode_nodes(std::string const&);
	Result<Observation> decode_world(std::shared_ptr<std::string const> const&, std::uint64_t as_of_ms = 0);
	namespace world_data
	{
		enum class Vocabulary
		{
			language,
			faction,
			sortie,
			syndicate,
			upgrade
		};
		struct Term
		{
			std::string name, description, faction;
		};
		struct Dictionary
		{
			Vocabulary vocabulary;
			std::uint64_t revision;
			std::map<std::string, Term, std::less<>> entries;
		};
		using DictionaryPin = std::shared_ptr<Dictionary const>;
		DictionaryPin decode_dictionary(Vocabulary, std::string const&);
		struct Labels
		{
			std::vector<DictionaryPin> sources;
			Term const* find(std::string_view, Vocabulary = Vocabulary::language) const;
			std::string name(std::string_view, Vocabulary = Vocabulary::language) const;
		};
		std::string tier(std::string_view);
		std::string mission(std::string_view, std::string_view);
		Answer activities(compute::Team&, ReadDataset const&, query::Scan&, yyjson_val*, Nodes const&, Labels const&,
			ItemPin const&, ModPin const&, std::span<World::Loadout const> = {});
		Answer teshin(compute::Team&, ReadDataset const&, Cursor);
	} // namespace world_data
	struct World::ChallengeLabels
	{
		Nodes nodes;
		world_data::Labels terms;
	};
	Answer world_records(compute::Team&, ReadDataset const&, Cursor, std::string const&, Nodes const&,
		world_data::Labels const&, ItemPin const&, ModPin const&);
	Observation resolve_world(Observation, Nodes const&);
	std::uint64_t project_calendar(Calendar&, Schedule const&, std::uint64_t);
	std::string alert_text(Fissure const&);
} // namespace retinue::service
