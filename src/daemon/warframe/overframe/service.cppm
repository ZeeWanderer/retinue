module;
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <uv.h>

export module retinue.daemon.warframe.overframe.service;
import retinue.compute;
import retinue.operations;
import retinue.daemon.http;
import retinue.daemon.jobs;
import retinue.daemon.reads;

export namespace retinue::service
{
	class Overframe
	{
		struct State;
		std::unique_ptr<State> state_;

	public:
		Overframe();
		~Overframe();
		void start(uv_loop_t&, Jobs&, Http&, Reads&, std::uint64_t, std::string const&);
		void read(std::uint64_t, OverframeSession);
		void cancel(std::uint64_t);
		void read(std::uint64_t, ReadDataset);
		void read(std::uint64_t, BrowseBuilds);
		void read(std::uint64_t, PreviewBuild);
		void tick();
		void stop();
	};
} // namespace retinue::service

namespace retinue::service::overframe
{
	struct Manifest
	{
		std::string items, mods, rivens;
	};
	struct Equipment
	{
		struct Row
		{
			std::string definition, name, layout;
			unsigned slots;
		};
		Manifest manifest;
		Cursor cursor;
		std::map<unsigned, Row> rows;
		std::map<std::string, unsigned, std::less<>> by_definition;
	};
	struct Upgrade
	{
		std::string definition, name, polarity, variant, rarity;
		bool arcane{};
		std::optional<unsigned> base, limit;
		std::optional<std::vector<std::string>> elements;
	};
	using EquipmentPin = std::shared_ptr<Equipment const>;
	using Upgrades = std::map<unsigned, Upgrade>;
	using UpgradePin = std::shared_ptr<Upgrades const>;
	struct Catalog
	{
		EquipmentPin items;
		UpgradePin mods, rivens;
	};

	Result<std::string> runtime(HttpResponse const&);
	Result<Manifest> manifest(HttpResponse const&);
	Result<EquipmentPin> equipment(compute::Team&, Manifest const&, Cursor, HttpResponse const&);
	Result<UpgradePin> upgrades(compute::Team&, HttpResponse const&, bool);
	Answer profile(HttpResponse const&);
	Answer browse(HttpResponse const&, unsigned, Equipment const&, unsigned, std::uint64_t author);
	Answer preview(HttpResponse const&, std::uint64_t, Catalog const&);
} // namespace retinue::service::overframe
