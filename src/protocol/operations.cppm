module;
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

export module retinue.operations;
export import :types;

export namespace retinue::service
{
	inline constexpr std::uint32_t protocol_version = 1;
	inline constexpr std::uint32_t max_frame = 64 * 1024;
	inline constexpr std::uint32_t max_request = trade::share_limit + 1024;
	inline constexpr std::uint32_t max_reply = 4u << 20;
	inline constexpr std::uint32_t max_snapshot_reply = max_world_document + 128;
	// A full player export contains both original sources and a merged observation.
	inline constexpr std::uint32_t max_player_reply = 52u << 20;

	std::string_view describe(Fault);
	Result<trade::Draft> search_document(std::string_view);
	Result<std::string> search_document(trade::Draft const&);
	Result<PlanBuild> loadout_document(std::string_view);
	Result<ReadStats> stats_document(std::string_view);
	// Size including the repeated field tag and length; zero for an invalid instance.
	std::size_t instance_bytes(GearInstance const&);
	std::string encode_pools(EquipmentPools const&);
	std::optional<EquipmentPools> decode_pools(std::string const&, std::string const& build);
	std::optional<EquipmentPools> inspect_pool_cache(std::string const&);
	struct SavedInventory
	{
		std::uint64_t observed_at_ms;
		ObserveStock stock;
		std::string sources{};
	};
	inline constexpr std::uint32_t max_inventory_file = 40u << 20;
	std::string encode_inventory(SavedInventory const&);
	std::optional<SavedInventory> decode_inventory(std::string const&);
	std::string encode_history(ExileSession const&);
	std::optional<ExileSession> decode_history(std::string const&);
	std::string frame(Request const&);
	std::string frame(Response const&);
	std::string response_body(Answer const&);
	std::string encode_arsenal(Arsenal const&);
	std::string encode_foundry(Foundry const&);
	std::string response_header(std::uint64_t id, std::size_t tail);
	std::uint32_t payload_size(char const* prefix);
	std::expected<Request, Response> request(std::string_view bytes);
	Result<Response> response(std::string_view bytes);
} // namespace retinue::service
