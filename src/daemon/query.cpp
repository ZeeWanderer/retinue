module;
#include <algorithm>
#include <charconv>
#include <chrono>
#include <compare>
#include <limits>
#include <cmath>
#include <cstdint>
#include <expected>
#include <locale.h>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include <wctype.h>
#include <yyjson.h>

module retinue.daemon.query;
import retinue.datasets;
import retinue.document;

namespace retinue::service::query
{
	namespace
	{
		enum class Op
		{
			term,
			eq,
			ne,
			contains,
			lt,
			le,
			gt,
			ge,
			negate,
			all,
			any,
			left,
			right,
			missing,
			present
		};
		struct Token
		{
			Op op;
			std::string field;
			std::vector<std::string> choices;
			bool shorthand{};
		};

		std::optional<std::vector<Token>> lex(std::string_view input)
		{
			std::vector<Token> tokens;
			auto separator = [](char c)
			{
				return c == ' ' || c == '\t' || c == '\n' || c == '\r';
			};
			while (!input.empty())
			{
				if (separator(input.front()))
				{
					input.remove_prefix(1);
					continue;
				}
				if (tokens.size() == 64) return {};
				auto& token = tokens.emplace_back(Op::term);
				if (input.front() == '(' || input.front() == ')')
				{
					token.op = input.front() == '(' ? Op::left : Op::right;
					input.remove_prefix(1);
					continue;
				}
				bool quoted = false, literal = false;
				std::string value;
				while (!input.empty())
				{
					auto c = input.front();
					if (!quoted && (separator(c) || c == '(' || c == ')')) break;
					input.remove_prefix(1);
					if (c == '"')
					{
						quoted = !quoted;
						literal = true;
						continue;
					}
					if (c == '\\')
					{
						if (input.empty()) return {};
						value += input.front();
						input.remove_prefix(1);
						literal = true;
						continue;
					}
					if (!quoted && !literal && token.op == Op::term && std::string_view(":=~!<>").contains(c))
					{
						if (value.empty()) return {};
						bool equal = input.starts_with('=');
						if (equal && (c == '!' || c == '>' || c == '<')) input.remove_prefix(1);
						if (c == '!' && !equal) return {};
						token.field = std::exchange(value, {});
						switch (c)
						{
						case ':':
							token.shorthand = true;
							token.op = Op::eq;
							break;
						case '=': token.op = Op::eq; break;
						case '~': token.op = Op::contains; break;
						case '!': token.op = Op::ne; break;
						case '<': token.op = equal ? Op::le : Op::lt; break;
						case '>': token.op = equal ? Op::ge : Op::gt; break;
						}
					}
					else if (!quoted && c == '|' && token.op != Op::term)
					{
						if (value.empty() || token.choices.size() >= 15) return {};
						token.choices.push_back(std::exchange(value, {}));
					}
					else value += c;
				}
				if (quoted || value.empty()) return {};
				if (!literal && value == "null" && token.choices.empty())
				{
					if (token.op == Op::eq) token.op = Op::missing;
					if (token.op == Op::ne) token.op = Op::present;
				}
				if (!literal && token.op == Op::term)
				{
					if (value == "AND") token.op = Op::all;
					if (value == "OR") token.op = Op::any;
					if (value == "NOT") token.op = Op::negate;
				}
				token.choices.push_back(std::move(value));
			}
			return tokens;
		}

		char ascii_lower(char c)
		{
			return c >= 'A' && c <= 'Z' ? char(c + 'a' - 'A') : c;
		}
		bool ascii_equal(std::string_view a, std::string_view b)
		{
			return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
											   [](char x, char y) { return ascii_lower(x) == ascii_lower(y); });
		}

		// Consume one UTF-8 scalar. A malformed byte sorts outside Unicode and
		// consumes only itself, never swallowing the start of another character.
		std::uint32_t next_lower(std::string_view& text)
		{
			auto lead = static_cast<unsigned char>(text.front());
			text.remove_prefix(1);
			if (lead < 0x80) return ascii_lower(char(lead));
			auto invalid = 0x110000u + lead;
			if (lead < 0xc2 || lead > 0xf4) return invalid;
			unsigned count = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
			if (text.size() < count) return invalid;
			std::uint32_t scalar = lead & (0x3f >> count);
			for (unsigned i = 0; i < count; ++i)
			{
				auto byte = static_cast<unsigned char>(text[i]);
				if ((byte & 0xc0) != 0x80) return invalid;
				scalar = (scalar << 6) | (byte & 0x3f);
			}
			if ((count == 2 && scalar < 0x800) || (count == 3 && scalar < 0x10000) ||
				(scalar >= 0xd800 && scalar <= 0xdfff) || scalar > 0x10ffff)
				return invalid;
			text.remove_prefix(count);
			struct Unicode
			{
				locale_t locale = newlocale(LC_CTYPE_MASK, "C.UTF-8", nullptr);
				~Unicode()
				{
					if (locale) freelocale(locale);
				}
			};
			static const Unicode unicode;
			return unicode.locale ? towlower_l(scalar, unicode.locale) : scalar;
		}

		std::strong_ordering text_order(std::string_view a, std::string_view b, bool prefix = false)
		{
			while (!a.empty() && !b.empty())
				if (auto cmp = next_lower(a) <=> next_lower(b); cmp != 0) return cmp;
			if (prefix && b.empty()) return std::strong_ordering::equal;
			return a.size() <=> b.size();
		}

		bool contains(std::string_view text, std::string_view pattern)
		{
			if (pattern.empty()) return true;
			auto first = next_lower(pattern);
			while (!text.empty())
				if (next_lower(text) == first && text_order(text, pattern, true) == 0) return true;
			return false;
		}
		template <class T>
		std::optional<Cell> number(std::string_view input)
		{
			T value{};
			auto [end, error] = std::from_chars(input.data(), input.data() + input.size(), value);
			if (error != std::errc{} || end != input.data() + input.size()) return {};
			if constexpr (std::is_floating_point_v<T>)
				if (!std::isfinite(value)) return {};
			return value;
		}
		std::optional<Cell> instant(std::string_view value, std::uint64_t& anchor, bool continuation)
		{
			if (!value.starts_with("now"))
			{
				if (auto ms = number<std::uint64_t>(value)) return ms;
				return timestamp(value);
			}
			if (!anchor)
			{
				if (continuation) return {};
				using namespace std::chrono;
				anchor = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
			}
			value.remove_prefix(3);
			if (value.empty()) return anchor;
			bool add = value.front() == '+';
			if (!add && value.front() != '-') return {};
			value.remove_prefix(1);
			std::uint64_t length{};
			auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), length);
			if (error != std::errc{}) return {};
			auto unit = value.substr(end - value.data());
			std::uint64_t scale = unit == "ms" ? 1 :
			                      unit == "s"  ? 1000 :
			                      unit == "m"  ? 60000 :
			                      unit == "h"  ? 3600000 :
			                      unit == "d"  ? 86400000 :
			                      unit == "w"  ? 604800000 :
			                                     0;
			auto limit = add ? std::numeric_limits<std::uint64_t>::max() - anchor : anchor;
			if (!scale || length > limit / scale) return {};
			return add ? anchor + length * scale : anchor - length * scale;
		}

		std::optional<Cell> parse(Kind kind, std::string_view input, std::uint64_t& anchor, bool continuation)
		{
			switch (kind)
			{
			case Kind::dynamic:
			case Kind::text: return input;
			case Kind::instant: return instant(input, anchor, continuation);
			case Kind::count: return number<std::uint64_t>(input);
			case Kind::integer: return number<std::int64_t>(input);
			case Kind::number: return number<double>(input);
			case Kind::flag:
				if (input == "1" || ascii_equal(input, "true")) return true;
				if (input == "0" || ascii_equal(input, "false")) return false;
			}
			return {};
		}

		// JSON represents numbers in three different cell alternatives. On our
		// targets extended precision can compare every 64-bit integer exactly.
		std::optional<long double> numeric(Cell const& cell)
		{
			static_assert(std::numeric_limits<long double>::digits >= 64);
			if (auto p = std::get_if<std::int64_t>(&cell)) return *p;
			if (auto p = std::get_if<std::uint64_t>(&cell)) return *p;
			if (auto p = std::get_if<double>(&cell)) return *p;
			return {};
		}

		std::optional<Cell> dynamic_number(std::string_view pattern)
		{
			if (auto n = number<std::uint64_t>(pattern)) return n;
			if (auto n = number<std::int64_t>(pattern)) return n;
			return number<double>(pattern);
		}

		bool inequality(Op op)
		{
			return op == Op::gt || op == Op::ge || op == Op::lt || op == Op::le;
		}

		std::string_view scalar_text(Cell const& value, char (&buffer)[64])
		{
			if (auto* flag = std::get_if<bool>(&value)) return *flag ? "true" : "false";
			auto format = [&](auto number) -> std::string_view
			{
				auto [end, error] = std::to_chars(buffer, buffer + sizeof(buffer) - 2, number);
				if (error != std::errc{}) return {};
				if constexpr (std::is_same_v<decltype(number), double>)
				{
					if (std::string_view(buffer, end).find_first_of(".e") == std::string_view::npos)
					{
						*end++ = '.';
						*end++ = '0';
					}
				}
				return {buffer, end};
			};
			if (auto* n = std::get_if<std::uint64_t>(&value)) return format(*n);
			if (auto* n = std::get_if<std::int64_t>(&value)) return format(*n);
			if (auto* n = std::get_if<double>(&value)) return format(*n);
			return {};
		}

		bool compare(Cell const& value, Op op, Cell const& argument)
		{
			if (op == Op::contains || op == Op::term)
			{
				auto* text = std::get_if<std::string_view>(&value);
				return text && contains(*text, std::get<std::string_view>(argument));
			}
			auto cmp = compare_values(value, argument);
			switch (op)
			{
			case Op::eq:
			case Op::ne: return cmp == 0;
			case Op::lt: return cmp < 0;
			case Op::le: return cmp <= 0;
			case Op::gt: return cmp > 0;
			case Op::ge: return cmp >= 0;
			default: return false;
			}
		}

		std::optional<std::string> member_json(Members const& members, std::size_t limit)
		{
			if (members.values.size() > limit) return {};
			json::Document output;
			output.root = yyjson_mut_arr(output.doc);
			for (auto const& item : members.values)
			{
				auto* doc = output.doc;
				auto* value = std::visit(
					[&]<class T>(T const& v) -> yyjson_mut_val*
					{
						if constexpr (std::is_same_v<T, std::string_view>)
							return yyjson_mut_strn(doc, v.data(), v.size());
						if constexpr (std::is_same_v<T, Fragment>)
							return yyjson_mut_rawn(doc, v.bytes.data(), v.bytes.size());
						if constexpr (std::is_same_v<T, bool>) return yyjson_mut_bool(doc, v);
						if constexpr (std::is_same_v<T, std::uint64_t>) return yyjson_mut_uint(doc, v);
						if constexpr (std::is_same_v<T, std::int64_t>) return yyjson_mut_sint(doc, v);
						if constexpr (std::is_same_v<T, double>) return yyjson_mut_real(doc, v);
						return nullptr;
					},
					item);
				if (!value || !yyjson_mut_arr_append(output.root, value)) return {};
			}
			auto encoded = output.encode();
			if (!encoded || encoded->size() > limit) return {};
			return std::move(*encoded);
		}

		struct Predicate
		{
			struct Choice
			{
				Cell value;
				bool exact{};
			};
			Op op;
			int left{-1}, right{-1};
			std::vector<Choice> choices{};
		};
	} // namespace

	std::strong_ordering Texts::operator<=>(Texts const& other) const
	{
		if (values.empty() || other.values.empty()) return values.size() <=> other.values.size();
		return text_order(values.front(), other.values.front());
	}

	int compare_values(Cell const& left, Cell const& right)
	{
		if (left.index() != right.index())
		{
			auto a = numeric(left), b = numeric(right);
			if (a && b) return (*a > *b) - (*a < *b);
			// Keep the numeric group contiguous even in heterogeneous columns.
			auto rank = [](Cell const& v, bool number)
			{
				return number ? Cell(std::uint64_t{}).index() : v.index();
			};
			return rank(left, a.has_value()) < rank(right, b.has_value()) ? -1 : 1;
		}
		if (auto* text = std::get_if<std::string_view>(&left))
		{
			auto cmp = text_order(*text, std::get<std::string_view>(right));
			return (cmp > 0) - (cmp < 0);
		}
		return (left > right) - (left < right);
	}

	struct Scan::State
	{
		std::optional<Fault> failure;
		std::span<Field const> fields;
		std::vector<Field> extended;
		std::vector<bool> used;
		std::vector<unsigned> projected;
		std::vector<Order> order;
		bool continuation{};
		bool text_scalars{};
		DatasetPage page;
		std::vector<Token> tokens;
		std::string view;
		std::vector<Predicate> nodes;
		unsigned at{};
		int root{-1};
		std::size_t remaining = 2u << 20;
		std::int64_t budget = 128u << 20;

		int field(std::string_view name) const
		{
			for (unsigned i = 0; i < fields.size(); ++i)
			{
				// JSON object keys remain case sensitive even in a case-insensitive DSL.
				if (name.contains('.') ? fields[i].name == name : ascii_equal(fields[i].name, name)) return int(i);
			}
			return -1;
		}
		bool consume(Op op)
		{
			if (at == tokens.size() || tokens[at].op != op) return false;
			++at;
			return true;
		}
		int emit(Predicate node)
		{
			nodes.push_back(std::move(node));
			return int(nodes.size()) - 1;
		}
		int primary(unsigned depth)
		{
			if (at == tokens.size() || depth > 16) return -1;
			if (consume(Op::left))
			{
				int index = expression(depth + 1);
				return consume(Op::right) ? index : -1;
			}
			if (consume(Op::negate))
			{
				int child = primary(depth + 1);
				return child < 0 ? -1 : emit({Op::negate, child});
			}
			auto& token = tokens[at++];
			if (token.op == Op::any || token.op == Op::all || token.op == Op::right) return -1;
			Predicate test{token.op, field(token.field)};
			if (token.op != Op::term && test.left < 0) return -1;
			if (token.op == Op::missing || token.op == Op::present) return emit(std::move(test));
			auto kind = test.left < 0 ? Kind::text : fields[test.left].type;
			if (token.shorthand && fields[test.left].substring) test.op = Op::contains;
			if (test.op == Op::contains && kind != Kind::text && kind != Kind::dynamic) return -1;
			if (inequality(test.op) && (kind == Kind::text || kind == Kind::flag)) return -1;
			for (auto& choice : token.choices)
			{
				auto literal = parse(kind, choice, page.as_of_ms, continuation);
				if (!literal) return -1;
				test.choices.emplace_back(*literal);
			}
			return emit(std::move(test));
		}
		int conjunction(unsigned depth)
		{
			int left = primary(depth);
			while (left >= 0 && at < tokens.size() && tokens[at].op != Op::right && tokens[at].op != Op::any)
			{
				consume(Op::all);
				int right = primary(depth);
				if (right < 0) return -1;
				left = emit({Op::all, left, right});
			}
			return left;
		}
		int expression(unsigned depth)
		{
			int left = conjunction(depth);
			while (left >= 0 && consume(Op::any))
			{
				int right = conjunction(depth);
				if (right < 0) return -1;
				left = emit({Op::any, left, right});
			}
			return left;
		}

		bool evaluate(int index, std::span<Cell const> row)
		{
			auto& node = nodes[index];
			if (node.op == Op::all) return evaluate(node.left, row) && evaluate(node.right, row);
			if (node.op == Op::any) return evaluate(node.left, row) || evaluate(node.right, row);
			if (node.op == Op::negate) return !evaluate(node.left, row);
			if (node.op == Op::missing) return row[node.left].index() == 0;
			if (node.op == Op::present) return row[node.left].index() != 0;
			bool dynamic = node.left >= 0 && fields[node.left].type == Kind::dynamic;
			auto scalar_matches = [&](Cell const& value)
			{
				auto* fragment = std::get_if<Fragment>(&value);
				auto* v = fragment ? &fragment->bytes : std::get_if<std::string_view>(&value);
				char buffer[64];
				std::string_view formatted;
				if (dynamic && text_scalars && !v && !inequality(node.op))
				{
					formatted = scalar_text(value, buffer);
					v = &formatted;
				}
				for (auto& [choice, exact] : node.choices)
				{
					auto* pattern = std::get_if<std::string_view>(&choice);
					budget -= v && pattern ? 1 + v->size() * pattern->size() : 1;
					if (budget < 0)
					{
						failure = Fault::invalid;
						return false;
					}
					if (dynamic && inequality(node.op))
					{
						auto expected = dynamic_number(*pattern);
						if (!expected) continue;
						if (auto* text = std::get_if<std::string_view>(&value))
						{
							auto actual = dynamic_number(*text);
							if (actual && compare(*actual, node.op, *expected)) return true;
						}
						else if (numeric(value) && compare(value, node.op, *expected)) return true;
						continue;
					}
					if (dynamic && !v)
					{
						auto arg = std::holds_alternative<bool>(value) ?
						               parse(Kind::flag, *pattern, page.as_of_ms, continuation) :
						               dynamic_number(*pattern);
						if (arg && compare(value, node.op, *arg)) return true;
					}
					else if (v ? compare(*v, exact ? Op::eq : node.op, choice) : compare(value, node.op, choice))
						return true;
				}
				return false;
			};
			auto matches = [&](Cell const& value)
			{
				if (auto* list = std::get_if<MemberList>(&value))
				{
					for (auto const& item : (*list)->values)
					{
						if (scalar_matches(item)) return true;
						if (failure) return false;
					}
					return false;
				}
				if (auto* list = std::get_if<Texts>(&value))
				{
					for (auto const& item : list->values)
					{
						if (scalar_matches(std::string_view(item))) return true;
						if (failure) return false;
					}
					return false;
				}
				return value.index() && scalar_matches(value);
			};
			// Negate the complete membership test, not each element or choice.
			if (node.op != Op::term) return matches(row[node.left]) != (node.op == Op::ne);
			for (unsigned i = 0; i < fields.size(); ++i)
				if (fields[i].search && matches(row[i])) return true;
			return false;
		}
	};

	Scan::Scan(ReadDataset const& op, Cursor cursor) : state_(std::make_unique<State>())
	{
		auto& s = *state_;
		s.failure = Fault::invalid;
		if (op.expected && *op.expected != cursor)
		{
			s.failure = Fault::conflict;
			return;
		}
		auto* table = dataset(op.dataset);
		if (!table) return;
		auto input = lex(op.filter);
		if (!input) return;
		s.tokens = std::move(*input);
		auto schema = *table;
		// Entity filters compare the spelling of dynamic scalars. Service
		// records (logs and captures) retain their typed scalar predicates.
		s.text_scalars = schema.name == "player" || schema.source == Source::world || schema.name == "market";
		for (auto& token : s.tokens)
		{
			if (schema.source != Source::world && schema.source != Source::reference) break;
			if (token.field.empty() || token.field.contains('.')) continue;
			for (char& c : token.field)
			{
				if (schema.source == Source::world && c == '-') c = '_';
				else c = ascii_lower(c);
			}
			if (schema.source == Source::reference && token.field == "text" &&
				(token.op == Op::contains || (token.shorthand && token.op == Op::eq)))
			{
				token.field.clear();
				token.shorthand = false;
				token.op = Op::term;
				continue;
			}
			auto key = schema.predicate(token.field);
			if (key != token.field) token.field = key;
		}
		if (schema.name == "player")
		{
			s.view = op.view;
			// A leading view control selects the record stream before filtering.
			if (!s.tokens.empty() && s.tokens.front().field == "view")
			{
				auto& token = s.tokens.front();
				if (token.op != Op::eq || token.choices.size() != 1 || !s.view.empty()) return;
				s.view = token.choices.front();
				if (s.view != "typed" && s.view != "raw" && s.view != "both" && s.view != "auto") return;
				s.tokens.erase(s.tokens.begin());
				if (!s.tokens.empty() && s.tokens.front().op == Op::all)
				{
					s.tokens.erase(s.tokens.begin());
					if (s.tokens.empty()) return;
				}
			}
		}
		if (schema.field("data"))
		{
			s.extended.assign(schema.fields.begin(), schema.fields.end());
			auto bind = [&](std::string_view name)
			{
				if (schema.path(name) && std::ranges::find(s.extended, name, &Field::name) == s.extended.end())
				{
					auto* root = schema.field(name.substr(0, name.find('.')));
					s.extended.emplace_back(name, Kind::dynamic, false, true, false, root && root->substring);
				}
			};
			for (auto& token : s.tokens) bind(token.field);
			for (auto& field : op.fields) bind(field);
			for (std::string_view sort = op.order; !sort.empty();)
			{
				auto comma = sort.find(',');
				auto field = sort.substr(0, comma);
				bind(field.starts_with('-') ? field.substr(1) : field);
				if (comma == sort.npos) break;
				sort.remove_prefix(comma + 1);
			}
			schema.fields = s.extended;
		}
		s.fields = schema.fields;
		auto order = schema.order(op.order, op.descending);
		if (!order) return;
		if (op.limit) s.order = std::move(*order);
		s.page.cursor = cursor;
		s.page.as_of_ms = op.as_of_ms;
		s.continuation = op.offset != 0;
		if (op.fields.empty())
		{
			for (unsigned i = 0; i < s.fields.size(); ++i)
			{
				auto& item = s.fields[i];
				if (!item.selected) continue;
				s.projected.push_back(i);
				s.page.fields.emplace_back(item.name);
			}
		}
		else
		{
			for (auto& name : op.fields)
			{
				auto index = s.field(name);
				if (index < 0 || std::ranges::contains(s.projected, unsigned(index))) return;
				s.projected.push_back(unsigned(index));
				s.page.fields.emplace_back(s.fields[index].name);
			}
		}
		if (!s.tokens.empty())
		{
			s.root = s.expression(0);
			if (s.root < 0 || s.at != s.tokens.size()) return;
		}
		if (!s.extended.empty())
		{
			s.used.resize(s.fields.size());
			if (schema.name == "player") s.remaining = max_player_reply - (1u << 20);
			for (auto key : s.order) s.used[key.index] = true;
			for (auto& token : s.tokens)
			{
				if (token.op == Op::term)
				{
					for (unsigned i = 0; i < s.fields.size(); ++i)
						if (s.fields[i].search) s.used[i] = true;
				}
				else if (auto i = s.field(token.field); i >= 0) s.used[i] = true;
			}
		}
		s.failure.reset();
	}
	Scan::~Scan() = default;
	std::string_view Scan::view() const
	{
		return state_->view;
	}
	void Scan::alias(std::string_view column, std::string_view primary, std::string_view synonym)
	{
		auto i = state_->field(column);
		if (i < 0) return;
		for (auto& node : state_->nodes)
		{
			if (node.left != i) continue;
			bool symbol = node.op == Op::contains && synonym.size() == 1;
			if (node.op != Op::eq && node.op != Op::ne && !symbol) continue;
			bool found = false;
			for (auto& [value, exact] : node.choices)
			{
				auto* text = std::get_if<std::string_view>(&value);
				if (!text || !ascii_equal(*text, synonym)) continue;
				// A symbol denotes a complete value even under '~': "p"
				// must not match every polarity starting with "AP_".
				exact = symbol;
				found = true;
			}
			if (found) node.choices.emplace_back(primary, symbol);
		}
	}
	std::span<Field const> Scan::columns() const
	{
		return state_->fields;
	}
	bool Scan::needed(unsigned i, bool output) const
	{
		return output ? std::ranges::contains(state_->projected, i) : state_->used.empty() || state_->used[i];
	}
	std::optional<Fault> Scan::fault() const
	{
		return state_->failure;
	}
	std::span<Order const> Scan::ordering() const
	{
		return state_->order;
	}
	bool Scan::matches(std::span<Cell const> row)
	{
		auto& s = *state_;
		auto exhausted = [](Cell const& value)
		{
			auto* list = std::get_if<MemberList>(&value);
			return list && !*list;
		};
		if (row.size() != s.fields.size() || (!s.extended.empty() && std::ranges::any_of(row, exhausted)))
		{
			s.failure = Fault::invalid;
			return false;
		}
		auto ok = s.root < 0 || s.evaluate(s.root, row);
		return !s.failure && ok;
	}

	bool Scan::append(std::span<Cell const> row)
	{
		auto& s = *state_;
		auto& values = s.page.rows.emplace_back();
		values.reserve(s.projected.size());
		for (auto index : s.projected)
		{
			auto& cell = row[index];
			if (auto* doc = std::get_if<Fragment>(&cell))
			{
				if (doc->bytes.size() > s.remaining) return false;
				s.remaining -= doc->bytes.size();
				values.emplace_back(DatasetPage::Json{std::string(doc->bytes)});
			}
			else if (auto* list = std::get_if<MemberList>(&cell))
			{
				if (!*list) return false;
				auto data = member_json(**list, s.remaining);
				if (!data) return false;
				s.remaining -= data->size();
				values.emplace_back(DatasetPage::Json{std::move(*data)});
			}
			else if (auto* list = std::get_if<Texts>(&cell))
			{
				std::string joined;
				for (auto const& item : list->values)
				{
					auto size = item.size() + !joined.empty();
					if (size > s.remaining) return false;
					s.remaining -= size;
					if (!joined.empty()) joined += ' ';
					joined += item;
				}
				values.emplace_back(std::move(joined));
			}
			else if (auto* text = std::get_if<std::string_view>(&cell))
			{
				if (text->size() > s.remaining) return false;
				s.remaining -= text->size();
				values.emplace_back(std::string(*text));
			}
			else
				std::visit(
					[&]<class T>(T v)
					{
						if constexpr (!std::is_same_v<T, std::string_view> && !std::is_same_v<T, Fragment> &&
									  !std::is_same_v<T, Texts> && !std::is_same_v<T, MemberList>)
							values.emplace_back(v);
					},
					cell);
		}
		return true;
	}

	Answer Scan::finish(unsigned total)
	{
		state_->page.total = total;
		return std::move(state_->page);
	}
} // namespace retinue::service::query
