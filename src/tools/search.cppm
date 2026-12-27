module;
#include <algorithm>
#include <array>
#include <cstddef>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <yyjson.h>

export module retinue.tools.search;
export import retinue.tools.output;

export namespace retinue::tools
{
	struct SearchResult
	{
		std::string name;
		std::optional<service::DatasetPage> page;
		std::string error;
		std::optional<service::ReadDataset> next{};
	};

	// These are search scopes, not an enumeration of the registry. Adding a
	// projection must never silently put it into a broad query.
	inline constexpr std::array<std::string_view, 6> default_search{
		"world", "mods", "items", "codex", "enemies", "drops"};
	inline constexpr std::array<std::string_view, 6> extra_search{
		"player", "market", "diagnostics", "incidents", "captures", "logs"};

	void catalog(json::Object out, Audience access)
	{
		auto* list = out.array("datasets");
		for (auto& table : service::query::datasets())
			if (visible(table, access)) write(out.add(list), table);
		auto* defaults = out.array("default");
		auto* all = access == Audience::catalog ? nullptr : out.array("all");
		for (auto name : default_search)
		{
			yyjson_mut_arr_add_strn(out.doc(), defaults, name.data(), name.size());
			if (all) yyjson_mut_arr_add_strn(out.doc(), all, name.data(), name.size());
		}
		if (all)
			for (auto name : extra_search) yyjson_mut_arr_add_strn(out.doc(), all, name.data(), name.size());
	}

	inline Status select_language(std::span<service::ReadDataset> queries, std::string const& language)
	{
		if (language.empty()) return {};
		bool selected = false;
		for (auto& op : queries)
			if (op.dataset == "announcements")
			{
				op.language = language;
				if (!op.valid_language()) return fail(Errc::invalid, "invalid announcement language");
				selected = true;
			}
		if (!selected) return fail(Errc::invalid, "language requires announcements");
		return {};
	}

	struct SnapshotFiles
	{
		std::optional<service::WorldFile> world, trader;

		Status bind(std::span<service::ReadDataset> queries, bool require_match = true) const
		{
			if (!world && !trader) return {};
			bool used_world = false, used_trader = false;
			for (auto& op : queries)
			{
				auto* schema = service::query::dataset(op.dataset);
				if (!schema || !schema->supports_snapshot()) continue;
				bool stock = op.dataset == "trader-items";
				(stock ? used_trader : used_world) = true;
				op.snapshot = stock ? trader : world;
			}
			if (require_match && world && !used_world)
				return fail(Errc::invalid, "--world-file requires a world dataset");
			if (require_match && trader && !used_trader)
				return fail(Errc::invalid, "--trader-file requires trader-items");
			return {};
		}
	};

	struct CatalogRoots
	{
		SnapshotFiles snapshots;
		std::string exports, knowledge;
		std::vector<std::string> files;
		bool include_excluded{};

		Status bind(std::span<service::ReadDataset> queries, Audience audience) const
		{
			bool official = false, community = false, items = false, codex = false;
			for (auto& query : queries)
			{
				auto& name = query.dataset;
				if (name == "items" || name == "mods" || name == "codex")
				{
					official = true;
					items |= name == "items";
					codex |= name == "codex";
					auto select = name == "items" && !files.empty();
					auto hidden = name == "codex" && include_excluded;
					if (exports.empty() && !select && !hidden) continue;
					auto& local = query.local.emplace();
					local.directory = exports;
					if (select) local.files = files;
					local.include_excluded = hidden;
				}
				else if (name == "enemies" || name == "drops")
				{
					community = true;
					if (!knowledge.empty()) query.local.emplace().directory = knowledge;
				}
			}
			// MCP roots are session defaults. Terminal flags describe this query only.
			if (audience == Audience::terminal)
			{
				if (!exports.empty() && !official)
					return fail(Errc::invalid, "--exports-dir requires mods, items or codex");
				if (!knowledge.empty() && !community)
					return fail(Errc::invalid, "--knowledge-dir requires enemies or drops");
				if (!files.empty() && !items) return fail(Errc::invalid, "--export-file requires items");
				if (include_excluded && !codex) return fail(Errc::invalid, "--include-excluded requires codex");
			}
			return snapshots.bind(queries, audience == Audience::terminal);
		}
	};

	class Search
	{
		struct Flight
		{
			std::size_t index{};
			std::optional<Invocation> call;
		};
		std::string path_;
		std::vector<service::ReadDataset> requests_;
		Deadline deadline_;
		Audience audience_;
		std::vector<SearchResult> results_;
		std::array<Flight, 4> running_;
		std::size_t next_{};

		Search(std::string path, Deadline until, Audience audience)
			: path_(std::move(path)), deadline_(until), audience_(audience)
		{
		}

		bool include(std::string_view name)
		{
			auto* schema = service::query::dataset(name);
			if (!schema || !visible(*schema, audience_)) return false;
			if (!std::ranges::contains(results_, name, &SearchResult::name))
				results_.push_back({std::string(name), {}, {}});
			return true;
		}

	public:
		static Result<Search> start(std::string path, service::ReadDataset query,
			std::vector<std::string> const& selection, Deadline until, Audience audience,
			CatalogRoots const& roots = {})
		{
			Search task(std::move(path), until, audience);
			if (selection.empty() || selection.size() > 32) return fail(Errc::invalid, "expected 1 to 32 datasets");
			for (auto& key : selection)
			{
				if (key == "default" || key == "all")
				{
					for (auto name : default_search)
						if (!task.include(name)) return fail(Errc::invalid, "unavailable default source");
					if (key == "all")
						for (auto name : extra_search)
							if (!task.include(name)) return fail(Errc::invalid, "unavailable dataset in all");
				}
				else if (!task.include(key)) return fail(Errc::invalid, "unknown or unavailable dataset");
			}
			if (!query.view.empty() && !std::ranges::contains(task.results_, "player", &SearchResult::name))
				return fail(Errc::invalid, "view requires player");
			for (auto& entry : task.results_)
			{
				auto& op = task.requests_.emplace_back(query);
				op.dataset = entry.name;
				if (op.dataset != "player") op.view.clear();
				op.language.clear();
			}
			if (auto ok = select_language(task.requests_, query.language); !ok) return std::unexpected(ok.error());
			if (auto ok = roots.bind(task.requests_, audience); !ok) return std::unexpected(ok.error());
			return task;
		}

		// A watch is an ordered list of independent predicates, not a set of sources.
		static Result<Search> batch(
			std::string path, std::vector<service::ReadDataset> requests, Deadline until, Audience audience)
		{
			Search task(std::move(path), until, audience);
			if (requests.empty() || requests.size() > 32) return fail(Errc::invalid, "expected 1 to 32 queries");
			for (auto& op : requests)
			{
				auto* schema = service::query::dataset(op.dataset);
				if (!schema || !visible(*schema, audience))
					return fail(Errc::invalid, "unknown or unavailable dataset");
				task.results_.push_back({op.dataset, {}, {}});
			}
			task.requests_ = std::move(requests);
			return task;
		}

		bool advance()
		{
			bool complete = true;
			for (auto& slot : running_)
			{
				while (slot.call || next_ < results_.size())
				{
					if (!slot.call)
					{
						slot.index = next_++;
						auto& entry = results_[slot.index];
						auto call = Invocation::start(path_, std::move(requests_[slot.index]), deadline_, audience_);
						if (!call)
						{
							entry.error = call.error().operation;
							continue;
						}
						slot.call.emplace(std::move(*call));
					}
					auto reply = slot.call->advance();
					if (reply && !*reply)
					{
						complete = false;
						break;
					}
					auto& entry = results_[slot.index];
					if (!reply) entry.error = reply.error().operation;
					else if (!**reply) entry.error = service::describe((**reply).error());
					else
					{
						entry.page.emplace(std::get<service::DatasetPage>(std::move(***reply)));
						if (audience_ != Audience::terminal) entry.next = slot.call->continuation(*entry.page);
					}
					slot.call.reset();
				}
			}
			return complete;
		}
		Deadline deadline() const
		{
			return deadline_;
		}
		void watch(session::Poll& poll) const
		{
			for (auto& slot : running_)
				if (slot.call) slot.call->watch(poll);
		}
		Status wait()
		{
			session::Poll poll;
			while (!advance())
			{
				poll.clear();
				watch(poll);
				if (auto ok = poll.wait(deadline_); !ok) return ok;
			}
			return {};
		}
		auto const& results() const&
		{
			return results_;
		}
		auto results() &&
		{
			return std::move(results_);
		}
		bool failed() const
		{
			return std::ranges::none_of(results_, [](auto& row) { return row.page.has_value(); });
		}
	};

	template <class Next>
	void write(json::Object out, Search const& task, Next add_next)
	{
		auto* array = out.array("results");
		for (auto& result : task.results())
		{
			auto row = out.add(array);
			row.text("dataset", result.name);
			if (result.page)
			{
				write(row, *result.page);
				if (result.next) add_next(row, *result.next);
			}
			else row.text("error", result.error);
		}
	}

	void write(json::Object out, Search const& task)
	{
		write(out, task, [](json::Object, service::ReadDataset const&) {});
	}
} // namespace retinue::tools
