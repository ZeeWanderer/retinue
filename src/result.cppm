module;

#include <cstdint>
#include <expected>
#include <string_view>

export module retinue.result;

export namespace retinue
{

	enum class Errc : std::uint8_t
	{
		cancelled,
		invalid,
		allocation,
		raster,
		font,
		decode,
		io
	};

	// Operation names are literals. Reporting a failure requires no allocation.
	struct Error
	{
		Errc code;
		std::string_view operation;
		std::uint32_t detail{};
	};

	template <class T>
	using Result = std::expected<T, Error>;

	using Status = Result<void>;

	template <std::size_t N>
	constexpr auto fail(Errc code, char const (&operation)[N], std::uint32_t detail = 0) noexcept
	{
		return std::unexpected(Error{code, {operation, N - 1}, detail});
	}

} // namespace retinue
