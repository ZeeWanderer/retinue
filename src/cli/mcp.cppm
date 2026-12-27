module;
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>
#include <yyjson.h>

export module retinue.cli.mcp;
import retinue.tools.output;
import retinue.tools.search;
import retinue.tools.builds;

namespace retinue::cli
{
	namespace
	{
		using namespace service;
		using json::Object;
		using tools::Audience;
		using tools::Clock;
		using namespace std::string_view_literals;
		using namespace std::chrono_literals;
		using Identifier = std::variant<std::string, std::int64_t>;
		constexpr auto protocol = "2025-11-25"sv;
		constexpr auto catalog_uri = "retinue://warframe/datasets"sv;
		constexpr auto syntax_uri = "retinue://query-language"sv;
		constexpr auto schema_prefix = "retinue://warframe/schema/"sv;
		constexpr auto status_uri = "retinue://daemon/status"sv;

		std::string_view text(yyjson_val* value)
		{
			return yyjson_is_str(value) ? std::string_view(yyjson_get_str(value), yyjson_get_len(value)) : ""sv;
		}
		std::string_view field(yyjson_val* row, char const* key)
		{
			return text(yyjson_obj_get(row, key));
		}
		std::optional<Identifier> identifier(yyjson_val* value)
		{
			if (yyjson_is_str(value)) return std::string(text(value));
			if (yyjson_is_sint(value) || (yyjson_is_uint(value) && yyjson_get_uint(value) <= INT64_MAX))
				return yyjson_get_sint(value);
			return {};
		}

		struct Reply
		{
			json::Document data;
			Object root{data, data.root};
			bool structured;

			explicit Reply(std::optional<Identifier> const& id, bool modern = false) : structured(modern)
			{
				root.text("jsonrpc", "2.0");
				if (!id) yyjson_mut_obj_add_null(data.doc, data.root, "id");
				else if (auto* str = std::get_if<std::string>(&*id)) root.text("id", *str);
				else yyjson_mut_obj_add_sint(data.doc, data.root, "id", std::get<std::int64_t>(*id));
			}

			bool send()
			{
				auto encoded = data.encode();
				return encoded && std::puts(encoded->c_str()) >= 0 && std::fflush(stdout) == 0;
			}
			bool error(int code, std::string_view reason)
			{
				auto row = root.object("error");
				yyjson_mut_obj_add_sint(data.doc, row.node, "code", code);
				row.text("message", reason);
				return send();
			}
			bool failure(std::string_view uri, std::string_view reason)
			{
				if (!uri.empty()) return error(-32603, reason);
				json::Document doc;
				Object(doc, doc.root).text("error", reason);
				auto encoded = doc.encode();
				if (!encoded) return error(-32603, encoded.error().operation);
				return content({}, *encoded, true);
			}

			bool content(std::string_view uri, std::string_view value, bool failure = false)
			{
				auto result = root.object("result");
				auto entry = result.add(result.array(uri.empty() ? "content" : "contents"));
				if (uri.empty())
				{
					result.flag("isError", failure);
					// Tool values are serialized documents. Borrow until send, without reparsing a whole page.
					if (structured)
						yyjson_mut_obj_add_val(data.doc, result.node, "structuredContent",
							yyjson_mut_rawn(data.doc, value.data(), value.size()));
					entry.text("type", "text");
				}
				else
				{
					entry.text("uri", uri);
					entry.text("mimeType", uri == syntax_uri ? "text/plain" : "application/json");
				}
				entry.text("text", value);
				return send();
			}
		};

		void resources(Object out, Audience audience)
		{
			auto* list = out.array("resources");
			auto describe = [&](std::string_view uri, std::string_view name, std::string_view detail = {})
			{
				auto row = out.add(list);
				row.text("uri", uri);
				row.text("name", name);
				if (!detail.empty()) row.text("description", detail);
				row.text("mimeType", uri == syntax_uri ? "text/plain" : "application/json");
			};
			describe(catalog_uri, "Warframe datasets");
			describe(syntax_uri, "Query language");
			describe(status_uri, "Daemon status");
			for (auto& table : query::datasets())
				if (tools::visible(table, audience))
					describe(
						std::string(schema_prefix) + std::string(table.name), table.name, tools::description(table));
		}

		void definitions(Object out, Audience audience, tools::RefreshAccess access)
		{
			auto* list = out.array("tools");
			auto tool = [&](char const* name, char const* description, bool read_only = true)
			{
				auto row = out.add(list);
				row.text("name", name);
				row.text("description", description);
				auto annotations = row.object("annotations");
				annotations.flag("readOnlyHint", read_only);
				if (!read_only) annotations.flag("destructiveHint", false);
				auto input = row.object("inputSchema");
				input.text("type", "object");
				input.flag("additionalProperties", false);
				return input;
			};
			tool("daemon_status", "Read the service generation, workload and connected games.").object("properties");
			if (audience == Audience::player)
				tool("poe2_session",
					"Read one PoE2 player observation and recent changes. Check connected and historical before interpreting the data.")
					.object("properties");
			if (access == tools::RefreshAccess::allow)
			{
				auto check = tool("update_knowledge",
					"Refresh one public source. Use recipes or community for lightweight checks, exports or wfcd for complete catalogs.",
					false);
				yyjson_mut_arr_add_str(out.doc(), check.array("required"), "source");
				auto source = check.object("properties").object("source");
				source.text("type", "string");
				auto* names = source.array("enum");
				for (auto& entry : tools::sources)
					yyjson_mut_arr_add_strn(out.doc(), names, entry.name.data(), entry.name.size());
			}
			auto plan = tool(
				"forma_plan", "Plan Forma changes for supplied slots and builds. No files or saved groups are read.");
			yyjson_mut_arr_add_str(out.doc(), plan.array("required"), "loadout");
			auto model = plan.object("properties").object("loadout");
			model.text("type", "object");
			auto* required = model.array("required");
			for (auto key : {"capacity", "slots", "members"}) yyjson_mut_arr_add_str(out.doc(), required, key);
			auto spec = model.object("properties");
			auto capacity = spec.object("capacity");
			capacity.text("type", "integer");
			capacity.number("minimum", 1);
			capacity.number("maximum", 512);
			auto array = [](Object owner, char const* key, unsigned max)
			{
				auto list = owner.object(key);
				list.text("type", "array");
				list.number("maxItems", max);
				auto item = list.object("items");
				item.text("type", "object");
				return item;
			};
			auto slots = array(spec, "slots", 12);
			auto* slot_keys = slots.array("required");
			for (auto key : {"id", "role"}) yyjson_mut_arr_add_str(out.doc(), slot_keys, key);
			auto slot = slots.object("properties");
			for (auto key : {"id", "role", "polarity"}) slot.object(key).text("type", "string");
			slot.object("swap_locked").text("type", "boolean");
			auto builds = array(spec, "members", 32);
			yyjson_mut_arr_add_str(out.doc(), builds.array("required"), "id");
			auto member = builds.object("properties");
			member.object("id").text("type", "string");
			member.object("title").text("type", "string");
			spec.object("item").text("type", "string");
			auto arcanes = array(member, "arcanes", 16);
			yyjson_mut_arr_add_str(out.doc(), arcanes.array("required"), "name");
			auto arcane = arcanes.object("properties");
			arcane.object("name").text("type", "string");
			arcane.object("rank").text("type", "integer");
			for (auto key : {"elemental_order", "ability_override"})
			{
				auto entries = member.object(key);
				entries.text("type", "array");
				entries.object("items").text("type", "string");
			}
			auto mods = array(member, "mods", 12);
			mods.text("description",
				"Use a name for catalog defaults or supply slot, polarity and drain. A fixed mod requires a slot.");
			auto* choices_mod = mods.array("anyOf");
			yyjson_mut_arr_add_str(out.doc(), mods.add(choices_mod).array("required"), "name");
			auto* keys = mods.add(choices_mod).array("required");
			for (auto key : {"slot", "polarity", "drain"}) yyjson_mut_arr_add_str(out.doc(), keys, key);
			auto mod = mods.object("properties");
			for (auto key : {"slot", "polarity", "name"}) mod.object(key).text("type", "string");
			mod.object("rank").text("type", "integer");
			mod.object("drain").text("type", "integer");
			mod.object("fixed").text("type", "boolean");
			auto elements = mod.object("elements");
			elements.text("type", "array");
			elements.object("items").text("type", "string");
			for (auto key : {"needs_unlock", "allow_omni", "allow_umbral", "prefer_omni"})
				spec.object(key).text("type", "boolean");
			spec.object("max_cost").text("type", "integer");
			auto input = tool("query", "Read one Warframe dataset or search several in order. Omit both selectors "
									   "for the public search. Limit and offset apply per dataset.");
			auto properties = input.object("properties");
			auto cursor = properties.object("cursor");
			cursor.text("type", "string");
			cursor.text("description",
				"Supply only the next_cursor from one result to continue that dataset in this session. Restart if its source changed.");
			auto dataset = properties.object("dataset");
			dataset.text("type", "string");
			auto* names = dataset.array("enum");
			auto group = properties.object("datasets");
			group.text("type", "array");
			group.text("description", "Instead of dataset, select a group. Results and errors are per source.");
			group.number("minItems", 1);
			group.number("maxItems", 32);
			auto items = group.object("items");
			items.text("type", "string");
			auto* choices = items.array("enum");
			yyjson_mut_arr_add_str(out.doc(), choices, "default");
			if (audience != Audience::catalog) yyjson_mut_arr_add_str(out.doc(), choices, "all");
			for (auto& table : query::datasets())
				if (tools::visible(table, audience))
				{
					yyjson_mut_arr_add_strn(out.doc(), names, table.name.data(), table.name.size());
					yyjson_mut_arr_add_strn(out.doc(), choices, table.name.data(), table.name.size());
				}
			auto filter = properties.object("filter");
			filter.text("type", "string");
			filter.text("description", query::syntax);
			auto language = properties.object("language");
			language.text("type", "string");
			language.text(
				"description", "Announcement language code. Defaults to en, then uses the first available message.");
			filter.number("maxLength", 2048);
			if (audience != tools::Audience::catalog)
			{
				auto view = properties.object("view");
				view.text("type", "string");
				view.text("description", "Player records: auto, typed, raw or both. Query data.* or typed.* paths.");
			}
			auto columns = properties.object("fields");
			columns.text("type", "array");
			columns.object("items").text("type", "string");
			columns.flag("uniqueItems", true);
			columns.number("maxItems", 32);
			auto order = properties.object("order");
			order.text("type", "string");
			order.text("description", query::sorting);
			properties.object("descending").text("type", "boolean");
			auto offset = properties.object("offset");
			offset.text("type", "integer");
			offset.number("minimum", 0);
			offset.number("maximum", 500000);
			offset.number("default", 0);
			auto limit = properties.object("limit");
			limit.text("type", "integer");
			limit.number("minimum", 0);
			limit.text("description", "Maximum rows; zero returns only the count.");
			limit.number("maximum", 500);
			limit.number("default", 100);
		}

		std::optional<ReadDataset> arguments(yyjson_val* args, std::vector<std::string>& selection)
		{
			if (!args)
			{
				selection.emplace_back("default");
				return ReadDataset{};
			}
			if (!yyjson_is_obj(args)) return {};
			ReadDataset op;
			auto fields = yyjson_obj_iter_with(args);
			while (auto* key = yyjson_obj_iter_next(&fields))
			{
				auto* value = yyjson_obj_iter_get_val(key);
				auto id = text(key);
				if (id == "dataset" && yyjson_is_str(value))
				{
					if (!op.dataset.empty() || !selection.empty() || text(value).empty()) return {};
					op.dataset = text(value);
				}
				else if (id == "datasets" && yyjson_is_arr(value))
				{
					if (!op.dataset.empty() || !selection.empty() || !yyjson_arr_size(value) ||
						yyjson_arr_size(value) > 32)
						return {};
					auto names = yyjson_arr_iter_with(value);
					while (auto* name = yyjson_arr_iter_next(&names))
					{
						if (!yyjson_is_str(name) || text(name).empty()) return {};
						selection.emplace_back(text(name));
					}
				}
				else if (id == "filter" && yyjson_is_str(value)) op.filter = text(value);
				else if (id == "view" && yyjson_is_str(value)) op.view = text(value);
				else if (id == "language" && yyjson_is_str(value)) op.language = text(value);
				else if (id == "order" && yyjson_is_str(value)) op.order = text(value);
				else if (id == "descending" && yyjson_is_bool(value)) op.descending = yyjson_get_bool(value);
				else if (id == "offset" && yyjson_is_uint(value) && yyjson_get_uint(value) <= 500000)
					op.offset = unsigned(yyjson_get_uint(value));
				else if (id == "limit" && yyjson_is_uint(value) && yyjson_get_uint(value) <= 500)
					op.limit = unsigned(yyjson_get_uint(value));
				else if (id == "fields" && yyjson_is_arr(value) && yyjson_arr_size(value) <= 32)
				{
					auto columns = yyjson_arr_iter_with(value);
					while (auto* entry = yyjson_arr_iter_next(&columns))
					{
						if (!yyjson_is_str(entry)) return {};
						op.fields.emplace_back(text(entry));
					}
				}
				else return {};
			}
			if (op.dataset.empty() && selection.empty()) selection.emplace_back("default");
			return op;
		}

		struct Pending
		{
			Identifier id;
			std::string uri;
			std::variant<tools::Invocation, tools::Search> call;
		};

		class Server
		{
			std::string path_;
			Audience audience_;
			tools::RefreshAccess refresh_;
			tools::CatalogRoots roots_;
			enum class Phase
			{
				fresh,
				negotiated,
				ready
			} phase_{};
			std::list<Pending> pending_;
			bool structured_{};
			// Keep only bound query plans, never result rows, live sockets or database handles.
			struct Bookmark
			{
				std::string key;
				ReadDataset query;
			};
			std::list<Bookmark> bookmarks_;
			std::uint64_t serial_{static_cast<std::uint64_t>(Clock::now().time_since_epoch().count())};

			void bookmark(Object row, ReadDataset const& op)
			{
				if (bookmarks_.size() == 128) bookmarks_.pop_front();
				auto& entry = bookmarks_.emplace_back(std::to_string(++serial_), op);
				row.text("next_cursor", entry.key);
			}

			bool start(Identifier const& id, std::string_view uri, tools::Request op)
			{
				if (pending_.size() >= 8) return Reply(id).error(-32000, "too many concurrent requests");
				auto call = tools::Invocation::start(path_, std::move(op), Clock::now() + 30s, audience_, refresh_);
				if (!call) return Reply(id, structured_).failure(uri, call.error().operation);
				pending_.emplace_back(id, std::string(uri), std::move(*call));
				return true;
			}
			bool resource(Identifier const& id, std::string_view uri)
			{
				if (uri == status_uri) return start(id, uri, ReadService{});
				if (uri == syntax_uri) return Reply(id).content(uri, query::syntax);
				json::Document doc;
				Object root(doc, doc.root);
				if (uri == catalog_uri) tools::catalog(root, audience_);
				else
				{
					auto* table =
						uri.starts_with(schema_prefix) ? query::dataset(uri.substr(schema_prefix.size())) : nullptr;
					if (!table || !tools::visible(*table, audience_))
						return Reply(id).error(-32002, "resource not found");
					tools::write(root, *table);
				}
				auto encoded = doc.encode();
				if (!encoded) return Reply(id).error(-32603, encoded.error().operation);
				return Reply(id).content(uri, *encoded);
			}

			bool message(std::string_view bytes)
			{
				std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
					yyjson_read(bytes.data(), bytes.size(), 0), yyjson_doc_free);
				if (!doc) return Reply({}).error(-32700, "parse error");
				auto* msg = yyjson_doc_get_root(doc.get());
				auto* raw_id = yyjson_obj_get(msg, "id");
				auto id = identifier(raw_id);
				auto method = field(msg, "method");
				auto* params = yyjson_obj_get(msg, "params");
				if (method.empty() || field(msg, "jsonrpc") != "2.0" || (raw_id && !id))
					return Reply(id).error(-32600, "invalid request");
				if (!id)
				{
					if (method == "notifications/initialized" && phase_ == Phase::negotiated) phase_ = Phase::ready;
					if (method == "notifications/cancelled")
					{
						auto cancelled = identifier(yyjson_obj_get(params, "requestId"));
						if (cancelled) pending_.remove_if([&](auto& call) { return call.id == *cancelled; });
					}
					return true;
				}
				Reply reply(id, structured_);
				if (params && !yyjson_is_obj(params)) return reply.error(-32602, "expected object parameters");
				for (auto& task : pending_)
					if (task.id == *id) return reply.error(-32600, "duplicate request ID");
				if (method == "initialize" && phase_ == Phase::fresh)
				{
					auto requested = field(params, "protocolVersion");
					if (requested.empty()) return reply.error(-32602, "missing protocolVersion");
					auto result = reply.root.object("result");
					result.text("protocolVersion",
						requested == "2025-06-18" || requested == "2025-03-26" ? requested : protocol);
					auto info = result.object("serverInfo");
					info.text("name", "retinue");
					info.text("version", RETINUE_VERSION);
					auto capabilities = result.object("capabilities");
					capabilities.object("resources");
					capabilities.object("tools");
					structured_ = requested != "2025-03-26";
					phase_ = Phase::negotiated;
				}
				else if (method == "ping") reply.root.object("result");
				else if (phase_ != Phase::ready) return reply.error(-32002, "initialize the server first");
				else if (method == "tools/list") definitions(reply.root.object("result"), audience_, refresh_);
				else if (method == "resources/list") resources(reply.root.object("result"), audience_);
				else if (method == "resources/templates/list") reply.root.object("result").array("resourceTemplates");
				else if (method == "resources/read") return resource(*id, field(params, "uri"));
				else if (method == "tools/call")
				{
					auto name = field(params, "name");
					auto* args = yyjson_obj_get(params, "arguments");
					if (name == "daemon_status" || (name == "poe2_session" && audience_ == Audience::player))
					{
						if (args && (!yyjson_is_obj(args) || yyjson_obj_size(args)))
							return reply.error(-32602, "unexpected arguments");
						if (name == "poe2_session") return start(*id, {}, WatchExile{{}, true, true});
						return start(*id, {}, ReadService{});
					}
					if (name == "update_knowledge" && refresh_ == tools::RefreshAccess::allow)
					{
						auto op = tools::refresh(field(args, "source"));
						if (!op || yyjson_obj_size(args) != 1) return reply.error(-32602, "expected one public source");
						return start(*id, {}, *op);
					}
					if (name == "forma_plan")
					{
						auto* data = yyjson_obj_get(args, "loadout");
						if (!yyjson_is_obj(data) || yyjson_obj_size(args) != 1)
							return reply.error(-32602, "expected one loadout");
						std::unique_ptr<char, decltype(&std::free)> json(yyjson_val_write(data, 0, nullptr), std::free);
						if (!json) return reply.error(-32603, "cannot decode loadout");
						auto plan = loadout_document(json.get());
						if (!plan) return reply.error(-32602, plan.error().operation);
						return start(*id, {}, std::move(*plan));
					}
					if (name != "query") return reply.error(-32602, "unknown tool");
					if (auto* key = yyjson_obj_get(args, "cursor"))
					{
						if (yyjson_obj_size(args) != 1 || !yyjson_is_str(key))
							return reply.error(-32602, "cursor must be the only argument");
						auto it = std::ranges::find(bookmarks_, text(key), &Bookmark::key);
						if (it == bookmarks_.end())
							return reply.failure({}, "unknown or expired cursor; restart the query");
						return start(*id, {}, it->query);
					}
					std::vector<std::string> selection;
					auto query = arguments(args, selection);
					if (!query) return reply.error(-32602, "invalid query arguments");
					if (selection.empty())
					{
						if (!roots_.bind(std::span(&*query, 1), audience_))
							return reply.error(-32602, "invalid source selection");
						return start(*id, {}, std::move(*query));
					}
					if (pending_.size() >= 8) return reply.error(-32000, "too many concurrent requests");
					auto search = tools::Search::start(
						path_, std::move(*query), selection, Clock::now() + 30s, audience_, roots_);
					if (!search) return reply.failure({}, search.error().operation);
					pending_.emplace_back(*id, std::string{}, std::move(*search));
					return true;
				}
				else return reply.error(-32601, "method not found");
				return reply.send();
			}

			std::optional<bool> advance(Pending& task, tools::Search& search)
			{
				if (!search.advance()) return std::nullopt;
				json::Document doc;
				tools::write(
					Object(doc, doc.root), search, [this](Object row, ReadDataset const& op) { bookmark(row, op); });
				auto encoded = doc.encode();
				Reply reply(task.id, structured_);
				if (!encoded) return reply.error(-32603, encoded.error().operation);
				return reply.content(task.uri, *encoded, search.failed());
			}

			std::optional<bool> advance(Pending& task, tools::Invocation& call)
			{
				auto result = call.advance();
				if (result && !*result) return std::nullopt;
				Reply reply(task.id, structured_);
				if (!result) return reply.failure(task.uri, result.error().operation);
				if (!**result) return reply.failure(task.uri, describe((**result).error()));
				json::Document doc;
				Object root(doc, doc.root);
				auto& value = ***result;
				if (auto* page = std::get_if<DatasetPage>(&value))
				{
					tools::write(root, *page);
					if (auto next = call.continuation(*page)) bookmark(root, *next);
				}
				else if (auto* state = std::get_if<ExileSession>(&value)) tools::write(root, *state, true);
				else if (auto* plan = std::get_if<FormaPlan>(&value)) tools::write(root, *plan);
				else if (auto* receipt = std::get_if<KnowledgeReceipt>(&value)) tools::write(root, *receipt);
				else if (auto* status = std::get_if<ServiceStatus>(&value)) tools::write(root, *status);
				else return reply.error(-32603, "unexpected service result");
				auto encoded = doc.encode();
				if (!encoded) return reply.error(-32603, encoded.error().operation);
				return reply.content(task.uri, *encoded);
			}

		public:
			Server(std::string path, Audience audience, tools::RefreshAccess access, tools::CatalogRoots roots)
				: path_(std::move(path)), audience_(audience), refresh_(access), roots_(std::move(roots))
			{
			}

			int run()
			{
				std::string input;
				session::Poll poll;
				while (true)
				{
					poll.clear();
					auto stdin_watch = poll.add(STDIN_FILENO);
					std::optional<tools::Deadline> end;
					for (auto it = pending_.begin(); it != pending_.end();)
					{
						auto finished = std::visit(
							[&](auto& call)
							{
								auto result = advance(*it, call);
								if (!result)
								{
									call.watch(poll);
									if (!end || call.deadline() < *end) end = call.deadline();
								}
								return result;
							},
							it->call);
						if (finished)
						{
							if (!*finished) return 1;
							it = pending_.erase(it);
						}
						else ++it;
					}
					if (!poll.wait(end)) return 1;
					if (!poll.readable(stdin_watch)) continue;
					char buffer[8192];
					auto count = ::read(STDIN_FILENO, buffer, sizeof buffer);
					if (count < 0 && errno == EINTR) continue;
					if (count <= 0) return count < 0 ? 1 : 0;
					input.append(buffer, count);
					std::size_t at = 0;
					for (;;)
					{
						auto next = input.find('\n', at);
						if (next == input.npos) break;
						if (next - at > 65536 || !message(std::string_view(input).substr(at, next - at))) return 1;
						at = next + 1;
					}
					input.erase(0, at);
					if (input.size() > 65536) return 1;
				}
			}
		};
	} // namespace

	export int serve(std::string path, tools::Audience audience, tools::RefreshAccess access, tools::CatalogRoots roots)
	{
		return Server(std::move(path), audience, access, std::move(roots)).run();
	}
} // namespace retinue::cli
