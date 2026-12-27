module;
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>
#include <uv.h>

module retinue.daemon.warframe.account.service;
import retinue.operations;
import retinue.daemon.http;

namespace retinue::service::account
{
	namespace
	{
		using Json = std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>;
		Json parse(HttpResponse const& reply)
		{
			return Json(yyjson_read(reply.body().data(), reply.body().size(), 0), yyjson_doc_free);
		}

		yyjson_val* data(Json const& doc)
		{
			auto* root = yyjson_doc_get_root(doc.get());
			if (auto* error = yyjson_obj_get(root, "error"); error && !yyjson_is_null(error)) return nullptr;
			return yyjson_obj_get(root, "data");
		}

		std::string text(yyjson_val* obj, char const* key)
		{
			auto* value = yyjson_obj_get(obj, key);
			if (!yyjson_is_str(value)) return {};
			return {yyjson_get_str(value), yyjson_get_len(value)};
		}

		bool optional_number(yyjson_val* obj, char const* key, std::optional<unsigned>& result)
		{
			auto* field = yyjson_obj_get(obj, key);
			if (!field || yyjson_is_null(field)) return true;
			if (!yyjson_is_uint(field) || yyjson_get_uint(field) > UINT32_MAX) return false;
			result = unsigned(yyjson_get_uint(field));
			return true;
		}

		bool decode(yyjson_val* obj, MarketOrder& order)
		{
			order.id = text(obj, "id");
			order.item = text(obj, "itemId");
			order.subtype = text(obj, "subtype");
			auto side = text(obj, "type");
			if (side == "buy") order.side = OrderSide::buy;
			else if (side == "sell") order.side = OrderSide::sell;
			else return false;
			auto* visible = yyjson_obj_get(obj, "visible");
			if (!yyjson_is_bool(visible)) return false;
			order.visible = yyjson_get_bool(visible);
			auto quantity = yyjson_get_uint(yyjson_obj_get(obj, "quantity"));
			auto price = yyjson_get_uint(yyjson_obj_get(obj, "platinum"));
			if (quantity > UINT32_MAX || price > UINT32_MAX) return false;
			order.quantity = unsigned(quantity);
			order.platinum = unsigned(price);
			return optional_number(obj, "rank", order.rank) && optional_number(obj, "charges", order.charges) &&
			       optional_number(obj, "amberStars", order.amber_stars) &&
			       optional_number(obj, "cyanStars", order.cyan_stars) &&
			       optional_number(obj, "perTrade", order.per_trade) && !order.id.empty() && valid_order(order);
		}

		bool check(Profile& state, HttpResponse const& response)
		{
			if (response.status == 401 || response.status == 403)
			{
				state = {};
				state.issue = MarketAccount::Issue::expired;
				return false;
			}
			if (response.status != 200)
			{
				state.fault = Fault::provider;
				return false;
			}
			auto token = rotation(response);
			if (!token.empty()) state.token = std::move(token);
			return true;
		}
	} // namespace

	bool valid_token(std::string const& token)
	{
		return !token.empty() && token.size() <= 8192 &&
		       std::ranges::all_of(token, [](unsigned char c) { return c >= 33 && c <= 126; });
	}

	std::string rotation(HttpResponse const& response)
	{
		auto& value = response.authorization;
		auto split = value.find(' ');
		if (split != 3 && split != 6) return {};
		auto scheme = value.substr(0, split);
		for (auto& c : scheme) c = char(std::tolower(static_cast<unsigned char>(c)));
		if (scheme != "jwt" && scheme != "bearer") return {};
		auto token = value.substr(split + 1);
		return valid_token(token) ? token : std::string{};
	}

	PrivateCall action(std::string const& origin, std::string const& token, PrivateCall::Method method,
		std::string const& path, std::optional<std::string> json)
	{
		return {Provider::wf_market, origin + path, path == "/v2/orders/my" ? 4u << 20 : 512u << 10, method,
			std::move(json),
			{token.empty() ? "Authorization: JWT" : "Authorization: Bearer " + token, "auth_type: header",
				"Accept: application/json", "Language: en", "Platform: pc", "Crossplay: true"}};
	}

	std::optional<std::string> login(LoginMarket const& input)
	{
		std::unique_ptr<yyjson_mut_doc, decltype(&yyjson_mut_doc_free)> owner(
			yyjson_mut_doc_new(nullptr), yyjson_mut_doc_free);
		auto* doc = owner.get();
		auto* root = yyjson_mut_obj(doc);
		if (!root || !yyjson_mut_obj_add_str(doc, root, "auth_type", "header") ||
			!yyjson_mut_obj_add_str(doc, root, "email", input.email.c_str()) ||
			!yyjson_mut_obj_add_str(doc, root, "password", input.password.c_str()))
			return {};
		yyjson_mut_doc_set_root(doc, root);
		std::unique_ptr<char, decltype(&std::free)> bytes(yyjson_mut_write(doc, 0, nullptr), std::free);
		if (!bytes) return {};
		return std::string(bytes.get());
	}

	Profile authenticate(HttpResponse const& response)
	{
		Profile result;
		if (response.status == 400 || response.status == 401 || response.status == 403) result.fault = Fault::invalid;
		else if (response.status < 200 || response.status >= 300 || (result.token = rotation(response)).empty())
			result.fault = Fault::provider;
		return result;
	}

	Profile profile(Profile state, HttpResponse const& response)
	{
		if (state.fault || state.token.empty() || !check(state, response)) return state;
		auto doc = parse(response);
		auto* user = data(doc);
		auto prior = std::move(state.account);
		state.account = text(user, "id");
		state.name = text(user, "ingameName");
		if ((!prior.empty() && prior != state.account) || !market_id(state.account) || state.name.empty() ||
			state.name.size() > 256 || state.name.contains('\0'))
			state.fault = Fault::provider;
		else if (auto* verified = yyjson_obj_get(user, "verification"); !yyjson_is_bool(verified))
			state.fault = Fault::provider;
		else if (!yyjson_get_bool(verified))
		{
			state = {};
			state.issue = MarketAccount::Issue::unverified;
		}
		return state;
	}

	Snapshot orders(Profile state, HttpResponse const& response)
	{
		Snapshot result;
		if (!state.fault && !state.token.empty() && check(state, response))
		{
			auto doc = parse(response);
			auto* rows = data(doc);
			if (!yyjson_is_arr(rows) || yyjson_arr_size(rows) > 4096) state.fault = Fault::provider;
			else
			{
				result.rows.reserve(yyjson_arr_size(rows));
				auto it = yyjson_arr_iter_with(rows);
				while (auto* row = yyjson_arr_iter_next(&it))
				{
					if (!decode(row, result.rows.emplace_back()))
					{
						state.fault = Fault::provider;
						break;
					}
				}
				std::ranges::sort(result.rows, {}, &MarketOrder::id);
				if (std::ranges::adjacent_find(result.rows, {}, &MarketOrder::id) != result.rows.end())
					state.fault = Fault::provider;
				if (!state.fault)
				{
					result.exact = digest(result.rows, false);
					result.anonymous = digest(result.rows, true);
				}
			}
		}
		result.profile = std::move(state);
		return result;
	}

	EffectState outcome(HttpResponse const& response)
	{
		if (!response.issued) return EffectState::rejected;
		switch (response.status)
		{
		case 400:
		case 401:
		case 403:
		case 404:
		case 409:
		case 422:
		case 429: return EffectState::rejected;
		default: break;
		}
		if (response.status >= 200 && response.status < 300)
		{
			auto doc = parse(response);
			if (data(doc)) return EffectState::confirmed;
		}
		return EffectState::unknown;
	}
} // namespace retinue::service::account
