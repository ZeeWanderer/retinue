module;
#include <array>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
#include <uv.h>

export module retinue.daemon.warframe.stats.service;
import retinue.compute;
import retinue.operations;
import retinue.daemon.jobs;
import retinue.daemon.reads;
import retinue.daemon.http;
import retinue.daemon.storage.writes;
import retinue.daemon.warframe.exports;
import retinue.daemon.warframe.projections;

export namespace retinue::service
{
	class Statistics
	{
		struct State;
		std::unique_ptr<State> state_;

	public:
		Statistics();
		~Statistics();
		void start(uv_loop_t&, Jobs&, Reads&, Writes&, Projections const&, PublicExports&);
		void read(std::uint64_t, ReadStats);
		void invalidate();
		void tick();
		void stop();
	};
} // namespace retinue::service

namespace retinue::service::stats
{
	using Role = ReadStats::Role;
	using Loadout = ReadStats::Loadout;
	using Mode = BuildStats::Mode;
	using Selection = std::map<Role, Loadout>;
	using Inventory = std::shared_ptr<Stock const>;
	struct RequestData
	{
		Role target;
		Selection gear;
		unsigned armor{};
		bool bounds{};
		std::map<std::string, unsigned> effects;
		std::map<Role, std::string> slots;
		BuildStats result;
	};
	using Inputs = std::expected<RequestData, std::variant<Fault, std::string>>;

	enum class Family
	{
		rifle,
		pistol,
		shotgun,
		frame
	};
	struct Profile
	{
		std::string_view definition;
		Family family;
		std::string_view trigger{};
		unsigned pellets{};
		std::array<float, 3> physical{};
		bool dual{};
	};
	struct Base
	{
		Profile const* profile{};
		float health{}, shields{}, armor{}, energy{}, sprint{};
		float damage{}, chance{}, critical{}, status{}, rate{}, magazine{}, reload{};
		std::string digest;
		std::optional<unsigned> molecular_prime_slot{};
	};
	struct Bases
	{
		struct Label
		{
			std::string name;
			Role role;
		};
		std::map<std::string, Label, std::less<>> labels;
		std::map<std::string, Base> values;
	};
	using Pin = std::shared_ptr<Bases const>;
	Role category(std::string_view);
	Inputs resolve(ReadStats const&, Inventory const&, Answer const&, Pin const&, Pin const&);
	Profile const* profile(std::string_view);
	Result<Pin> decode(compute::Team&, HttpResponse const&, bool);

	enum Channel : unsigned
	{
		impact,
		puncture,
		slash,
		heat,
		cold,
		electricity,
		toxin,
		blast,
		radiation,
		gas,
		magnetic,
		viral,
		corrosive,
		channels
	};
	struct Effects
	{
		std::optional<unsigned> molecular_prime_rank{};
		float health{}, shields{}, armor{}, energy{}, sprint{}, health_flat{};
		float strength{}, duration{}, range{}, efficiency{};
		float base{}, chance_base{}, critical_base{}, status_base{}, magazine_base{};
		float damage{}, chance{}, critical{}, status{}, status_damage{}, rate{}, magazine{}, reload{}, multishot{},
			consumption{};
		std::array<float, channels> weights{};
		std::vector<Channel> priority;
	};
	bool effects(RequestData const&, Base const&, BuildStats&, BuildStats::State&, Effects&);
	Answer calculate(Inputs const&, Pin const&);
} // namespace retinue::service::stats
