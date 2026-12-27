module;
#include <climits>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <yyjson.h>

module retinue.poe2.companion.host;
import retinue.document;

namespace retinue::poe2::companion
{
	namespace
	{
		bool text(yyjson_val* parent, char const* key, std::string& out)
		{
			auto* value = yyjson_obj_get(parent, key);
			if (!yyjson_is_str(value) || yyjson_get_len(value) > 4096) return false;
			out.assign(yyjson_get_str(value), yyjson_get_len(value));
			return !out.contains('\0');
		}

		bool number(yyjson_val* parent, char const* key, std::uint64_t& out)
		{
			auto* value = yyjson_obj_get(parent, key);
			if (!yyjson_is_uint(value)) return false;
			out = yyjson_get_uint(value);
			return true;
		}

		bool flag(yyjson_val* parent, char const* key, bool& out)
		{
			auto* value = yyjson_obj_get(parent, key);
			if (!yyjson_is_bool(value)) return false;
			out = yyjson_get_bool(value);
			return true;
		}

		bool position(yyjson_val* log, LogPosition& point)
		{
			if (!number(log, "device", point.device) || !number(log, "inode", point.inode) || !point.inode ||
				!number(log, "offset", point.offset) || !number(log, "reread", point.reread) ||
				!flag(log, "skip", point.skip) || point.offset > INT64_MAX || point.reread > point.offset ||
				point.reread > 4096 || (point.skip && point.reread))
				return false;
			auto gate = [&](char const* key, std::optional<std::uint64_t>& target)
			{
				if (!yyjson_obj_get(log, key)) return true;
				return number(log, key, target.emplace()) && *target <= point.offset + 512 * 1024;
			};
			return gate("trade", point.trade_from) && gate("away", point.away_from) &&
			       yyjson_obj_size(log) == 5u + point.trade_from.has_value() + point.away_from.has_value();
		}
	} // namespace

	Result<std::string> Handoff::encode(Client const& client, Model const& model)
	{
		json::Document doc;
		json::Object out{doc, doc.root};
		out.flag("overlay", client.visibility().overlay);
		out.flag("hud", client.visibility().hud);
		auto player = client.position();
		if (!player) return doc.encode();
		auto session = out.object("player");
		session.number("pid", player->process.pid);
		session.number("started", player->process.started);
		session.text("name", player->character);
		if (auto& id = player->identity)
		{
			auto social = session.object("social");
			social.text("character", id->character);
			social.text("account", id->account);
			social.text("league", id->league);
		}
		if (auto& point = player->log)
		{
			auto log = session.object("log");
			log.number("device", point->device);
			log.number("inode", point->inode);
			log.number("offset", point->offset);
			log.number("reread", point->reread);
			log.flag("skip", point->skip);
			if (point->trade_from) log.number("trade", *point->trade_from);
			if (point->away_from) log.number("away", *point->away_from);
		}
		session.flag("away", model.afk.away);
		session.flag("report", model.afk.away && is_recap(model.afk.requested));
		auto* searches = session.array("searches");
		for (auto& key : model.interests.keys)
		{
			auto label = model.interests.labels.find(key);
			if (label == model.interests.labels.end()) return fail(Errc::invalid, "missing live search label");
			auto row = session.add(searches);
			row.text("key", key);
			row.text("name", label->second.name);
			row.text("color", label->second.color);
		}
		return doc.encode();
	}

	Result<Handoff> Handoff::decode(std::string_view input)
	{
		if (input.size() > 1u << 20) return fail(Errc::invalid, "oversized PoE2 handoff");
		std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
			yyjson_read(input.data(), input.size(), 0), yyjson_doc_free);
		auto* root = yyjson_doc_get_root(doc.get());
		auto* session = yyjson_obj_get(root, "player");
		Handoff state;
		if (yyjson_obj_size(root) != (session ? 3u : 2u) || !flag(root, "overlay", state.visibility.overlay) ||
			!flag(root, "hud", state.visibility.hud))
			return fail(Errc::invalid, "invalid PoE2 handoff");
		if (!session) return state;

		auto& player = state.player.emplace();
		auto* social = yyjson_obj_get(session, "social");
		auto* log = yyjson_obj_get(session, "log");
		auto* searches = yyjson_obj_get(session, "searches");
		std::uint64_t pid{};
		if (yyjson_obj_size(session) != 6u + bool(social) + bool(log) || !number(session, "pid", pid) || !pid ||
			pid > INT_MAX || !number(session, "started", player.process.started) || !player.process.started ||
			!text(session, "name", player.character) || (player.character.empty() && !social) ||
			!flag(session, "away", state.away) || !flag(session, "report", state.report) ||
			(state.report && !state.away) || !yyjson_is_arr(searches) || yyjson_arr_size(searches) > 20)
			return fail(Errc::invalid, "invalid PoE2 player handoff");
		player.process.pid = pid_t(pid);
		if (social)
		{
			auto& id = player.identity.emplace();
			if (yyjson_obj_size(social) != 3 || !text(social, "character", id.character) || id.character.empty() ||
				!text(social, "account", id.account) || !text(social, "league", id.league))
				return fail(Errc::invalid, "invalid PoE2 handoff identity");
		}
		if (log && !position(log, player.log.emplace())) return fail(Errc::invalid, "invalid PoE2 log position");
		for (auto i = yyjson_arr_size(searches); i > 0; --i)
		{
			auto* row = yyjson_arr_get(searches, i - 1);
			std::string key;
			LiveSearch label;
			if (yyjson_obj_size(row) != 3 || !text(row, "key", key) || key.size() != 64 ||
				key.find_first_not_of("0123456789abcdef") != key.npos || state.interests.labels.contains(key) ||
				!text(row, "name", label.name) || !text(row, "color", label.color))
				return fail(Errc::invalid, "invalid PoE2 live search handoff");
			state.interests.remember(std::move(key), std::move(label));
		}
		return state;
	}

	void Handoff::restore(Model& model, Time now)
	{
		model.interests = std::move(interests);
		if (away)
		{
			model.afk.observe(true, model.files.settings.recap, now);
			if (!report) model.afk.dismiss();
		}
	}
} // namespace retinue::poe2::companion
