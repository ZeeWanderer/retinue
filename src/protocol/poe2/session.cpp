module;
#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include <service.pb.h>

module retinue.operations;
import :codec_p;

namespace retinue::service
{
	namespace
	{
		using namespace poe2::state;
		using namespace std::literals;
		bool text(std::string const& value, std::size_t maximum = 256)
		{
			return !value.empty() && bounded(value, maximum);
		}
		void area(wire::ExileArea* out, Zone const& src)
		{
			out->set_name(src.name);
			out->set_town(src.town);
			out->set_key(src.key);
		}
		std::optional<Zone> area(wire::ExileArea const& in)
		{
			if (!text(in.name(), 512) || !in.has_town() || !in.has_key()) return {};
			return Zone{in.name(), in.town(), in.key()};
		}
		void identity(wire::ExileIdentity* out, Identity const& src)
		{
			out->set_character(src.character);
			out->set_account(src.account);
			out->set_league(src.league);
		}
		std::optional<Identity> identity(wire::ExileIdentity const& src)
		{
			if (!text(src.character()) || !text(src.account()) || !text(src.league())) return {};
			return Identity{src.character(), src.account(), src.league()};
		}

		void sample(wire::ObserveExile* out, ObserveExile const& op)
		{
			out->set_sequence(op.sequence);
			out->set_observed_ms(op.observed_ms);
			if (auto& origin = op.process)
			{
				auto* process = out->mutable_process();
				process->set_pid(origin->pid);
				process->set_started(origin->started);
				process->set_executable(origin->executable);
				process->set_image_base(origin->image_base);
			}
			if (auto* error = std::get_if<std::string>(&op.reading)) return out->set_error(*error);
			auto& data = std::get<Snapshot>(op.reading);
			auto* dst = out->mutable_sample();
			dst->set_scene(data.scene);
			for (auto& name : data.states) dst->add_states(name);
			if (auto& p = data.player)
			{
				auto* row = dst->mutable_player();
				row->set_name(p->name);
				if (p->profession) row->set_profession(*p->profession);
				row->set_level(p->level);
				if (p->experience) row->set_experience(*p->experience);
				if (p->gold) row->set_gold(*p->gold);
				if (p->life) row->set_life(*p->life);
			}
			if (data.area) area(dst->mutable_area(), *data.area);
			for (auto& [name, visible] : data.panels)
			{
				auto* panel = dst->add_panels();
				panel->set_name(name);
				if (visible) panel->set_visible(*visible);
			}
			if (auto& s = data.social)
			{
				auto* social = dst->mutable_social();
				if (s->local) identity(social->mutable_local(), *s->local);
				for (auto& member : s->members)
				{
					auto* row = social->add_party();
					row->set_character(member.character);
					row->set_account(member.account);
					if (member.league) row->set_league(*member.league);
					if (member.level) row->set_level(*member.level);
					if (member.profession) row->set_profession(*member.profession);
				}
			}
			if (auto& entities = data.entities)
			{
				auto* dst_entities = dst->mutable_entities();
				dst_entities->set_tree(entities->tree);
				dst_entities->set_area(entities->area);
				dst_entities->set_count(unsigned(entities->count));
				for (auto& monster : entities->unique)
				{
					auto* row = dst_entities->add_unique();
					row->set_id(monster.id);
					row->set_address(monster.address);
					row->set_name(monster.name);
					row->set_life(unsigned(monster.life));
				}
			}
			for (auto& issue : data.issues)
			{
				auto* row = dst->add_issues();
				row->set_field(issue.field);
				row->set_reason(issue.reason);
			}
		}

		bool social(Snapshot& out, wire::ExileSnapshot::Social const& source)
		{
			auto& party = out.social.emplace();
			if (source.has_local())
			{
				party.local = identity(source.local());
				if (!party.local || !out.player || party.local->character != out.player->name) return false;
			}
			if (source.party_size() > 64) return false;
			std::set<std::string_view> names;
			for (auto& row : source.party())
			{
				if (!text(row.character()) || !text(row.account()) || !names.emplace(row.character()).second ||
					(row.has_league() && !text(row.league())) || (row.has_profession() && row.profession() > 254) ||
					(row.has_level() && (!row.level() || row.level() > 100)))
					return false;
				auto& member = party.members.emplace_back();
				member.character = row.character();
				member.account = row.account();
				if (row.has_league()) member.league = row.league();
				if (row.has_profession()) member.profession = row.profession();
				if (row.has_level()) member.level = row.level();
			}
			return true;
		}

		bool population(Snapshot& out, wire::ExileSnapshot::Population const& source)
		{
			auto address = [](std::uint64_t n)
			{
				return n >= 65536 && n <= 0x7fffffff0000ULL && !(n % 8);
			};
			if (!address(source.tree()) || source.count() < 1 || source.count() > 4096 || source.unique_size() > 128 ||
				unsigned(source.unique_size()) > source.count() || (out.area && source.area() != out.area->key))
				return false;
			auto& data = out.entities.emplace();
			data.tree = source.tree();
			data.area = source.area();
			data.count = source.count();
			std::set<std::uint64_t> addresses;
			for (auto& row : source.unique())
			{
				if (row.id() > 0x3fffffff || !address(row.address()) || !addresses.insert(row.address()).second ||
					!text(row.name(), 512) || !row.has_life() || row.life() > INT32_MAX)
					return false;
				data.unique.push_back({row.id(), row.address(), row.name(), int(row.life())});
			}
			std::ranges::sort(data.unique, {}, &Monster::id);
			return std::ranges::adjacent_find(data.unique, {}, &Monster::id) == data.unique.end();
		}

		std::optional<ObserveExile> sample(wire::ObserveExile const& in)
		{
			if (!in.sequence() || !in.observed_ms() || in.observed_ms() > INT64_MAX) return {};
			std::optional<ObserveExile::Origin> origin;
			if (in.has_process())
			{
				auto& p = in.process();
				if (!p.pid() || p.pid() > INT32_MAX || !p.started() || !text(p.executable(), 4096)) return {};
				origin.emplace(p.pid(), p.started(), p.executable(), p.image_base());
			}
			if (in.has_error())
			{
				if (!text(in.error(), 2048)) return {};
				return ObserveExile{in.sequence(), in.observed_ms(), in.error(), std::move(origin)};
			}
			constexpr std::array scenes{
				"unknown"sv, "login"sv, "select_character"sv, "loading"sv, "in_game"sv, "escape_menu"sv};
			constexpr std::array panels{"passive_tree"sv, "inventory"sv, "character_sheet"sv, "stash"sv, "market"sv};
			auto& src = in.sample();
			if (!std::ranges::contains(scenes, src.scene()) || src.states_size() > 16 || src.issues_size() > 16 ||
				src.panels_size() > 5)
				return {};
			Snapshot out;
			out.scene = src.scene();
			for (auto& state : src.states())
			{
				if (!text(state, 64) || std::ranges::contains(out.states, state)) return {};
				out.states.push_back(state);
			}
			for (auto& issue : src.issues())
			{
				if (!text(issue.field(), 64) || !text(issue.reason(), 2048)) return {};
				out.issues.emplace_back(issue.field(), issue.reason());
			}
			if (src.has_player())
			{
				auto& p = src.player();
				if (!text(p.name()) || !p.level() || p.level() > 100 || p.life() < 0 ||
					(p.has_profession() && !text(p.profession(), 128)))
					return {};
				auto& player = out.player.emplace();
				player.name = p.name();
				player.level = p.level();
				if (p.has_profession()) player.profession = p.profession();
				if (p.has_gold()) player.gold = p.gold();
				if (p.has_life()) player.life = p.life();
				if (!std::ranges::contains(out.issues, "experience"sv, &Issue::field))
				{
					if (p.has_experience() && valid_experience(p.level(), p.experience()))
						player.experience = p.experience();
					else if (out.issues.size() < 16)
						out.issues.emplace_back("experience", "XP not verified for this level");
					else return {};
				}
			}
			if (src.has_area() && !(out.area = area(src.area()))) return {};
			for (auto& panel : src.panels())
			{
				if (!std::ranges::contains(panels, panel.name()) || out.panels.contains(panel.name())) return {};
				auto& value = out.panels[panel.name()];
				if (panel.has_visible()) value = panel.visible();
			}
			if (src.has_social() && !social(out, src.social())) return {};
			if (src.has_entities() && !population(out, src.entities())) return {};
			return ObserveExile{in.sequence(), in.observed_ms(), std::move(out), std::move(origin)};
		}

		void totals(wire::ExileProgress::Totals* dst, ExileProgress::Totals const& value)
		{
			dst->set_elapsed_ms(value.elapsed_ms);
			dst->set_deaths(value.deaths);
			if (value.net_xp) dst->set_net_xp(*value.net_xp);
			if (value.net_gold) dst->set_net_gold(*value.net_gold);
		}
		ExileProgress::Totals totals(wire::ExileProgress::Totals const& in)
		{
			ExileProgress::Totals value;
			value.elapsed_ms = in.elapsed_ms();
			value.deaths = in.deaths();
			if (in.has_net_xp()) value.net_xp = in.net_xp();
			if (in.has_net_gold()) value.net_gold = in.net_gold();
			return value;
		}

		void progress(wire::ExileProgress* dst, ExileProgress const& value)
		{
			auto visit = [](wire::ExileProgress::Visit* dst, ExileProgress::Visit const& row)
			{
				area(dst->mutable_area(), row.area);
				totals(dst->mutable_totals(), row.totals);
			};
			totals(dst->mutable_session(), value.session);
			if (value.current) visit(dst->mutable_current(), *value.current);
			for (auto& row : value.recent) visit(dst->add_recent(), row);
			dst->set_completed(value.completed);
			dst->set_town_ms(value.town_ms);
			dst->set_field_ms(value.field_ms);
			if (value.xp_per_hour) dst->set_xp_per_hour(*value.xp_per_hour);
			if (value.eta_seconds) dst->set_eta_seconds(*value.eta_seconds);
		}

		std::optional<ExileProgress> progress(wire::ExileProgress const& in)
		{
			if (!in.has_session() || in.recent_size() > 12 || unsigned(in.recent_size()) > in.completed()) return {};
			ExileProgress value;
			value.session = totals(in.session());
			auto visit = [](wire::ExileProgress::Visit const& src) -> std::optional<ExileProgress::Visit>
			{
				auto zone = area(src.area());
				if (!zone || !src.has_totals()) return {};
				return ExileProgress::Visit{std::move(*zone), totals(src.totals())};
			};
			if (in.has_current())
			{
				value.current = visit(in.current());
				if (!value.current) return {};
			}
			for (auto& src : in.recent())
			{
				auto row = visit(src);
				if (!row) return {};
				value.recent.push_back(std::move(*row));
			}
			value.completed = in.completed();
			value.town_ms = in.town_ms();
			value.field_ms = in.field_ms();
			if (in.has_xp_per_hour()) value.xp_per_hour = in.xp_per_hour();
			if (in.has_eta_seconds()) value.eta_seconds = in.eta_seconds();
			return value;
		}

		void event_value(wire::ExileEvent::Value* dst, ExileEvent::Value const& value)
		{
			std::visit(
				[&]<class T>(T const& v)
				{
					if constexpr (std::is_same_v<T, std::int64_t>) dst->set_number(v);
					else if constexpr (std::is_same_v<T, bool>) dst->set_flag(v);
					else if constexpr (std::is_same_v<T, std::string>) dst->set_text(v);
					else if constexpr (std::is_same_v<T, Zone>) area(dst->mutable_area(), v);
				},
				value);
		}
		bool event_value(ExileEvent::Value& value, wire::ExileEvent::Value const& src)
		{
			if (src.has_number()) value = src.number();
			else if (src.has_flag()) value = src.flag();
			else if (src.has_text())
			{
				if (!text(src.text(), 2048)) return false;
				value = src.text();
			}
			else if (src.has_area())
			{
				auto zone = area(src.area());
				if (!zone) return false;
				value = std::move(*zone);
			}
			else return false;
			return true;
		}
	} // namespace

	static bool live_key(std::string_view key)
	{
		return key.size() == 64 && key.find_first_not_of("0123456789abcdef") == key.npos;
	}
	void write(wire::Request& out, SetLiveSearches const& op)
	{
		auto* request = out.mutable_set_live_searches();
		for (auto& key : op.keys) request->add_keys(key);
	}
	void write(wire::Request& out, WatchLiveSearches const& op)
	{
		write_cursor(out.mutable_watch_live_searches()->mutable_applied(), op.applied);
	}
	void write(wire::Response& out, LiveSearches const& result)
	{
		auto* state = out.mutable_live_searches();
		write_cursor(state->mutable_cursor(), result.cursor);
		state->set_active(result.active);
		state->set_gap(result.gap);
		for (auto& batch : result.batches)
		{
			auto* item = state->add_batches();
			item->set_key(batch.key);
			item->set_count(batch.count);
		}
	}
	void write(wire::Request& out, ObserveExile const& op)
	{
		sample(out.mutable_observe_exile(), op);
	}
	void write(wire::Request& out, RestartExile const& op)
	{
		write_cursor(out.mutable_restart_exile()->mutable_observed(), op.observed);
	}
	void write(wire::Request& out, WatchExile const& op)
	{
		auto* query = out.mutable_watch_exile();
		write_cursor(query->mutable_applied(), op.applied);
		query->set_events(op.events);
		query->set_include_history(op.include_history);
	}
	std::expected<Request, Response> exile_request(wire::Request& in)
	{
		if (in.has_set_live_searches())
		{
			auto& keys = in.set_live_searches().keys();
			auto reject = std::unexpected(Response{in.id(), std::unexpected(Fault::invalid)});
			if (keys.size() > 20) return reject;
			SetLiveSearches op;
			for (auto& key : keys)
			{
				if (!live_key(key)) return reject;
				op.keys.push_back(key);
			}
			std::ranges::sort(op.keys);
			if (std::ranges::adjacent_find(op.keys) != op.keys.end()) return reject;
			return Request{in.id(), std::move(op)};
		}
		if (in.has_watch_live_searches())
			return Request{in.id(), WatchLiveSearches{cursor(in.watch_live_searches().applied())}};
		if (in.has_restart_exile())
		{
			auto seen = cursor(in.restart_exile().observed());
			if (!seen.epoch || !seen.revision)
				return std::unexpected(Response{in.id(), std::unexpected(Fault::invalid)});
			return Request{in.id(), RestartExile{seen}};
		}
		if (in.has_watch_exile())
		{
			auto& watch = in.watch_exile();
			return Request{in.id(), WatchExile{cursor(watch.applied()), watch.events(), watch.include_history()}};
		}
		if (auto op = sample(in.observe_exile())) return Request{in.id(), std::move(*op)};
		return std::unexpected(Response{in.id(), std::unexpected(Fault::invalid)});
	}

	void write(wire::Response& out, ExileSession const& data)
	{
		auto* s = out.mutable_exile();
		write_cursor(s->mutable_cursor(), data.cursor);
		if (data.lease) write_lease(s->mutable_lease(), *data.lease);
		if (data.latest) sample(s->mutable_latest(), *data.latest);
		if (data.identity) identity(s->mutable_identity(), *data.identity);
		if (data.progress) progress(s->mutable_progress(), *data.progress);
		s->set_gap(data.gap);
		s->set_historical(data.historical);
		for (auto& ev : data.events)
		{
			auto* row = s->add_events();
			row->set_sequence(ev.sequence);
			row->set_observed_ms(ev.observed_ms);
			row->set_kind(wire::ExileEvent::Kind(ev.kind));
			row->set_subject(ev.subject);
			if (ev.before.index()) event_value(row->mutable_before(), ev.before);
			event_value(row->mutable_after(), ev.after);
			row->set_entity(ev.entity);
			row->set_address(ev.address);
			row->set_tree(ev.tree);
			row->set_area(ev.area);
		}
	}

	Result<Response> exile_response(wire::Response& in)
	{
		if (in.has_live_searches())
		{
			auto& live = in.live_searches();
			auto bad = fail(Errc::decode, "invalid live search feed");
			if (!live.cursor().epoch() || live.batches_size() > 128 ||
				((!live.active() || live.gap()) && live.batches_size()))
				return bad;
			LiveSearches result{cursor(live.cursor()), live.active(), live.gap(), {}};
			for (auto& batch : live.batches())
			{
				if (!live_key(batch.key()) || !batch.count() || batch.count() > 100) return bad;
				result.batches.push_back({batch.key(), batch.count()});
			}
			return Response{in.id(), std::move(result)};
		}
		auto& s = in.exile();
		ExileSession data;
		data.cursor = cursor(s.cursor());
		data.gap = s.gap();
		data.historical = s.historical();
		auto invalid = fail(Errc::decode, "invalid PoE2 session");
		if (!data.cursor.epoch || s.events_size() > 128 ||
			(data.historical ? (!s.has_latest() || s.has_lease() || s.has_progress() || s.has_identity() || s.gap()) :
							   (!s.has_lease() && s.has_latest())) ||
			(!s.has_latest() && (s.has_progress() || s.has_identity() || s.events_size())))
			return invalid;
		if (s.has_lease())
		{
			data.lease = read_lease(s.lease());
			if (!data.lease || data.lease->game != Game::poe2 || data.lease->epoch != data.cursor.epoch) return invalid;
		}
		if (s.has_latest() && !(data.latest = sample(s.latest()))) return invalid;
		if (s.has_identity() && !(data.identity = identity(s.identity()))) return invalid;
		if (s.has_progress() && !(data.progress = progress(s.progress()))) return invalid;
		for (auto& row : s.events())
		{
			if (!row.sequence() || !row.observed_ms() || !row.kind() || !wire::ExileEvent::Kind_IsValid(row.kind()) ||
				!bounded(row.subject(), 512) || row.sequence() > data.latest->sequence ||
				row.observed_ms() > data.latest->observed_ms ||
				(!data.events.empty() && row.sequence() < data.events.back().sequence))
				return invalid;
			auto& ev = data.events.emplace_back();
			ev.sequence = row.sequence();
			ev.observed_ms = row.observed_ms();
			ev.kind = ExileEvent::Kind(row.kind());
			ev.subject = row.subject();
			if (row.has_before() && !event_value(ev.before, row.before())) return invalid;
			if (!event_value(ev.after, row.after())) return invalid;
			ev.entity = row.entity();
			ev.address = row.address();
			ev.tree = row.tree();
			ev.area = row.area();
		}
		return Response{in.id(), std::move(data)};
	}

	std::string encode_history(ExileSession const& data)
	{
		if (!data.historical || !data.latest || data.lease || data.identity || data.progress || data.gap) return {};
		wire::Response envelope;
		write(envelope, data);
		std::string bytes;
		if (!envelope.exile().SerializeToString(&bytes) || bytes.size() > max_reply) return {};
		return bytes;
	}

	std::optional<ExileSession> decode_history(std::string const& bytes)
	{
		wire::Response envelope;
		if (bytes.empty() || bytes.size() > max_reply || !envelope.mutable_exile()->ParseFromString(bytes) ||
			!envelope.exile().historical())
			return {};
		auto decoded = exile_response(envelope);
		if (!decoded || !decoded->result) return {};
		return std::get<ExileSession>(std::move(*decoded->result));
	}
} // namespace retinue::service
