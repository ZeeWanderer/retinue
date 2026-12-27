module;
#include <algorithm>
#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

export module retinue.daemon.query;
export import retinue.operations;
import retinue.compute;
export import retinue.datasets;

export namespace retinue::service::query
{
	struct Fragment
	{
		std::string_view bytes;
		auto operator<=>(Fragment const&) const = default;
	};
	// A repeated field filters by member and sorts by its first member. Only
	// the projected page needs a display string. An absent list is a null cell.
	struct Texts
	{
		std::span<std::string const> values;
		std::strong_ordering operator<=>(Texts const&) const;
	};
	struct Members;
	// No match is a null cell; a null list signals that traversal hit a limit.
	using MemberList = std::shared_ptr<Members const>;
	using Cell = std::variant<std::monostate, std::string_view, std::uint64_t, double, bool, std::int64_t, Fragment,
		Texts, MemberList>;
	struct Members
	{
		std::vector<Cell> values;
	};

	// Retain only the first present value for ordering. Predicates and
	// projection still see every member in source order.
	inline Cell const& sort_key(Cell const& cell)
	{
		if (auto* list = std::get_if<MemberList>(&cell); list && *list) return (*list)->values.front();
		return cell;
	}
	int compare_values(Cell const&, Cell const&);

	// A scan borrows the immutable dataset. Only the selected page owns copies.
	// Source iteration order is the stable tie breaker for paging.
	class Scan
	{
		struct State;
		std::unique_ptr<State> state_;

	public:
		Scan(ReadDataset const&, Cursor);
		std::string_view view() const;
		void alias(std::string_view column, std::string_view primary, std::string_view synonym);
		std::span<Field const> columns() const;
		bool needed(unsigned index, bool output) const;
		~Scan();
		std::optional<Fault> fault() const;
		bool matches(std::span<Cell const>);
		std::span<Order const> ordering() const;
		bool append(std::span<Cell const>);
		Answer finish(unsigned total);
	};

	template <class Range, class Select>
	Answer read(compute::Team& team, ReadDataset const& op, Scan& scan, Range const& source, Select select)
	{
		if (auto why = scan.fault()) return std::unexpected(*why);
		using Iterator = decltype(source.begin());
		struct Match
		{
			Iterator row;
			std::size_t first;
		};
		std::vector<Match> matches;
		std::vector<Cell> keys;
		auto order = scan.ordering();
		unsigned total = 0, examined = 0;
		auto end = op.offset + op.limit;
		// Expensive projected columns (e.g. a source document) are materialized
		// only for the final page unless used by the predicate or sort.
		auto append = [&](Iterator it, std::span<Cell const> cells = {})
		{
			if constexpr (requires { select(*it, true); }) return scan.append(select(*it, true));
			else return cells.empty() ? scan.append(select(*it)) : scan.append(cells);
		};
		for (auto it = source.begin(); it != source.end(); ++it)
		{
			if (!(examined++ % 128) && team.cancelled()) return std::unexpected(Fault::expired);
			auto row = select(*it);
			if (!scan.matches(row))
			{
				if (auto why = scan.fault()) return std::unexpected(*why);
				continue;
			}
			if (!order.empty())
			{
				// Keep only the sort keys. Re-selecting a tied row can traverse
				// and serialize whole documents on every comparison.
				matches.push_back({it, keys.size()});
				for (auto key : order) keys.push_back(sort_key(row[key.index]));
			}
			else if (total >= op.offset && total < end && !append(it, row)) return std::unexpected(Fault::invalid);
			++total;
		}
		if (!order.empty() && op.offset < total)
		{
			end = std::min(total, end);
			auto compare = [](Cell const& a, Cell const& b, bool descending)
			{
				if (!a.index() || !b.index()) return int(!a.index()) - int(!b.index());
				return descending ? compare_values(b, a) : compare_values(a, b);
			};
			std::partial_sort(matches.begin(), matches.begin() + end, matches.end(),
				[&](Match const& a, Match const& b)
				{
					for (std::size_t i = 0; i < order.size(); ++i)
						if (auto cmp = compare(keys[a.first + i], keys[b.first + i], order[i].descending))
							return cmp < 0;
					return a.first < b.first;
				});
			for (auto i = op.offset; i < end; ++i)
				if (!append(matches[i].row)) return std::unexpected(Fault::invalid);
		}
		return scan.finish(total);
	}

	template <class Range, class Select>
	Answer read(compute::Team& team, ReadDataset const& op, Cursor cursor, Range const& source, Select select)
	{
		Scan scan(op, cursor);
		return read(team, op, scan, source, std::move(select));
	}

	// Document columns can require serialization. Only construct them for the
	// filter and order keys during scanning, then for the selected page.
	template <class Range, class Select>
	Answer read_fields(compute::Team& team, ReadDataset const& op, Scan& scan, Range const& source, Select cell)
	{
		auto fields = scan.columns();
		std::array<std::vector<unsigned>, 2> requested;
		for (bool output : {false, true})
			for (unsigned i = 0; i < fields.size(); ++i)
				if (scan.needed(i, output)) requested[output].push_back(i);
		return read(team, op, scan, source,
			[&](auto const& record, bool output = false)
			{
				std::vector<Cell> cells(fields.size());
				for (auto i : requested[output]) cells[i] = cell(record, fields[i]);
				return cells;
			});
	}
} // namespace retinue::service::query
