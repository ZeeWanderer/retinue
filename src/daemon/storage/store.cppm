module;
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <sqlite3.h>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

export module retinue.daemon.storage.store;
export import retinue.operations;

export namespace retinue::service
{
	struct EffectIntent
	{
		std::string scope, identity, intent, desired;
	};
	struct Import
	{
		std::optional<std::string> notifications, builds;
		static Result<Import> discover();
	};

	struct PlanEvidence
	{
		std::uint64_t equipment{}, mods{}, copy{};
		std::string instance{};
		bool operator==(PlanEvidence const&) const = default;
	};

	struct HistoryRecords
	{
		struct Incident
		{
			Incidents::Issue issue;
			std::optional<std::uint64_t> resolved;
		};
		struct Capture
		{
			CaptureStatus status;
			bool result;
			std::uint64_t updated_ms;
		};
		std::uint64_t revision{};
		std::vector<Incident> issues;
		std::vector<Capture> captures;
		std::string equipment_error;
	};

	struct ResolutionIssue
	{
		std::string scope, kind, identity, name, collection, reason, fallback, category, attempts, catalog;
		std::uint64_t count{}, first{}, last{};
	};
	struct ResolutionAudit
	{
		std::uint64_t observation{}, revision{}, subject{};
		std::vector<ResolutionIssue> issues;
	};
	struct ResolutionRecords
	{
		std::vector<ResolutionIssue> issues;
		std::uint64_t revision{}, stale_ms{};
	};

	class Store
	{
		struct Database;
		std::unique_ptr<Database> db_;
		explicit Store(std::unique_ptr<Database>);

	public:
		~Store();
		enum class Access
		{
			probe,
			existing
		};
		static Result<std::unique_ptr<Store>> open(std::string const& path, Access access);
		static Status initialize(std::string const& directory, int root, std::optional<Import> const& source);
		Answer groups(ReadBuilds const&) const;
		Answer current(BuildReceipt const&) const;
		Answer commit(EditBuild const&, bool& changed);
		Answer save_plan(FormaPlan value, PlanEvidence evidence, std::stop_token valid, bool& changed);
		Answer read_plan(ReadPlan const& key, PlanEvidence& evidence) const;
		Answer discard_plan(ReadPlan const& key, bool& changed);
		Answer retire_plans(std::function<bool(PlanEvidence const&)> const& invalid, bool& changed);
		Answer effect(std::string const& scope, std::string const& id, std::string const& intent = {}) const;
		Answer reserve(EffectIntent const&);
		Answer settle(std::string const& scope, std::string const& id, EffectState);
		Answer reconcile(std::string const& scope, std::string const& observed, std::string const& anonymous);
		Answer record(Game, ReportHealth const&);
		Answer incidents(Game) const;
		Answer records(Game, bool captures, HistoryRecords&) const;
		Answer artwork(std::vector<ResolutionIssue> const&);
		Answer diagnostics(ResolutionAudit const&, ResolutionRecords&);
		Outcome load(std::uint64_t epoch) const;
		Outcome commit(std::uint64_t epoch, SetNotifications const&);

	private:
		// Bound both the number of expanded defaults and the largest possible reply.
		static constexpr unsigned max_filters = 512;
		static constexpr unsigned max_field = 1024;
		static_assert(max_filters * (4 * max_field + 32) + 128 < max_reply);
		static Result<Notifications> read_policy(std::string const& path);
		struct Group
		{
			std::int64_t revision;
			std::string document;
		};
		using Groups = std::map<std::string, Group>;
		struct Initial
		{
			Notifications const& policy;
			Groups const& groups;
		};
		static Result<std::unique_ptr<Store>> open(std::string const&, Access, Initial const*);
		static Result<Groups> read_groups(std::string const&);
		Outcome read_filters(Notifications) const;
		static Status seed(sqlite3*, Notifications const&, Groups const&);
		Status verify_groups(Groups const&) const;
	};
} // namespace retinue::service

namespace retinue::service
{
	struct Store::Database
	{
		sqlite3* handle{};
		int version{};
		struct Revisions
		{
			std::uint64_t incidents{1}, captures{1};
		};
		std::map<Game, Revisions> revisions;
		std::uint64_t resolution_revision{1};
		~Database();
	};
	struct Transaction
	{
		sqlite3* db;
		~Transaction();
	};
	using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;
	Statement prepare(sqlite3*, char const*);
	bool run(sqlite3*, char const*);
	bool bind(sqlite3_stmt*, int, std::string const&);
	inline constexpr auto failed = std::unexpected(Fault::storage);
	std::optional<std::int64_t> issued(std::string_view);
} // namespace retinue::service
