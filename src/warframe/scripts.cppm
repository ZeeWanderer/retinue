module;

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

export module retinue.warframe.scripts;
export import retinue.result;

export namespace retinue::warframe::scripts
{
	inline constexpr unsigned max_bytes = 64 << 20;

	struct Opcode
	{
		std::uint8_t canonical;
		std::string_view name;
		bool aux;
		std::uint32_t operand_mask() const
		{
			// The highest byte is a predicted lookup slot for keyed operations.
			switch (canonical)
			{
			case 7:
			case 8:
			case 15:
			case 16:
			case 20: return 0x00ffff00u;
			default: return 0xffffff00u;
			}
		}
	};

	struct Profile
	{
		std::string id, executable, status;
		std::array<std::optional<Opcode>, 256> instructions{};
		std::vector<std::uint8_t> mapping_order;
		std::map<std::uint32_t, std::string> symbols;
	};

	std::array<std::string_view, 2> profiles();
	std::string_view features();
	Result<Profile> profile(std::string_view json);
	Result<Profile> builtin(std::string_view identity);

	// All ranges refer to the immutable input; no extra copy of each constant,
	// type table or code stream. Only normalization needs a writable image.
	struct Constant
	{
		std::string_view bytes;
		std::optional<std::uint32_t> atom;
		std::optional<std::uint64_t> string_id;
	};

	struct Prototype
	{
		unsigned stack, parameters, upvalues, flags;
		bool vararg;
		std::string_view types;
		std::size_t code_offset;
		std::string_view code;
		std::optional<std::size_t> uncertain;
		std::vector<Constant> constants;
		std::vector<std::uint64_t> children;
		std::uint64_t line, debug_name;

		std::size_t size() const
		{
			return code.size() / 4;
		}
		std::uint32_t word(std::size_t pc) const;
	};

	struct Chunk
	{
		std::unique_ptr<std::string const> bytes;
		std::vector<std::string_view> strings;
		std::vector<Prototype> functions;
		std::map<std::uint32_t, unsigned> atoms;
		std::array<unsigned, 256> counts{};
		std::size_t main;
		bool complete() const;
	};

	Result<Chunk> parse(std::string bytes, Profile const& profile);
	Result<std::string> normalize(Chunk const& chunk, Profile const& profile);
} // namespace retinue::warframe::scripts
