module;

#include <array>
#include <chrono>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <yyjson.h>

export module retinue.wf.inventory;
export import retinue.warframe.player;
export import retinue.warframe.responses;
export import retinue.connection;

export namespace retinue::wf
{
	using Clock = session::Poll::Clock;

	struct EquipmentEvidence
	{
		unsigned owned{};
		std::uint64_t xp{};
		bool subsumed{}, incarnon{}, shards{};
	};
	using Equipment = std::map<std::string, EquipmentEvidence, std::less<>>;

	enum class GearStatus
	{
		unobserved,
		complete,
		invalid_collection,
		invalid_instance
	};

	struct Account
	{
		Equipment equipment;
		service::PlayerProfile profile;
		std::vector<service::GearInstance> gear;
		std::vector<std::size_t> sizes;
		GearStatus gear_status{};
		std::optional<std::vector<service::ObserveStock::Upgrade>> upgrades;
	};

	struct Publication
	{
		std::string body;
		std::uint64_t sequence;
		std::string packed{};
	};

	struct InventoryPair
	{
		std::shared_ptr<Publication const> baseline;
		std::uint64_t native{};
		std::shared_ptr<warframe::player::Inventory const> stock;
		std::shared_ptr<Account const> account{};
		std::string late_name{};
		std::uint64_t identity_revision{};
		std::shared_ptr<std::string const> native_source{};
		std::uint64_t revision() const
		{
			if (identity_revision > native) return identity_revision;
			return native ? native : baseline->sequence;
		}
		Result<std::string> checkpoint() const;
	};

	struct NativeRead
	{
		session::ProcessId process;
		Clock::time_point started, finished;
		std::chrono::system_clock::time_point timestamp;
		warframe::player::Inventory fields;
	};

	enum class Change
	{
		published,
		repeated,
		unrelated
	};

	// One producer per identified game. Only complete pairs cross to the socket
	// owner, so replacing pending work cannot orphan a dependent observation.
	class InventoryStream
	{
	public:
		static Result<InventoryStream> start(
			session::ProcessId process, std::uint64_t generation, std::string_view checkpoint = {});
		static bool compatible(std::string_view checkpoint);
		InventoryStream(InventoryStream&&) = default;
		InventoryStream& operator=(InventoryStream&&) = default;
		Result<Change> accept(warframe::responses::Sample const&, std::string_view name);
		Result<Change> accept(NativeRead read);
		bool identify(std::string_view name);
		InventoryPair latest() const
		{
			return latest_;
		}

	private:
		InventoryStream() = default;
		using Digest = std::array<unsigned char, 32>;
		session::ProcessId process_{};
		std::string boot_;
		std::uint64_t stream_{}, generation_{}, sequence_{};
		Clock::time_point baseline_time_{}, native_time_{};
		std::string sync_;
		Digest fingerprint_{};
		InventoryPair latest_;
	};

} // namespace retinue::wf
namespace retinue::wf
{
	std::shared_ptr<Account const> extract_account(yyjson_val* raw, std::string_view player);
}
