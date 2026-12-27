module;
#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

module retinue.daemon.warframe.planner.service;
import retinue.operations;
import retinue.compute;
import retinue.daemon.warframe.catalog;

namespace retinue::service::forma
{
	namespace
	{
		enum Pol : unsigned
		{
			none,
			madurai,
			vazarin,
			naramon,
			zenurik,
			unairu,
			penjaga,
			umbral,
			omni,
			unknown
		};
		constexpr std::array names = {
			"none", "madurai", "vazarin", "naramon", "zenurik", "unairu", "penjaga", "umbral", "omni"};
		constexpr unsigned max_slots = 12;
		using Board = std::array<Pol, max_slots>;
		using Assignment = std::array<unsigned, max_slots>;

		Pol polarity(std::string value)
		{
			for (char& c : value) c = char(std::tolower(static_cast<unsigned char>(c)));
			constexpr std::array symbols = {"", "v", "d", "-", "=", "y", "p", "u", "o"};
			constexpr std::array identifiers = {"ap_universal", "ap_attack", "ap_defense", "ap_tactic", "ap_power",
				"ap_ward", "ap_precept", "ap_umbra", "ap_any"};
			for (unsigned i = 0; i < unknown; ++i)
				if (value == names[i] || value == symbols[i] || value == identifiers[i]) return Pol(i);
			if (value == "umbra" || value == "umbral_forma") return umbral;
			if (value == "any" || value == "aura") return omni;
			if (value == "universal") return none;
			if (value == "bar") return naramon;
			if (value == "flame") return zenurik;
			return unknown;
		}

		unsigned price(Pol p)
		{
			return p == omni ? 4 : p == umbral ? 6 : 1;
		}
		unsigned drain(Pol mod, Pol slot, unsigned cost, bool bonus)
		{
			if (mod == none || slot == none) return cost;
			if (mod == slot || (slot == omni && mod != umbral)) return bonus ? cost * 2 : (cost + 1) / 2;
			return bonus ? cost * 4 / 5 : (cost * 5 + 2) / 4;
		}

		struct Mod
		{
			FormaLoadout::Mod const* source{};
			Pol type{};
			unsigned drain{};
			bool fixed{};
			std::array<unsigned, 4> elements{};
			unsigned count{};
		};
		bool add_element(Mod& mod, std::string_view name)
		{
			constexpr std::array<std::string_view, 4> types = {"heat", "cold", "electricity", "toxin"};
			auto pos = std::ranges::find(types, name);
			if (pos == types.end() || mod.count == mod.elements.size()) return false;
			mod.elements[mod.count++] = unsigned(pos - types.begin());
			return true;
		}
		struct Build
		{
			std::array<Mod, max_slots> mods{};
			unsigned occupied{}, movable{};
			bool check_order{};
			std::array<int, 4> pairs{-1, -1, -1, -1};
		};
		struct Elements
		{
			unsigned seen{};
			int pending{-1};
			void add(Mod const& mod, std::array<int, 4>& pairs)
			{
				for (unsigned i = 0; i < mod.count; ++i)
				{
					auto e = mod.elements[i];
					if (seen & (1u << e)) continue;
					seen |= 1u << e;
					if (pending < 0) pending = int(e);
					else
					{
						pairs[pending] = int(e);
						pairs[e] = pending;
						pending = -1;
					}
				}
			}
		};
		struct Problem
		{
			FormaLoadout const& input;
			unsigned size;
			Board before{};
			std::array<bool, max_slots> locked{}, bonus{}, ordinary{};
			std::vector<Build> builds{};
			std::vector<Pol> choices{};
			bool interchangeable{true};

			bool allowed(Pol p) const
			{
				return (p != omni || input.allow_omni) && (p != umbral || input.allow_umbral);
			}

			bool prepare()
			{
				if (!size || size > max_slots || !input.capacity || input.capacity > 512 || input.members.empty() ||
					input.members.size() > 32)
					return false;
				std::set<std::string_view> slots, members;
				std::array<unsigned, unknown> demand{};
				unsigned bonuses = 0, utilities = 0;
				for (unsigned i = 0; i < size; ++i)
				{
					auto& slot = input.slots[i];
					if (slot.id.empty() || !slots.insert(slot.id).second) return false;
					before[i] = polarity(slot.polarity);
					if (before[i] == unknown) return false;
					bonus[i] = slot.role == "aura" || slot.role == "stance";
					locked[i] = slot.swap_locked || slot.role == "stance";
					ordinary[i] = slot.role == "mod";
					if (bonus[i]) ++bonuses;
					else if (slot.role == "exilus") ++utilities;
					else if (!ordinary[i]) return false;
				}
				if (bonuses > 1 || utilities > 1) return false;
				for (auto& member : input.members)
				{
					if (member.id.empty() || !members.insert(member.id).second) return false;
					auto& build = builds.emplace_back();
					// Reserve explicit sources before giving flexible mods internal indices.
					// These indices must not become invented source slots in a report.
					for (auto& src : member.mods)
					{
						if (src.slot.empty()) continue;
						auto it = std::ranges::find(input.slots, src.slot, &FormaLoadout::Slot::id);
						if (it == input.slots.end()) return false;
						unsigned i = unsigned(it - input.slots.begin());
						if (build.mods[i].source) return false;
						build.mods[i].source = &src;
					}
					for (auto& src : member.mods)
					{
						if (!src.slot.empty()) continue;
						unsigned i = 0;
						while (i < size && (!ordinary[i] || build.mods[i].source)) ++i;
						if (i == size || src.fixed || src.name.empty()) return false;
						build.mods[i].source = &src;
					}
					for (unsigned i = 0; i < size; ++i)
					{
						auto& mod = build.mods[i];
						if (!mod.source) continue;
						auto& src = *mod.source;
						if (src.polarity.empty() || !src.drain || *src.drain > 512) return false;
						build.occupied |= 1u << i;
						mod.drain = *src.drain;
						mod.type = polarity(src.polarity);
						if (mod.type == unknown) return false;
						demand[mod.type] += mod.drain;
						mod.fixed = src.fixed || !ordinary[i];
						if (!mod.fixed) build.movable |= 1u << i;
						if (ordinary[i] && mod.fixed) interchangeable = false;
						for (auto& name : src.elements)
							if (!ordinary[i] || !add_element(mod, name)) return false;
					}
					Elements source;
					for (auto& mod : build.mods) source.add(mod, build.pairs);
					if (!member.elemental_order.empty())
					{
						Mod order;
						for (auto& e : member.elemental_order)
							if (!add_element(order, e)) return false;
						Elements expected;
						build.pairs.fill(-1);
						expected.add(order, build.pairs);
						if (source.seen != expected.seen) return false;
					}
					build.check_order = std::popcount(source.seen) > 2;
					if (build.check_order) interchangeable = false;
				}
				// A polarity absent from both the equipment and every build can only
				// introduce mismatches. Neutral and permitted universal slots dominate it.
				for (unsigned i = 0; i < unknown; ++i)
				{
					Pol p = Pol(i);
					if (std::ranges::contains(before, p) || (allowed(p) && (p == none || p == omni || demand[i])))
						choices.push_back(p);
				}
				std::ranges::stable_sort(choices, [&](Pol a, Pol b) { return demand[a] > demand[b]; });
				return true;
			}
		};

		// Count existing movable polarities only once. For a partial layout this
		// underestimates the final cost and is safe for branch-and-bound pruning.
		unsigned cost(Problem const& p, Board const& target, unsigned count)
		{
			constexpr auto invalid = std::numeric_limits<unsigned>::max();
			std::array<unsigned, unknown> pool{};
			for (unsigned i = 0; i < p.size; ++i)
				if (!p.locked[i]) ++pool[p.before[i]];
			unsigned total = 0;
			for (unsigned i = 0; i < count; ++i)
			{
				auto to = target[i];
				if (p.locked[i])
				{
					if (p.before[i] == to) continue;
				}
				else if (pool[to])
				{
					--pool[to];
					continue;
				}
				if (!p.allowed(to)) return invalid;
				total += price(to);
			}
			if (count == p.size && !total && p.input.needs_unlock && p.before != target)
			{
				total = invalid;
				for (unsigned i = 0; i < count; ++i)
					if (!p.locked[i] && p.allowed(p.before[i])) total = std::min(total, price(p.before[i]));
			}
			return total;
		}

		struct Budget
		{
			compute::Team& team;
			unsigned left;
			bool depleted{};
			bool step()
			{
				if (!left || (!(left % 256) && team.cancelled()))
				{
					depleted = true;
					return false;
				}
				--left;
				return true;
			}
		};

		struct Placement
		{
			unsigned capacity{}, used{};
			Assignment target{};
		};

		// For a legal prefix the used mod set determines the elements seen and
		// the only possible unfinished pair. Keep the cheapest path to that set.
		struct Memo
		{
			struct Entry
			{
				unsigned generation{}, used{};
			};
			std::vector<Entry> entries;
			unsigned generation{};
			explicit Memo(Problem const& p)
			{
				if (std::ranges::any_of(p.builds, &Build::check_order)) entries.resize((p.size + 1u) << p.size);
			}
		};

		struct Fitter
		{
			Problem const& p;
			Build const& build;
			Board const& board;
			Budget& budget;
			Memo& memo;
			Placement best{};
			Assignment target{};

			// With no elemental ordering constraint each mod/slot cost is independent.
			// Solve the rectangular assignment by shortest augmenting paths (Hungarian).
			// Column zero is the temporary root; the other columns are free mod slots.
			bool match(unsigned used)
			{
				best.used = used;
				best.target = target;
				if (used > best.capacity || !build.movable) return used <= best.capacity;
				Assignment slots{};
				unsigned count = 0;
				for (unsigned i = 0; i < p.size; ++i)
					if (p.ordinary[i] && !build.mods[i].fixed) slots[count++] = i;
				if (unsigned(std::popcount(build.movable)) > count) return false;
				using Costs = std::array<int, max_slots + 1>;
				Costs row_price{}, slot_price{}, owner{}, parent{};
				auto cost_at = [&](unsigned row, unsigned col)
				{
					auto& mod = build.mods[row - 1];
					return int(drain(mod.type, board[slots[col - 1]], mod.drain, false));
				};
				for (auto remaining = build.movable; remaining; remaining &= remaining - 1)
				{
					owner[0] = std::countr_zero(remaining) + 1;
					Costs slack;
					slack.fill(std::numeric_limits<int>::max());
					std::array<bool, max_slots + 1> visited{};
					unsigned col = 0;
					do
					{
						if (!budget.step()) return false;
						visited[col] = true;
						auto row = owner[col];
						unsigned next = 0;
						for (unsigned j = 1; j <= count; ++j)
						{
							if (visited[j]) continue;
							int reduced = cost_at(row, j) - row_price[row] - slot_price[j];
							if (reduced < slack[j])
							{
								slack[j] = reduced;
								parent[j] = int(col);
							}
							if (slack[j] < slack[next]) next = j;
						}
						int delta = slack[next];
						for (unsigned j = 0; j <= count; ++j)
						{
							if (visited[j])
							{
								row_price[owner[j]] += delta;
								slot_price[j] -= delta;
							}
							else slack[j] -= delta;
						}
						col = next;
					} while (owner[col]);
					while (col)
					{
						owner[col] = owner[parent[col]];
						col = unsigned(parent[col]);
					}
				}
				for (unsigned j = 1; j <= count; ++j)
					if (owner[j])
					{
						best.target[owner[j] - 1] = slots[j - 1];
						best.used += unsigned(cost_at(owner[j], j));
					}
				return best.used <= best.capacity;
			}

			void assign(unsigned pos, unsigned remaining, unsigned used, Elements elements)
			{
				if (used >= best.used || !budget.step()) return;
				auto& entry = memo.entries[(pos << p.size) | remaining];
				if (entry.generation == memo.generation && entry.used <= used) return;
				entry = {memo.generation, used};
				if (pos == p.size)
				{
					if (!remaining)
					{
						best.used = used;
						best.target = target;
					}
					return;
				}
				if (!p.ordinary[pos]) return assign(pos + 1, remaining, used, elements);
				bool fixed = (build.occupied & (1u << pos)) && build.mods[pos].fixed;
				auto options = fixed ? 1u << pos : remaining;
				for (; options && !budget.depleted; options &= options - 1)
				{
					auto i = unsigned(std::countr_zero(options));
					auto& mod = build.mods[i];
					auto next = elements;
					auto pairs = build.pairs;
					next.add(mod, pairs);
					if (pairs != build.pairs) continue;
					target[i] = pos;
					assign(pos + 1, remaining & ~(1u << i),
						used + (fixed ? 0 : drain(mod.type, board[pos], mod.drain, false)), next);
				}
				if (!fixed && !budget.depleted) assign(pos + 1, remaining, used, elements);
			}
			bool fit()
			{
				++memo.generation;
				unsigned used = 0;
				best.capacity = p.input.capacity;
				for (unsigned i = 0; i < p.size; ++i)
				{
					target[i] = i;
					auto& mod = build.mods[i];
					if (!mod.fixed) continue;
					unsigned value = drain(mod.type, board[i], mod.drain, p.bonus[i]);
					if (p.bonus[i]) best.capacity += value;
					else used += value;
				}
				if (!build.check_order) return match(used);
				best.used = best.capacity + 1;
				assign(0, build.movable, used, {});
				return best.used <= best.capacity;
			}
		};

		using Score = std::tuple<unsigned, unsigned, unsigned, Board>;
		struct Choice
		{
			Score score{100, 0, 0, {}};
			std::vector<Placement> placements;
		};

		// In the absence of position-sensitive mods normal slots differ only by
		// their multiset. Put interchangeable polarities back in place when possible.
		Board align(Problem const& p, Board board)
		{
			if (!p.interchangeable) return board;
			for (unsigned i = 0; i < p.size; ++i)
			{
				if (!p.ordinary[i] || p.locked[i] || board[i] == p.before[i]) continue;
				for (unsigned j = 0; j < p.size; ++j)
				{
					if (!p.ordinary[j] || p.locked[j] || board[j] == p.before[j] || board[j] != p.before[i]) continue;
					std::swap(board[i], board[j]);
					break;
				}
			}
			return board;
		}

		struct Search
		{
			Problem const& p;
			Budget budget;
			Memo memo;
			Choice best;
			std::vector<Placement> scratch;

			Search(Problem const& problem, compute::Team& team, unsigned steps, Choice const& seed)
				: p(problem), budget{team, steps}, memo(p), best(seed), scratch(p.builds.size())
			{
			}

			unsigned limit() const
			{
				return std::min(p.input.max_cost.value_or(100), std::get<0>(best.score));
			}

			void try_board(Board const& board)
			{
				unsigned price = cost(p, board, p.size);
				if (price > limit()) return;
				unsigned changes = 0, ordinary = 0;
				for (unsigned i = 0; i < p.size; ++i)
				{
					changes += board[i] != p.before[i];
					ordinary += board[i] != omni;
				}
				Score score{price, changes, p.input.prefer_omni ? ordinary : 0, board};
				if (score >= best.score) return;
				for (unsigned i = 0; i < p.builds.size(); ++i)
				{
					Fitter fit{p, p.builds[i], board, budget, memo};
					if (!fit.fit()) return;
					scratch[i] = fit.best;
				}
				best = {score, scratch};
			}

			void visit(Board& board, unsigned pos, Pol minimum)
			{
				if (!budget.step()) return;
				if (pos == p.size) return try_board(align(p, board));
				bool ordered = p.interchangeable && p.ordinary[pos] && !p.locked[pos];
				for (Pol candidate : p.choices)
				{
					if (ordered && candidate < minimum) continue;
					board[pos] = candidate;
					if (pos + 1 < p.size && cost(p, board, pos + 1) > limit()) continue;
					visit(board, pos + 1, ordered ? candidate : minimum);
					if (budget.depleted) return;
				}
			}
		};

		void changes(Problem const& p, Board const& target, FormaPlan& plan)
		{
			using Pair = std::pair<unsigned, unsigned>;
			std::vector<Pair> swaps;
			auto current = p.before;
			for (unsigned i = 0; i < p.size; ++i)
			{
				if (current[i] == target[i] || p.locked[i]) continue;
				for (unsigned j = 0; j < p.size; ++j)
				{
					if (p.locked[j] || current[j] != target[i] || current[j] == target[j]) continue;
					swaps.emplace_back(i, j);
					std::swap(current[i], current[j]);
					break;
				}
			}
			std::vector<unsigned> apply;
			for (unsigned i = 0; i < p.size; ++i)
				if (current[i] != target[i]) apply.push_back(i);
			auto slot = [&](unsigned i) -> std::string const&
			{
				return p.input.slots[i].id;
			};
			current = p.before;
			auto polarize = [&](unsigned i, Pol type)
			{
				plan.operations.push_back({slot(i), {}, names[type]});
				current[i] = type;
			};
			if (p.input.needs_unlock && !swaps.empty())
			{
				if (apply.empty())
				{
					unsigned cheapest = max_slots;
					for (unsigned i = 0; i < p.size; ++i)
						if (!p.locked[i] && p.allowed(current[i]) &&
							(cheapest == max_slots || price(current[i]) < price(current[cheapest])))
							cheapest = i;
					polarize(cheapest, current[cheapest]);
				}
				else
				{
					// Apply to the original donor to unlock swapping without buying an extra Forma.
					unsigned donor = apply.back();
					for (auto it = swaps.rbegin(); it != swaps.rend(); ++it)
					{
						if (donor == it->first) donor = it->second;
						else if (donor == it->second) donor = it->first;
					}
					polarize(donor, target[apply.back()]);
					apply.pop_back();
				}
			}
			for (auto [a, b] : swaps)
			{
				std::swap(current[a], current[b]);
				plan.operations.push_back({slot(a), slot(b), names[current[a]]});
			}
			for (unsigned i : apply) polarize(i, target[i]);
		}

		FormaPlan result(Problem const& p, Choice const& best, bool complete)
		{
			FormaPlan plan;
			if (best.placements.empty())
			{
				plan.status = complete ? FormaPlan::Status::impossible : FormaPlan::Status::limit;
				return plan;
			}
			plan.cost = std::get<0>(best.score);
			plan.status = (complete || !plan.cost) ? FormaPlan::Status::optimal : FormaPlan::Status::feasible;
			auto& board = std::get<3>(best.score);
			plan.item = p.input.item;
			for (unsigned i = 0; i < p.size; ++i)
				plan.slots.emplace_back(p.input.slots[i].id, names[p.before[i]], names[board[i]]);
			changes(p, board, plan);
			for (unsigned b = 0; b < p.builds.size(); ++b)
			{
				auto& fit = plan.builds.emplace_back();
				auto& row = best.placements[b];
				auto& build = p.builds[b];
				fit.member = p.input.members[b].id;
				fit.title = p.input.members[b].title;
				fit.arcanes = p.input.members[b].arcanes;
				fit.ability_override = p.input.members[b].ability_override;
				fit.capacity = row.capacity;
				fit.used = row.used;
				for (unsigned i = 0; i < p.size; ++i)
				{
					if (!(build.occupied & (1u << i))) continue;
					auto& mod = build.mods[i];
					auto j = row.target[i];
					fit.assignments.emplace_back(mod.source->slot, p.input.slots[j].id, names[board[j]],
						drain(mod.type, board[j], mod.drain, p.bonus[i]), mod.source->name, mod.source->rank);
				}
			}
			return plan;
		}
	} // namespace

	Answer solve(compute::Team& team, FormaLoadout const& input)
	{
		Problem p{input, unsigned(input.slots.size())};
		if (!p.prepare()) return std::unexpected(Fault::invalid);
		Search seed(p, team, 1'000'000, {});
		seed.try_board(p.before);
		if (!seed.best.placements.empty()) return result(p, seed.best, true);
		for (auto& build : p.builds)
		{
			Board candidate = p.before;
			for (unsigned i = 0; i < p.size; ++i)
			{
				auto type = build.mods[i].type;
				if (type != none && p.allowed(type)) candidate[i] = type;
			}
			seed.try_board(candidate);
			if (seed.budget.depleted) break;
		}

		// Partition by the first slot, never by the available worker count.
		// Independent budgets and a stable reducer keep cutoffs reproducible.
		auto count = unsigned(p.choices.size());
		struct Branch
		{
			Choice best;
			bool exhausted{};
		};
		std::vector<Branch> branches(count);
		team.lanes(count,
			[&](unsigned i) noexcept
			{
				Search search(p, team, 12'000'000 / count, seed.best);
				Board board{};
				board[0] = p.choices[i];
				auto ordered = p.interchangeable && p.ordinary[0] && !p.locked[0];
				search.visit(board, 1, ordered ? board[0] : none);
				branches[i] = {std::move(search.best), search.budget.depleted};
			});
		if (team.cancelled()) return std::unexpected(Fault::expired);
		bool complete = true;
		for (auto& branch : branches)
		{
			if (branch.best.score < seed.best.score) seed.best = std::move(branch.best);
			complete &= !branch.exhausted;
		}
		return result(p, seed.best, complete);
	}

	Answer authored(compute::Team& team, FormaLoadout& input, ModPin const& catalog)
	{
		auto key = [](std::string_view label)
		{
			std::string result;
			for (unsigned char c : label)
				if (!std::isspace(c)) result += char(std::tolower(c));
			return result;
		};
		std::map<std::string, ModIndex::Mod const*> wanted;
		for (auto& build : input.members)
			for (auto& mod : build.mods)
				if (!mod.name.empty()) wanted.emplace(key(mod.name), nullptr);
		if (wanted.empty()) return solve(team, input);
		std::set<std::string> ambiguous;
		if (catalog)
			for (auto& [id, entry] : catalog->entries)
			{
				auto pos = wanted.find(key(entry.name));
				if (pos == wanted.end()) continue;
				auto*& old = pos->second;
				if (old && (old->base != entry.base || old->limit != entry.limit ||
							   polarity(old->polarity) != polarity(entry.polarity)))
					ambiguous.insert(pos->first);
				old = &entry;
			}
		FormaPlan report;
		auto missing = [&](std::string detail) -> Answer
		{
			report.detail = std::move(detail);
			return std::move(report);
		};
		for (auto& build : input.members)
			for (auto& mod : build.mods)
			{
				if (mod.name.empty()) continue;
				auto label = key(mod.name);
				auto* entry = wanted[label];
				if (ambiguous.contains(label))
				{
					if (!mod.drain || mod.polarity.empty())
						return missing("Ambiguous mod: " + mod.name + ". Specify polarity and cost.");
					continue;
				}
				if (entry)
				{
					if (mod.rank && entry->limit && *mod.rank > *entry->limit)
						return missing("Invalid rank for " + mod.name);
					auto rank = mod.rank ? mod.rank : entry->limit;
					if (entry->base && rank)
					{
						auto expected = unsigned(std::abs(*entry->base)) + *rank;
						if (!mod.drain) mod.drain = expected;
						else if (*mod.drain != expected)
							report.warnings.push_back(
								mod.name + ": using supplied cost instead of " + std::to_string(expected));
					}
					if (mod.polarity.empty()) mod.polarity = entry->polarity;
					else if (!entry->polarity.empty() && polarity(mod.polarity) != polarity(entry->polarity))
						report.warnings.push_back(mod.name + ": using supplied polarity instead of " + entry->polarity);
				}
				if (!mod.drain || mod.polarity.empty())
					return missing(
						(catalog ? "No complete mod definition for " : "Missing mod catalog for ") + mod.name);
			}
		auto answer = solve(team, input);
		if (answer) std::get<FormaPlan>(*answer).warnings = std::move(report.warnings);
		return answer;
	}
} // namespace retinue::service::forma
