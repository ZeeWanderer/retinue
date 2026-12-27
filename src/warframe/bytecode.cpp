module;

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <expected>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

module retinue.warframe.scripts;

namespace retinue::warframe::scripts
{
	namespace
	{
		std::uint32_t load(char const* p)
		{
			std::uint32_t value;
			std::memcpy(&value, p, 4);
			if constexpr (std::endian::native == std::endian::big) return std::byteswap(value);
			return value;
		}

		// A failed cursor yields empty spans and zero counts. No partially parsed
		// chunk is published. Count also bounds the storage backing variable tables.
		class Cursor
		{
			std::string_view rest_;
			std::size_t storage_ = max_bytes;
			bool valid_ = true;

		public:
			explicit Cursor(std::string_view bytes) : rest_(bytes) {}
			bool valid() const
			{
				return valid_;
			}
			std::size_t left() const
			{
				return rest_.size();
			}
			std::string_view take(std::size_t n)
			{
				if (!valid_ || n > left())
				{
					valid_ = false;
					return {};
				}
				auto view = rest_.substr(0, n);
				rest_.remove_prefix(n);
				return view;
			}
			unsigned byte()
			{
				auto bytes = take(1);
				return valid_ ? static_cast<unsigned char>(bytes.front()) : 0;
			}
			std::uint64_t var()
			{
				std::uint64_t value = 0;
				for (unsigned shift = 0; shift < 64; shift += 7)
				{
					auto b = byte();
					if (shift == 63 && b > 1) break;
					value |= std::uint64_t(b & 127) << shift;
					if (b < 128) return value;
				}
				valid_ = false;
				return 0;
			}
			std::size_t count(unsigned bytes = 0)
			{
				auto n = var();
				if (!valid_ || n > left() || n * bytes > storage_)
				{
					valid_ = false;
					return 0;
				}
				storage_ -= n * bytes;
				return n;
			}
			std::string_view field()
			{
				return take(count());
			}

			Constant constant()
			{
				auto start = rest_;
				Constant result;
				switch (byte())
				{
				case 0: break;
				case 1:
				{
					auto data = take(4);
					if (valid_ && load(data.data()) > 1) result.atom = load(data.data());
					break;
				}
				case 2: take(8); break;
				case 3: result.string_id = var(); break;
				case 4: take(4); break;
				case 5:
				case 8:
				{
					bool initialized = start.front() == 8;
					for (auto n = count(); n && valid_; --n)
					{
						var();
						if (initialized) take(4);
					}
					break;
				}
				case 6: var(); break;
				case 7: take(16); break;
				default: valid_ = false;
				}
				result.bytes = start.substr(0, start.size() - left());
				return result;
			}

			void debug(std::size_t words)
			{
				if (byte())
				{
					auto gap = byte();
					if (gap >= 64)
					{
						valid_ = false;
						return;
					}
					take(words);
					if (words) take(4 * (((words - 1) >> gap) + 1));
				}
				if (byte())
				{
					for (auto n = count(); n && valid_; --n)
					{
						var();
						var();
						var();
						byte();
					}
					for (auto n = count(); n && valid_; --n) var();
				}
			}
		};
	} // namespace

	std::uint32_t Prototype::word(std::size_t pc) const
	{
		return load(code.data() + 4 * pc);
	}

	bool Chunk::complete() const
	{
		return std::ranges::none_of(functions, [](auto& fn) { return fn.uncertain.has_value(); });
	}

	Result<Chunk> parse(std::string bytes, Profile const& profile)
	{
		if (bytes.size() > max_bytes) return fail(Errc::invalid, "script exceeds byte limit");
		Chunk chunk{};
		chunk.bytes = std::make_unique<std::string const>(std::move(bytes));
		Cursor input(*chunk.bytes);
		if (input.byte() != 9 || input.byte() != 3) return fail(Errc::decode, "expected Warframe Luau 9, types 3");
		auto strings = input.count(sizeof(std::string_view));
		chunk.strings.reserve(strings);
		for (auto n = strings; n && input.valid(); --n) chunk.strings.push_back(input.field());
		while (input.byte()) input.var(); // userdata name remappings
		auto functions = input.count(sizeof(Prototype));
		chunk.functions.reserve(functions);
		for (auto index = 0u; index < functions; ++index)
		{
			auto& fn = chunk.functions.emplace_back();
			fn.stack = input.byte();
			fn.parameters = input.byte();
			fn.upvalues = input.byte();
			fn.vararg = input.byte() != 0;
			fn.flags = input.byte();
			fn.types = input.field();
			auto words = input.count();
			fn.code_offset = chunk.bytes->size() - input.left();
			fn.code = input.take(4 * words);
			for (std::size_t pc = 0; pc < fn.size();)
			{
				auto raw = std::uint8_t(fn.word(pc));
				auto& op = profile.instructions[raw];
				if (!op || (op->aux && pc + 1 == fn.size()))
				{
					fn.uncertain = pc;
					break;
				}
				++chunk.counts[raw];
				pc += op->aux ? 2 : 1;
			}
			auto constants = input.count(sizeof(Constant));
			fn.constants.reserve(constants);
			for (auto n = constants; n && input.valid(); --n)
			{
				auto value = input.constant();
				if (value.atom) ++chunk.atoms[*value.atom];
				fn.constants.push_back(value);
			}
			auto children = input.count(sizeof(std::uint64_t));
			fn.children.reserve(children);
			for (auto n = children; n && input.valid(); --n) fn.children.push_back(input.var());
			fn.line = input.var();
			fn.debug_name = input.var();
			input.debug(words);
			if (!input.valid()) return fail(Errc::decode, "invalid Luau prototype", index);
		}
		chunk.main = input.var();
		if (!input.valid() || input.left() || chunk.main >= functions)
			return fail(Errc::decode, "invalid Luau chunk or trailing data");
		return chunk;
	}

	Result<std::string> normalize(Chunk const& chunk, Profile const& profile)
	{
		if (!chunk.complete()) return fail(Errc::decode, "unmapped opcode or missing AUX word");
		auto out = *chunk.bytes;
		for (auto& fn : chunk.functions)
		{
			for (std::size_t pc = 0; pc < fn.size();)
			{
				auto& op = profile.instructions[std::uint8_t(fn.word(pc))];
				if (!op || (op->aux && pc + 1 == fn.size())) return fail(Errc::invalid, "script profile mismatch");
				out[fn.code_offset + pc * 4] = char(op->canonical);
				pc += op->aux ? 2 : 1;
			}
		}
		return out;
	}
} // namespace retinue::warframe::scripts
