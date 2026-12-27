module;
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <expected>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

module retinue.wfgui.domain.session;
import retinue.session.service;
import retinue.operation;
import retinue.pictures;

namespace retinue::wfgui
{
	using namespace std::chrono_literals;
	using namespace service;
	namespace
	{
		using Poll = session::Poll;

		// The daemon bounds each long poll. Only a watch issued with an accepted
		// cursor can renew without a new snapshot. A timed-out baseline is a failure.
		bool idle_watch(Answer const& reply, bool following)
		{
			return following && !reply && reply.error() == Fault::timeout;
		}

		// Desktop sockets admit private operations only. Keep the main lease open
		// while signed out; the long presence watch must not block account writes.
		struct Channel
		{
			std::optional<Connection> connection;
			std::optional<Poll::Watch> idle;
			std::uint64_t epoch{};
			Time deadline{};
			bool waiting{};

			Status send(Operation operation, Time until)
			{
				if (!connection || waiting) return fail(Errc::invalid, "desktop channel not ready");
				if (auto ok = connection->begin(std::move(operation)); !ok) return ok;
				waiting = true;
				idle.reset();
				deadline = until;
				return {};
			}

			Result<std::optional<Answer>> advance(Time now, Poll const& poll)
			{
				if (auto watched = std::exchange(idle, {}); watched && poll.readable(*watched))
					return fail(Errc::io, "desktop session disconnected");
				if (!connection)
				{
					auto opened = Connection::connect(endpoint());
					if (!opened) return std::unexpected(opened.error());
					connection = std::move(*opened);
					if (auto ok = send(AttachDesktop{}, now + 5s); !ok) return std::unexpected(ok.error());
				}
				if (!waiting) return {};
				if (now >= deadline) return fail(Errc::io, "desktop request timed out");
				auto reply = connection->advance();
				if (!reply || !*reply) return reply;
				waiting = false;
				if (epoch) return reply;
				auto& answer = **reply;
				if (!answer) return fail(Errc::io, "desktop session refused");
				auto* lease = std::get_if<DesktopLease>(&*answer);
				if (!lease || !lease->epoch) return fail(Errc::decode, "invalid desktop lease");
				epoch = lease->epoch;
				return {};
			}

			void watch(Poll& poll)
			{
				if (!connection) return;
				auto handle = connection->watch(poll);
				if (!waiting) idle = handle;
				else if (deadline != Time::max()) poll.wake_at(deadline);
			}
		};

		// A channel owns one outstanding read. Cancelling a page drops its socket,
		// including partially read replies, before issuing a different interest.
		struct Interest
		{
			session::Read query;
			Time due{};
			bool baseline{true};
			void cancel()
			{
				query.cancel();
				due = {};
				baseline = true;
			}
			void watch(Poll& poll) const
			{
				if (query.pending())
				{
					std::optional<Time> until;
					query.watch(poll, until);
					if (until && *until != Time::max()) poll.wake_at(*until);
				}
				else if (due != Time::max()) poll.wake_at(due);
			}
			template <class T>
			void failed(Feed<T>& feed, Time now, std::string_view issue, bool busy = false)
			{
				due = now + (busy ? 500ms : 30s);
				baseline = true;
				feed.error = issue;
				feed.loading = false;
			}
			template <class Wire = void, class T, class Request, class Accept>
			void run(Time now, Feed<T>& feed, Request request, Accept accept, std::uint64_t epoch = 0,
				std::string_view invalid = {}, std::string const* continuation = nullptr)
			{
				auto following = [&]
				{
					return epoch && !baseline && (!continuation || continuation->empty());
				};
				if (query.pending())
				{
					auto reply = query.take(now);
					if (!reply) return failed(feed, now, reply.error().operation);
					if (!*reply) return;
					auto& answer = **reply;
					if (idle_watch(answer, following()))
					{
						due = now;
					}
					else
					{
						if (!answer)
						{
							if (continuation && !continuation->empty() && answer.error() == Fault::conflict)
							{
								baseline = true;
								due = now;
								return;
							}
							if (answer.error() == Fault::invalid && !invalid.empty())
							{
								failed(feed, now, invalid);
								due = Time::max();
								return;
							}
							return failed(feed, now, describe(answer.error()), answer.error() == Fault::busy);
						}
						using Payload = std::conditional_t<std::is_void_v<Wire>, T, Wire>;
						auto* page = std::get_if<Payload>(&*answer);
						if (!page) return failed(feed, now, "unexpected desktop response");
						if constexpr (requires { page->cursor; })
						{
							if (epoch && page->cursor.epoch != epoch)
								return failed(feed, now, "service generation changed", true);
						}
						feed.error = {};
						feed.loading = false;
						baseline = false;
						due = accept(std::move(*page));
					}
				}
				if (now < due) return;
				auto op = request();
				if (auto ok = query.start(std::move(op), following() ? Time::max() : now + 45s); !ok)
					return failed(feed, now, ok.error().operation);
				feed.loading = !following();
			}

			template <class Watch, class T>
			void follow(Time now, Feed<T>& feed, std::uint64_t epoch)
			{
				run(
					now, feed, [&] { return Watch{baseline ? Cursor{} : feed.value->cursor}; },
					[&](T page)
					{
						feed.value = std::make_shared<T const>(std::move(page));
						return now;
					},
					epoch);
			}
		};

		ReadDataset market_search(std::string const& input)
		{
			// A search box is a literal, never a CLI query expression.
			std::string literal = "\"";
			for (char c : input)
			{
				if (c == '"' || c == '\\') literal += '\\';
				literal += c;
			}
			literal += '"';
			return ReadDataset{"market", std::move(literal), {"slug", "name", "image"}, "name", false, 0, 8, {}};
		}

		// Public item metadata is independent of both the private order channel and
		// the rail query. Never use a text match to associate an order with an item.
		struct OrderReads
		{
			Interest lookup;
			std::shared_ptr<MarketAccount const> owner;
			Cursor inventory{};
			std::vector<std::string> missing;
			OrderItems resolved;

			void reset(DesktopState& data)
			{
				lookup.cancel();
				owner.reset();
				missing.clear();
				resolved.clear();
				data.order_items = {};
			}
			void watch(Poll& poll) const
			{
				if (!missing.empty()) lookup.watch(poll);
			}
			void advance(Time now, DesktopState& data, bool visible)
			{
				auto& page = data.account.value;
				auto& feed = data.order_items;
				if (!visible || !page || page->account.empty() || page->orders.empty())
				{
					if (owner) reset(data);
					return;
				}
				auto revision = data.arsenal.value ? data.arsenal.value->cursor : Cursor{};
				if (owner != page || inventory != revision)
				{
					auto previous =
						owner && owner->account == page->account && inventory == revision ? feed.value : nullptr;
					reset(data);
					inventory = revision;
					owner = page;
					for (auto& order : page->orders)
					{
						if (previous)
						{
							if (auto known = previous->find(order.item); known != previous->end())
							{
								resolved.insert(*known);
								continue;
							}
						}
						if (market_id(order.item)) missing.push_back(order.item);
					}
					std::ranges::sort(missing);
					missing.erase(std::unique(missing.begin(), missing.end()), missing.end());
					if (missing.empty()) feed.value = std::make_shared<OrderItems const>(std::move(resolved));
					else if (!resolved.empty()) feed.value = std::make_shared<OrderItems const>(resolved);
				}
				if (missing.empty()) return;
				// Accepting a page can start the next batch in the same run.
				auto end = [&]
				{
					return missing.begin() + std::min<std::size_t>(missing.size(), ReadMarketItems::limit);
				};
				lookup.run<MarketItems>(
					now, feed, [&] { return ReadMarketItems{{missing.begin(), end()}}; },
					[&](MarketItems result)
					{
						if (result.cursor.epoch != data.epoch ||
							!std::ranges::all_of(result.entries, [&](auto& row)
								{ return std::binary_search(missing.begin(), end(), row.item.item_id); }))
						{
							feed.error = "Unexpected market catalog response";
							return now + 30s;
						}
						for (auto& row : result.entries)
						{
							auto id = row.item.item_id;
							resolved.emplace(std::move(id), std::move(row));
						}
						missing.erase(missing.begin(), end());
						if (missing.empty())
						{
							feed.value = std::make_shared<OrderItems const>(std::move(resolved));
							return Time::max();
						}
						feed.value = std::make_shared<OrderItems const>(resolved);
						return now;
					});
			}
		};

		struct MarketReads
		{
			Interest matches, quote;
			MarketDemand demand;
			void reset(DesktopState& data)
			{
				matches.cancel();
				quote.cancel();
				demand = {};
				data.matches = {};
				data.book_item.reset();
				data.book = {};
			}
			void advance(Time now, DesktopState& data, MarketDemand const& next)
			{
				if (demand.query != next.query || demand.submitted != next.submitted)
				{
					matches.cancel();
					data.matches = {};
					demand.query = next.query;
					demand.submitted = next.submitted;
					if (!next.submitted)
					{
						auto chars =
							std::ranges::count_if(next.query, [](unsigned char c) { return (c & 0xc0) != 0x80; });
						matches.due = chars >= 2 ? now + 180ms : Time::max();
					}
				}
				if (!demand.query.empty())
				{
					matches.run<DatasetPage>(
						now, data.matches, [&] { return market_search(demand.query); },
						[&](DatasetPage page)
						{
							if (page.cursor.epoch != data.epoch || page.fields.size() != 3 ||
								page.fields[0] != "slug" || page.fields[1] != "name" || page.fields[2] != "image")
							{
								data.matches.error = "unexpected market search";
								return Time::max();
							}
							std::vector<MarketItem> rows;
							for (auto& row : page.rows)
							{
								auto* slug = std::get_if<std::string>(&row[0]);
								auto* name = std::get_if<std::string>(&row[1]);
								auto* image = std::get_if<std::string>(&row[2]);
								if (!slug || !valid_slug(*slug) || !name || name->empty()) continue;
								rows.emplace_back(
									std::move(*slug), std::move(*name), image ? std::move(*image) : std::string{});
							}
							data.matches.value = std::make_shared<std::vector<MarketItem> const>(std::move(rows));
							return Time::max();
						});
				}
				bool refresh = demand.book == next.book && demand.refresh != next.refresh && !quote.query.pending();
				demand.refresh = next.refresh;
				if (demand.book != next.book)
				{
					quote.cancel();
					if (!demand.book || !next.book || demand.book->slug != next.book->slug ||
						demand.book->component != next.book->component)
						data.book_item.reset();
					data.book = {};
					demand.book = next.book;
				}
				if (demand.book)
				{
					auto& key = *demand.book;
					if (refresh) quote.due = now;
					quote.run(
						now, data.book, [&] { return ReadQuote{key.slug, false, key.variant, key.component, refresh}; },
						[&](Sale sale)
						{
							if (sale.component != key.component || (!key.slug.empty() && sale.slug != key.slug) ||
								!sale.book)
							{
								data.book.error = "missing market book";
								return Time::max();
							}
							auto due = now + std::chrono::milliseconds(std::max(1000u, sale.valid_for_ms));
							if (!data.book_item || *data.book_item != sale.book->item)
								data.book_item = std::make_shared<ListingInfo const>(sale.book->item);
							data.book.value = std::make_shared<Sale const>(std::move(sale));
							return due;
						},
						0, key.component.empty() ? "Item or variant unavailable" : "No unique listing for this part");
				}
			}
			void watch(Poll& poll) const
			{
				if (!demand.query.empty()) matches.watch(poll);
				if (demand.book) quote.watch(poll);
			}
		};

		// One cancellable interest uses the provider's existing admission and cache.
		// Only the accepted window of identities participates in scheduling.
		template <class Page, class Source = typename Page::Row>
		struct VisibleReads
		{
			using Row = Source;
			struct Entry
			{
				Row const* baseline;
				Time due;
			};
			std::map<std::string, Entry, std::less<>> targets;
			std::vector<std::string> visible;
			std::string active;
			session::Read query;
			Time wake = Time::max();
			bool changed{};

			void reset()
			{
				query.cancel();
				active.clear();
				visible.clear();
				targets.clear();
				wake = Time::max();
				changed = false;
			}
			void present(std::vector<std::string> paths)
			{
				if (paths == visible) return;
				visible = std::move(paths);
				if (query.pending() && !std::ranges::contains(visible, active))
				{
					query.cancel();
					active.clear();
				}
				changed = true;
			}
			void advance(Time now, auto request, auto publish)
			{
				if (changed)
				{
					changed = false;
					wake = now + 100ms;
				}
				if (query.pending())
				{
					auto result = query.take(now);
					if (result && !*result) return;
					if (auto it = targets.find(active); it != targets.end())
					{
						it->second.due = now + 30s;
						if (result && **result)
							if (auto* reply = std::get_if<Page>(&***result)) publish(*reply, it->second);
					}
					active.clear();
					wake = now;
				}
				if (now < wake) return;
				wake = Time::max();
				// A short-lived empty book must not keep renewing ahead of a
				// still-unpriced row. Preserve viewport order for equal deadlines.
				auto next = targets.end();
				for (auto& path : visible)
				{
					auto target = targets.find(path);
					if (target == targets.end() || target->second.due >= wake) continue;
					next = target;
					wake = target->second.due;
				}
				if (next == targets.end() || wake > now) return;
				if (query.start(request(next->first), now + 45s)) active = next->first;
				else
				{
					next->second.due = now + 5s;
					wake = now + 5s;
				}
			}
			void watch(Poll& poll) const
			{
				if (changed) return poll.wake_at({});
				if (!query.pending())
				{
					if (wake != Time::max()) poll.wake_at(wake);
					return;
				}
				std::optional<Time> until;
				query.watch(poll, until);
				if (until) poll.wake_at(*until);
			}
		};

		struct ComparisonReads : VisibleReads<Sale, MarketOrder>
		{
			std::shared_ptr<MarketAccount const> owner;
			std::shared_ptr<OrderItems const> items;

			void clear(DesktopState& data)
			{
				reset();
				owner.reset();
				items.reset();
				data.comparisons.reset();
			}
			void refresh(DesktopState& data, Time now)
			{
				auto& current = data.order_items.value;
				if (!current || !data.account.value)
				{
					if (owner) clear(data);
					return;
				}
				if (owner != data.account.value || items != current)
				{
					clear(data);
					owner = data.account.value;
					items = current;
					for (auto& row : owner->orders)
					{
						if (!items->contains(row.item)) continue;
						targets.emplace(row.id, Entry{&row, now});
					}
				}
				advance(
					now,
					[&](auto& id)
					{
						auto& row = *targets.at(id).baseline;
						MarketVariant variant{row.rank, row.charges, row.amber_stars, row.cyan_stars, row.subtype};
						return ReadQuote{items->at(row.item).slug, true, std::move(variant)};
					},
					[&](Sale& sale, Entry& entry)
					{
						auto& row = *entry.baseline;
						if (!sale.book || sale.slug != items->at(row.item).slug || sale.book->item.item_id != row.item)
							return;
						entry.due = now + std::chrono::milliseconds(std::max(1000u, sale.valid_for_ms));
						auto& offers = row.side == OrderSide::sell ? sale.book->sell : sale.book->buy;
						auto it = std::ranges::find(offers, row.per_trade.value_or(1), &PublicBook::Offer::per_trade);
						std::optional<unsigned> price;
						if (it != offers.end()) price = it->platinum;
						if (data.comparisons && data.comparisons->contains(row.id) &&
							data.comparisons->at(row.id) == price)
							return;
						auto next = std::make_shared<Comparisons>();
						if (data.comparisons) *next = *data.comparisons;
						(*next)[row.id] = price;
						data.comparisons = std::move(next);
					});
			}
		};

		struct PlannerReads : VisibleReads<RelicSelection>
		{
			void clear(DesktopState& data)
			{
				reset();
				data.valued.clear();
				++data.valuation_revision;
			}
			void replace(DesktopState& data, RelicSelection page, Time now)
			{
				clear(data);
				data.relics.value = std::make_shared<RelicSelection const>(std::move(page));
				for (auto& row : data.relics.value->items)
					if (row.valid_for_ms)
						targets.emplace(row.item, Entry{&row, now + std::chrono::milliseconds(*row.valid_for_ms)});
			}
			void publish(DesktopState& data, Time now, RelicSelection& reply, Entry& entry)
			{
				if (!reply.planner || reply.items.size() != 1) return;
				auto& row = reply.items.front();
				auto& base = *entry.baseline;
				if (row.item != active || row.family != base.family || row.name != base.name ||
					row.refinements.size() != base.refinements.size() || row.rewards.size() != base.rewards.size())
					return;
				// A quote cannot change ownership, drop tables or inventory keys.
				auto priced = std::make_shared<Row>(base);
				for (unsigned i = 0; i < row.refinements.size(); ++i)
				{
					auto& cell = priced->refinements[i];
					if (cell.item != row.refinements[i].item) return;
					cell.platinum = row.refinements[i].platinum;
					cell.platinum_gain = row.refinements[i].platinum_gain;
				}
				for (unsigned i = 0; i < row.rewards.size(); ++i)
				{
					auto& cell = priced->rewards[i];
					if (cell.slug != row.rewards[i].slug || cell.item != row.rewards[i].item) return;
					cell.platinum = row.rewards[i].platinum;
				}
				priced->platinum = row.platinum;
				priced->valid_for_ms = row.valid_for_ms;
				data.valued.insert_or_assign(active, std::move(priced));
				++data.valuation_revision;
				if (row.valid_for_ms && *row.valid_for_ms)
					entry.due = now + std::chrono::milliseconds(*row.valid_for_ms);
			}
			void refresh(DesktopState& data, Time now, std::string const& family, unsigned squad)
			{
				advance(
					now, [&](auto& path) { return ReadRelics{family, true, true, true, squad, path}; },
					[&](auto& reply, auto& entry) { publish(data, now, reply, entry); });
			}
		};

		struct AppraisalReads : VisibleReads<Appraisals>
		{
			Interest list;
			std::optional<AppraisalScope> scope;

			void clear(DesktopState& data)
			{
				reset();
				list.cancel();
				scope.reset();
				data.estimates.clear();
				data.appraisals = {};
				++data.valuation_revision;
			}
			void refresh(DesktopState& data, Time now)
			{
				auto mark = data.arsenal.value->cursor;
				list.run(
					now, data.appraisals, [&] { return ReadAppraisals{mark, *scope}; },
					[&](Appraisals page)
					{
						if (page.arsenal != mark || page.scope != scope) return now + 5s;
						reset();
						data.estimates.clear();
						auto base = std::make_shared<Appraisals const>(std::move(page));
						for (auto& row : base->items)
						{
							targets.emplace(row.item, Entry{&row, now + std::chrono::milliseconds(row.valid_for_ms)});
							data.estimates.emplace(row.item, std::shared_ptr<Row const>(base, &row));
						}
						data.appraisals.value = std::move(base);
						++data.valuation_revision;
						return Time::max();
					});
				advance(
					now, [&](auto& path) { return ReadAppraisals{mark, *scope, path}; },
					[&](Appraisals& page, Entry& entry)
					{
						if (page.arsenal != mark || page.scope != scope || page.items.size() != 1) return;
						auto& row = page.items.front();
						if (row.item != active || row.slug != entry.baseline->slug ||
							row.subtype != entry.baseline->subtype)
							return;
						// Keep the accepted identity, parent and stock evidence across a refresh.
						if (row.valid_for_ms) entry.due = now + std::chrono::milliseconds(row.valid_for_ms);
						else return;
						auto& slot = data.estimates.at(active);
						if (slot->platinum == row.platinum && slot->bid == row.bid) return;
						auto value = std::make_shared<Row>(*entry.baseline);
						value->platinum = row.platinum;
						value->bid = row.bid;
						value->valid_for_ms = row.valid_for_ms;
						slot = std::move(value);
						++data.valuation_revision;
					});
			}
		};
	} // namespace

	struct Desktop::State
	{
		DesktopState data;
		Channel primary, presence;
		session::ArtworkChecks artwork;
		Interest arsenal, calendar, fissures, notifications, relics, groups;
		Interest upgrades;
		Interest mastery;
		std::optional<ReadUpgrades> requested_upgrades;
		session::Read policy;
		session::Read storage;
		// Measurements are disposable. A confirmed deletion belongs to the desktop,
		// not the lifetime of Settings, and is never replayed after losing its receipt.
		struct Cleanup
		{
			bool pending{};
			std::string_view warning;

			void interrupted(Feed<ArtworkUsage>& row)
			{
				pending = false;
				warning = "Cleanup interrupted. Check the current size before retrying.";
				row = {};
				row.error = warning;
			}
			void finish(Feed<ArtworkUsage>& row, ArtworkUsage const* usage, std::string_view error)
			{
				if (std::exchange(pending, false)) warning = error;
				row = {};
				if (usage) row.value = std::make_shared<ArtworkUsage const>(*usage);
				row.error = warning.empty() ? error : warning;
			}
		} downloads, local;
		compute::Executor* pool{};
		std::string thumbnail_directory;
		session::Operation<ArtworkUsage> thumbnails;
		MarketReads market;
		OrderReads orders;
		ComparisonReads comparisons;
		PlannerReads planner;
		AppraisalReads appraisal;
		Time connect_at{}, account_at{}, presence_at{};
		std::optional<Time> fissure_expiry;
		std::uint64_t fissure_expiry_ms{};
		std::chrono::milliseconds backoff{100};
		std::optional<MarketRequest> edit;
		std::optional<LookupOrderChange> uncertain;
		enum class Action
		{
			idle,
			read,
			edit,
			lookup,
			images
		} action{};
		std::optional<std::string> family;
		Builds listing;
		bool activity{}, builds{};
		unsigned squad{4};

		void disconnect(Time now, Error why)
		{
			planner.clear(data);
			appraisal.clear(data);
			// Public events and local storage survive lease loss. Watches restart at an empty cursor.
			DesktopState cached;
			cached.thumbnails = std::move(data.thumbnails);
			cached.calendar.value = std::move(data.calendar.value);
			cached.fissures.value = std::move(data.fissures.value);
			data = std::move(cached);
			if (uncertain) data.order = EffectReceipt{uncertain->identity, EffectState::unknown};
			if (policy.pending()) data.notification_error = "Notification change interrupted";
			policy.cancel();
			storage.cancel();
			if (downloads.pending)
			{
				downloads.interrupted(data.storage);
				data.storage = {}; // Re-measure on reconnect; the warning survives independently.
			}
			market.reset(data);
			orders.reset(data);
			comparisons.clear(data);
			data.disconnected = why.operation;
			artwork.finish(false, now);
			primary = {};
			presence = {};
			if (action == Action::edit || edit) data.account_error = "Account change interrupted";
			action = Action::idle;
			edit.reset();
			arsenal.cancel();
			mastery.cancel();
			upgrades.cancel();
			requested_upgrades.reset();
			notifications.cancel();
			calendar.cancel();
			fissures.cancel();
			relics.cancel();
			groups.cancel();
			listing = {};
			family.reset();
			account_at = presence_at = {};
			connect_at = now + backoff;
			backoff = std::min(5'000ms, backoff * 2);
		}

		void lose_owner(Time now)
		{
			// Both sockets hold the same desktop lease. Use the completed watch instead
			// of flushing a buffered edit or accepting a reply for the retired owner.
			if (primary.waiting && action != Action::images)
			{
				primary = std::move(presence);
				action = Action::idle;
			}
			presence = {};
			presence_at = {};
			data.presence = {};
			data.account = {nullptr, {}, true};
			data.account_pending = false;
			data.account_error = {};
			data.order.reset();
			edit.reset();
			uncertain.reset();
			account_at = now;
		}

		void accept_presence(MarketPresence status)
		{
			// Preference writes and watch notifications travel on independent sockets.
			if (data.presence.value && status.cursor.revision < data.presence.value->cursor.revision) return;
			presence_at = {};
			data.presence = {std::make_shared<MarketPresence const>(std::move(status)), {}, false};
		}

		void account_reply(Time now, Answer answer)
		{
			auto previous = std::exchange(action, Action::idle);
			data.account_pending = false;
			data.account.loading = false;
			if (!answer)
			{
				auto issue = describe(answer.error());
				if (previous == Action::read)
				{
					data.account.error = issue;
					account_at = now + (answer.error() == Fault::busy ? 500ms : 30s);
				}
				else
				{
					data.account_error = issue;
					if (previous == Action::lookup && answer.error() == Fault::busy)
					{
						account_at = now + 500ms;
						return;
					}
					uncertain.reset();
					account_at = now;
				}
				return;
			}
			if (auto* page = std::get_if<MarketAccount>(&*answer))
			{
				if (page->cursor.epoch != data.epoch) return disconnect(now, {Errc::io, "service replaced"});
				if (!data.account.value || data.account.value->account != page->account)
				{
					if (data.account.value) data.account_error = {};
					presence = {};
					presence_at = {};
					data.presence = {};
					if (!uncertain || uncertain->account != page->account)
					{
						uncertain.reset();
						data.order.reset();
					}
				}
				bool unavailable = page->issue == MarketAccount::Issue::unavailable;
				data.account = {std::make_shared<MarketAccount const>(std::move(*page)),
					unavailable ? "Could not verify the saved Market session." : "", false};
				account_at = unavailable ? now + 30s : Time::max();
			}
			else if (auto* receipt = std::get_if<EffectReceipt>(&*answer))
			{
				if (uncertain && uncertain->identity != receipt->identity)
					return disconnect(now, {Errc::decode, "unexpected order receipt"});
				if (previous == Action::lookup &&
					(receipt->state == EffectState::confirmed || receipt->state == EffectState::rejected))
					data.account_error = {};
				data.order = std::move(*receipt);
				uncertain.reset();
				account_at = now;
			}
			else if (auto* status = std::get_if<MarketPresence>(&*answer))
			{
				if (!data.account.value || data.account.value->account != status->account) return lose_owner(now);
				if (status->cursor.epoch != data.epoch) return disconnect(now, {Errc::io, "service replaced"});
				accept_presence(std::move(*status));
			}
			else return disconnect(now, {Errc::decode, "unexpected account response"});
		}

		void drive_account(Time now, Poll const& previous)
		{
			if (now < connect_at) return;
			auto reply = primary.advance(now, previous);
			if (!reply) return disconnect(now, reply.error());
			if (!primary.epoch) return;
			if (!data.epoch)
			{
				data.epoch = primary.epoch;
				data.disconnected = {};
				backoff = 100ms;
			}
			if (*reply && action == Action::images)
			{
				action = Action::idle;
				artwork.finish((**reply).has_value() || (**reply).error() == Fault::invalid, now);
			}
			else if (*reply) account_reply(now, std::move(**reply));
			if (!data.epoch || primary.waiting) return;
			if (edit)
			{
				auto request = std::move(*std::exchange(edit, {}));
				if (auto* change = std::get_if<EditOrders>(&request.action))
					uncertain = LookupOrderChange{change->account, change->identity};
				action = Action::edit;
				if (auto ok = primary.send(std::move(request), now + 45s); !ok) disconnect(now, ok.error());
			}
			else if (now >= account_at)
			{
				action = Action::read;
				data.account.loading = true;
				if (auto ok = primary.send(MarketRequest{ReadMarket{}}, now + 45s); !ok) disconnect(now, ok.error());
			}
			else if (uncertain && data.account.value && account_at == Time::max())
			{
				action = Action::lookup;
				data.account_pending = true;
				if (auto ok = primary.send(MarketRequest{*uncertain}, now + 15s); !ok) disconnect(now, ok.error());
			}
			else if (auto report = artwork.next(now))
			{
				action = Action::images;
				if (auto ok = primary.send(std::move(*report), now + 15s); !ok) disconnect(now, ok.error());
			}
		}

		void drive_presence(Time now, Poll const& previous)
		{
			if (!data.account.value || data.account.value->account.empty() || now < presence_at) return;
			auto fail = [&](std::string_view error)
			{
				data.presence.error = error;
				data.presence.loading = false;
				presence = {};
				presence_at = now + 5s;
			};
			auto const& id = data.account.value->account;
			auto reply = presence.advance(now, previous);
			if (!reply) return fail(reply.error().operation);
			if (!presence.epoch || presence.waiting) return;
			if (presence.epoch != primary.epoch) return disconnect(now, {Errc::io, "service replaced"});
			if (*reply && !idle_watch(**reply, data.presence.value && data.presence.error.empty()))
			{
				auto& answer = **reply;
				if (!answer && answer.error() == Fault::conflict) return lose_owner(now);
				if (!answer) return fail(describe(answer.error()));
				auto* page = std::get_if<MarketPresence>(&*answer);
				if (!page) return fail("unexpected presence response");
				if (page->account != id) return lose_owner(now);
				if (page->cursor.epoch != data.epoch) return disconnect(now, {Errc::io, "service replaced"});
				accept_presence(std::move(*page));
			}
			auto cursor = data.presence.value && data.presence.error.empty() ? data.presence.value->cursor : Cursor{};
			if (auto ok = presence.send(MarketRequest{WatchPresence{id, cursor}}, Time::max()); !ok)
				return fail(ok.error().operation);
			data.presence.loading = !data.presence.value;
		}

		Status start_downloads(Time now, bool clear)
		{
			using CacheAction = ArtworkCache::Action;
			auto ok = storage.start(
				ArtworkCache{clear ? CacheAction::clear : CacheAction::measure, data.epoch, Game::warframe}, now + 35s);
			if (!ok) return ok;
			downloads.pending = clear;
			data.storage.loading = true;
			return {};
		}

		void drive_storage(Time now, bool visible)
		{
			auto& row = data.storage;
			if (!visible && !downloads.pending)
			{
				if (storage.pending()) storage.cancel();
				row = {};
				return;
			}
			if (!storage.pending())
			{
				if (row.value || !row.error.empty()) return;
				if (auto ok = start_downloads(now, false); !ok)
				{
					row.error = ok.error().operation;
					return;
				}
			}
			auto result = storage.take(now);
			if (result && !*result) return;
			bool cleared = downloads.pending;
			if (!result && cleared) downloads.interrupted(row);
			else if (!result) downloads.finish(row, nullptr, result.error().operation);
			else if (!**result) downloads.finish(row, nullptr, describe((**result).error()));
			else
			{
				auto* usage = std::get_if<ArtworkUsage>(&***result);
				if (!usage || usage->epoch != data.epoch || usage->game != Game::warframe ||
					usage->cleared_bytes.has_value() != cleared)
					downloads.finish(row, nullptr, "Storage changed. Refresh storage to check.");
				else downloads.finish(row, usage, {});
			}
			if (!visible) row = {};
			else if (cleared && !row.value) (void)start_downloads(now, false);
		}

		Status start_thumbnails(bool clear)
		{
			compute::Graph graph;
			auto output = graph.blocking([directory = thumbnail_directory, clear](std::stop_token stop)
				{ return session::thumbnail_storage(directory, clear, stop); });
			auto ok = thumbnails.start(*pool, std::move(graph), output);
			if (!ok) return ok;
			local.pending = clear;
			data.thumbnails.loading = true;
			return {};
		}

		void drive_thumbnails(bool visible)
		{
			if (!pool) return;
			auto& row = data.thumbnails;
			if (!visible && !local.pending)
			{
				if (thumbnails.busy()) thumbnails.reset();
				row = {};
				return;
			}
			if (thumbnails.busy())
			{
				auto result = thumbnails.take();
				if (!result) return;
				bool cleared = local.pending;
				if (*result) local.finish(row, &**result, {});
				else local.finish(row, nullptr, result->error().operation);
				if (!visible) row = {};
				else if (cleared && !row.value) (void)start_thumbnails(false);
			}
			else if (!row.value && row.error.empty())
			{
				if (auto ok = start_thumbnails(false); !ok) row.error = ok.error().operation;
			}
		}

		void advance(Time now, Poll const& previous, Interests const& interest)
		{
			drive_thumbnails(interest.storage);
			// A queued edit or a ready primary reply may already belong to a retired owner.
			if (data.epoch) drive_presence(now, previous);
			drive_account(now, previous);
			if (!data.epoch) return;
			drive_storage(now, interest.storage);
			if (interest.market) market.advance(now, data, *interest.market);
			else if (market.demand.book || !market.demand.query.empty()) market.reset(data);
			auto previous_page = data.arsenal.value;
			arsenal.follow<WatchArsenal>(now, data.arsenal, data.epoch);
			orders.advance(now, data, interest.orders);
			comparisons.refresh(data, now);
			if (policy.pending())
			{
				auto result = policy.take(now);
				if (!result) data.notification_error = result.error().operation;
				else if (*result)
				{
					auto& reply = **result;
					if (!reply) data.notification_error = describe(reply.error());
					else if (auto* page = std::get_if<Notifications>(&*reply); page && page->cursor.epoch == data.epoch)
					{
						data.notifications = {std::make_shared<Notifications const>(std::move(*page)), {}, false};
						notifications.baseline = false;
					}
					else data.notification_error = "unexpected notification response";
				}
				data.notification_pending = policy.pending();
			}
			if (!policy.pending()) notifications.follow<WatchNotifications>(now, data.notifications, data.epoch);
			if (activity && !interest.activity)
			{
				calendar.cancel();
				fissures.cancel();
				data.calendar.loading = data.fissures.loading = false;
			}
			activity = interest.activity;
			if (activity)
			{
				calendar.follow<WatchCalendar>(now, data.calendar, data.epoch);
				fissures.follow<WatchFissures>(now, data.fissures, data.epoch);
			}
			if (family != interest.relic_family || squad != interest.squad_size || previous_page != data.arsenal.value)
			{
				relics.cancel();
				planner.clear(data);
				if (family != interest.relic_family || squad != interest.squad_size) data.relics = {};
				family = interest.relic_family;
				squad = interest.squad_size;
			}
			if (family)
			{
				relics.run(
					now, data.relics, [&] { return ReadRelics{*family, false, true, true, squad}; },
					[&](RelicSelection page)
					{
						planner.replace(data, std::move(page), now);
						return Time::max();
					});
				planner.refresh(data, now, *family, squad);
			}
			auto scope =
				!family && data.arsenal.value && data.arsenal.value->observed ? interest.appraisal : std::nullopt;
			std::optional<ReadUpgrades> request;
			if (scope == AppraisalScope::upgrades)
			{
				auto mark = data.arsenal.value->upgrades;
				if (mark.revision) request = ReadUpgrades{mark, interest.arcanes};
				else scope.reset();
			}
			if (request != requested_upgrades)
			{
				upgrades.cancel();
				data.upgrades = {};
				requested_upgrades = request;
			}
			if (request)
			{
				upgrades.run(
					now, data.upgrades, [&] { return *request; },
					[&](UpgradeInventory page)
					{
						if (page.cursor != request->expected || page.arcanes != request->arcanes) return now + 500ms;
						data.upgrades.value = std::make_shared<UpgradeInventory const>(std::move(page));
						return Time::max();
					});
			}
			if (scope != appraisal.scope || (scope && previous_page != data.arsenal.value))
			{
				mastery.cancel();
				data.mastery = {};
				data.pending_prices = 0;
				appraisal.clear(data);
				appraisal.scope = scope;
			}
			if (scope) appraisal.refresh(data, now);
			if (scope == AppraisalScope::mastery)
			{
				auto mark = data.arsenal.value->cursor;
				mastery.run(
					now, data.mastery, [mark] { return ReadMastery{mark}; },
					[&](MasterySummary summary)
					{
						if (summary.arsenal != mark) return now + 500ms;
						data.mastery.value = std::make_shared<MasterySummary const>(std::move(summary));
						return Time::max();
					});
				data.pending_prices = std::ranges::count_if(appraisal.visible,
					[&](auto& path)
					{
						auto it = appraisal.targets.find(path);
						return it != appraisal.targets.end() && it->second.due <= now;
					});
			}
			if (builds != interest.builds)
			{
				builds = interest.builds;
				groups.cancel();
				listing = {};
				data.groups.loading = false;
			}
			if (builds)
			{
				groups.run(
					now, data.groups,
					[&]
					{
						if (groups.baseline) listing = {};
						if (!listing.next.empty()) return ReadBuilds{{}, listing.next};
						return ReadBuilds{{}, {}, groups.baseline ? Cursor{} : data.groups.value->cursor};
					},
					[&](Builds page)
					{
						if (!listing.next.empty() && (page.cursor != listing.cursor || page.groups.empty() ||
														 listing.groups.back().id >= page.groups.front().id))
						{
							data.groups.error = "invalid group page";
							listing = {};
							return Time::max();
						}
						if (listing.next.empty()) listing = std::move(page);
						else
						{
							listing.groups.insert(listing.groups.end(), std::make_move_iterator(page.groups.begin()),
								std::make_move_iterator(page.groups.end()));
							listing.next = std::move(page.next);
						}
						if (listing.next.empty())
							data.groups.value = std::make_shared<Builds const>(std::exchange(listing, {}));
						return now;
					},
					data.epoch, {}, &listing.next);
			}
		}
	};

	Desktop::Desktop() : state_(std::make_unique<State>()) {}
	Desktop::~Desktop() = default;
	DesktopState const& Desktop::data() const
	{
		return state_->data;
	}
	void Desktop::advance(
		Time now, session::Poll const& previous, Interests const& interest, std::chrono::system_clock::time_point wall)
	{
		using namespace std::chrono;
		auto& s = *state_;
		auto previous_page = s.data.fissures.value;
		s.advance(now, previous, interest);
		auto& page = s.data.fissures.value;
		if (!interest.activity || !page || page->items.empty())
		{
			s.fissure_expiry.reset();
			return;
		}

		// A replacement baseline can reuse a cursor. Check wall time too, since
		// the steady clock can pause across system suspend.
		auto at = std::uint64_t(duration_cast<milliseconds>(wall.time_since_epoch()).count());
		if (page == previous_page && s.fissure_expiry && now < *s.fissure_expiry && at < s.fissure_expiry_ms) return;

		// A watch can stall or fail across an expiry. Retire rows without changing
		// the accepted cursor or the snapshot pinned by the previous frame.
		s.fissure_expiry.reset();
		auto first = std::ranges::min_element(page->items, {}, &Fissure::expiry_ms);
		if (first->expiry_ms <= at)
		{
			auto visible = std::make_shared<Fissures>(*page);
			std::erase_if(visible->items, [at](Fissure const& row) { return row.expiry_ms <= at; });
			page = std::move(visible);
			if (page->items.empty()) return;
			first = std::ranges::min_element(page->items, {}, &Fissure::expiry_ms);
		}
		s.fissure_expiry_ms = first->expiry_ms;
		auto delay = s.fissure_expiry_ms - at;
		if (delay <= std::uint64_t(duration_cast<milliseconds>(Time::max() - now).count()))
			s.fissure_expiry = now + milliseconds(delay);
	}
	void Desktop::images(ReportArtwork report, Time now)
	{
		state_->artwork.observe(std::move(report), now);
	}
	void Desktop::watch(session::Poll& poll)
	{
		auto& s = *state_;
		s.thumbnails.watch(poll);
		if (s.fissure_expiry) poll.wake_at(*s.fissure_expiry);
		if (!s.primary.connection) return poll.wake_at(s.connect_at);
		s.primary.watch(poll);
		if (!s.data.epoch) return;
		if (!s.primary.waiting)
		{
			if (s.edit) poll.wake_at({});
			else if (s.account_at != Time::max()) poll.wake_at(s.account_at);
			if (auto due = s.artwork.deadline()) poll.wake_at(*due);
		}
		if (s.data.account.value && !s.data.account.value->account.empty())
		{
			if (s.presence.connection) s.presence.watch(poll);
			else poll.wake_at(s.presence_at);
		}
		s.arsenal.watch(poll);
		if (s.storage.pending())
		{
			std::optional<Time> until;
			s.storage.watch(poll, until);
			if (until) poll.wake_at(*until);
		}
		if (s.requested_upgrades) s.upgrades.watch(poll);
		s.market.watch(poll);
		s.orders.watch(poll);
		s.comparisons.watch(poll);
		if (s.policy.pending())
		{
			std::optional<Time> until;
			s.policy.watch(poll, until);
			if (until) poll.wake_at(*until);
		}
		else s.notifications.watch(poll);
		if (s.activity)
		{
			s.calendar.watch(poll);
			s.fissures.watch(poll);
		}
		if (s.family)
		{
			s.relics.watch(poll);
			s.planner.watch(poll);
		}
		if (s.appraisal.scope)
		{
			if (s.appraisal.scope == AppraisalScope::mastery) s.mastery.watch(poll);
			s.appraisal.list.watch(poll);
			s.appraisal.watch(poll);
		}
		if (s.builds) s.groups.watch(poll);
	}
	void Desktop::visible_values(std::vector<std::string> paths)
	{
		if (state_->family) state_->planner.present(std::move(paths));
		else if (state_->appraisal.scope) state_->appraisal.present(std::move(paths));
	}
	void Desktop::visible_orders(std::vector<std::string> ids)
	{
		if (state_->comparisons.owner) state_->comparisons.present(std::move(ids));
	}
	void Desktop::refresh_account()
	{
		// Share an in-flight account read or the readback following an order edit.
		state_->account_at = {};
		if (state_->data.epoch) state_->data.account.loading = true;
	}
	void Desktop::refresh_groups()
	{
		state_->groups.cancel();
		state_->listing = {};
	}
	void Desktop::thumbnails(compute::Executor& executor, std::string directory)
	{
		state_->pool = &executor;
		state_->thumbnail_directory = std::move(directory);
	}
	void Desktop::refresh_storage()
	{
		auto& s = *state_;
		if (!s.storage.pending()) s.data.storage = {};
		if (!s.thumbnails.busy()) s.data.thumbnails = {};
	}
	Status Desktop::clear_artwork(std::shared_ptr<ArtworkUsage const> const& reviewed)
	{
		auto& s = *state_;
		if (reviewed && reviewed->files)
		{
			if (s.pool && reviewed == s.data.thumbnails.value && !s.thumbnails.busy()) return s.start_thumbnails(true);
			if (reviewed == s.data.storage.value && reviewed->game == Game::warframe && s.data.epoch &&
				reviewed->epoch == s.data.epoch && !s.storage.pending())
				return s.start_downloads(Time::clock::now(), true);
		}
		return fail(Errc::invalid, "Storage changed. Refresh storage to check.");
	}
	void Desktop::refresh()
	{
		auto& s = *state_;
		s.account_at = s.connect_at = s.presence_at = {};
		s.arsenal.cancel();
		s.mastery.cancel();
		s.data.mastery = {};
		s.data.pending_prices = 0;
		s.upgrades.cancel();
		s.calendar.cancel();
		s.fissures.cancel();
		s.notifications.cancel();
		s.market.reset(s.data);
		s.orders.reset(s.data);
		s.comparisons.clear(s.data);
		s.relics.cancel();
		s.planner.clear(s.data);
		s.appraisal.clear(s.data);
		refresh_groups();
		refresh_storage();
	}
	Status Desktop::notifications(service::SetNotifications request)
	{
		auto& s = *state_;
		auto const& page = s.data.notifications.value;
		if (!page || request.expected != page->cursor.revision || s.policy.pending())
			return fail(Errc::invalid, "notification settings changed");
		if (auto ok = s.policy.start(std::move(request), Time::clock::now() + 15s); !ok) return ok;
		s.notifications.cancel();
		s.data.notification_error = {};
		s.data.notification_pending = true;
		return {};
	}
	Status Desktop::account(service::MarketRequest request)
	{
		auto& s = *state_;
		auto& page = s.data.account.value;
		if (!s.data.epoch || !page || s.data.account.loading ||
			(s.primary.waiting && s.action != State::Action::images) || s.edit || s.uncertain)
			return fail(Errc::invalid, "account is not ready");
		// A callback from the last presented frame can outlive the account it displayed.
		bool current = std::visit(
			[&](auto const& op)
			{
				using T = std::decay_t<decltype(op)>;
				if constexpr (std::is_same_v<T, LoginMarket>) return page->account.empty();
				else if constexpr (std::is_same_v<T, LogoutMarket>) return op.expected == page->cursor;
				else if constexpr (std::is_same_v<T, EditOrders>)
					return op.account == page->account && op.expected == page->cursor;
				else if constexpr (std::is_same_v<T, ReviewOrderChange>)
					return op.change.account == page->account && op.expected == page->cursor;
				else if constexpr (std::is_same_v<T, SetPresence>)
					return op.account == page->account && s.data.presence.value &&
					       op.expected == s.data.presence.value->cursor;
				else return false;
			},
			request.action);
		if (!current) return fail(Errc::invalid, "account changed");
		s.edit = std::move(request);
		s.data.account_error = {};
		s.data.order.reset();
		s.data.account_pending = true;
		return {};
	}
} // namespace retinue::wfgui
