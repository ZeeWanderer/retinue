module;

#include <array>
#include <chrono>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <type_traits>
#include <vector>

export module retinue.observation;
export import retinue.game;

export namespace retinue::session
{
	using Address = std::uint64_t;

	struct Mapping
	{
		Address begin, end;
		std::string permissions, path;
		bool readable() const
		{
			return permissions.starts_with('r');
		}
		bool heap() const
		{
			return permissions.starts_with("rw") && permissions.ends_with('p') &&
			       (path.empty() || path.starts_with('['));
		}
	};

	struct Block
	{
		Address address;
		std::size_t offset, size;
	};
	struct Capture
	{
		std::string data;
		std::vector<Block> blocks;
		bool truncated{};
	};

	struct Limits
	{
		std::chrono::milliseconds duration;
		std::size_t bytes;
		unsigned blocks;
		std::stop_token cancel{};
	};

	// One owner per sample. Mapping validity alone does not establish that
	// the bytes of an object were retained in a sparse recording.
	class Observation
	{
		using Clock = std::chrono::steady_clock;
		Fd memory_;
		std::optional<Loaded> live_;
		std::string maps_;
		std::vector<Mapping> mappings_;
		Capture capture_, recorded_;
		std::map<Address, std::size_t> recording_;
		Limits limits_{};
		Clock::time_point start_;
		std::size_t used_{};

		explicit Observation(std::string maps) : maps_(std::move(maps)) {}
		Status parse();
		Status replay_bytes(Address address, std::span<char> bytes) const;
		Status retain(Address address, std::span<char const> bytes);

	public:
		static Result<Observation> live(Loaded const& process, Limits limits);
		static Result<Observation> replay(std::string maps, Capture capture, Limits limits);
		[[nodiscard]] bool current() const;
		[[nodiscard]] Mapping const* mapping(Address address, std::size_t count) const;
		[[nodiscard]] bool readable(Address address, std::size_t count) const;
		[[nodiscard]] std::size_t available(Address address, std::size_t limit) const;
		[[nodiscard]] auto const& regions() const
		{
			return mappings_;
		}
		[[nodiscard]] auto const& maps() const
		{
			return maps_;
		}
		[[nodiscard]] auto const& capture() const
		{
			return capture_;
		}
		[[nodiscard]] auto const& recorded() const
		{
			return recorded_;
		}
		[[nodiscard]] bool is_live() const
		{
			return live_.has_value();
		}
		void start_recording(unsigned blocks)
		{
			recorded_ = {};
			recording_.clear();
			limits_.blocks = blocks;
		}
		[[nodiscard]] auto used() const
		{
			return used_;
		}
		[[nodiscard]] auto limits() const
		{
			return limits_;
		}
		[[nodiscard]] auto elapsed() const
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start_);
		}
		Status read(Address address, std::span<char> bytes);
		Status verify_recording();

		template <typename T>
			requires std::is_trivially_copyable_v<T>
		Result<T> field(Address at)
		{
			T value;
			auto status = read(at, {reinterpret_cast<char*>(&value), sizeof(T)});
			if (!status) return std::unexpected(status.error());
			return value;
		}
	};
} // namespace retinue::session
