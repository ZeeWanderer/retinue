module;
#include <cmath>
#include <cstdint>
#include <expected>
#include <optional>
#include <set>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include <service.pb.h>
#include <yyjson.h>

module retinue.operations;
import :codec_p;
import retinue.datasets;

namespace retinue::service
{
	namespace
	{
		bool identifier(std::string const& value)
		{
			return !value.empty() && value.size() <= 256 &&
			       value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.$-") ==
			           value.npos;
		}
	} // namespace

	void write(wire::Request& out, ReadDataset const& query)
	{
		wire::ReadDataset* msg;
		if (query.snapshot)
		{
			auto* file = out.mutable_snapshot_dataset();
			file->set_path(query.snapshot->path);
			file->set_ttl_seconds(query.snapshot->ttl_seconds);
			msg = file->mutable_query();
		}
		else if (query.local)
		{
			auto* local = out.mutable_local_dataset();
			local->set_directory(query.local->directory);
			for (auto& file : query.local->files) local->add_export_files(file);
			local->set_include_excluded(query.local->include_excluded);
			msg = local->mutable_query();
		}
		else msg = out.mutable_read_dataset();
		msg->set_dataset(query.dataset);
		msg->set_view(query.view);
		msg->set_language(query.language);
		msg->set_filter(query.filter);
		msg->set_as_of_ms(query.as_of_ms);
		for (auto& field : query.fields) msg->add_fields(field);
		msg->set_order(query.order);
		msg->set_descending(query.descending);
		msg->set_offset(query.offset);
		msg->set_limit(query.limit);
		if (query.expected) write_cursor(msg->mutable_expected(), *query.expected);
	}

	std::expected<Request, Response> datasets_request(wire::Request& in)
	{
		auto reject = [&]
		{
			return std::unexpected(Response{in.id(), std::unexpected(Fault::invalid)});
		};
		auto& local = in.local_dataset();
		auto& file = in.snapshot_dataset();
		auto& msg = in.has_snapshot_dataset() ? file.query() :
		            in.has_local_dataset()    ? local.query() :
		                                        in.read_dataset();
		if (!msg.view().empty() && (msg.dataset() != "player" || (msg.view() != "auto" && msg.view() != "typed" &&
																	 msg.view() != "raw" && msg.view() != "both")))
			return reject();
		if (!identifier(msg.dataset()) || !bounded(msg.filter(), 2048) || msg.fields_size() > 32 ||
			!bounded(msg.order(), 263) || (msg.order().empty() && msg.descending()) || msg.offset() > 500000 ||
			msg.limit() > 500 || (msg.offset() && !msg.has_expected()))
			return reject();
		if (msg.as_of_ms() && !msg.offset())
		{
			auto* table = query::dataset(msg.dataset());
			if (!table || table->source != query::Source::world || msg.as_of_ms() > 253402300799999ULL) return reject();
		}
		ReadDataset op{msg.dataset(), msg.filter(), {}, msg.order(), msg.descending(), msg.offset(),
			msg.has_limit() ? msg.limit() : 100, {}, msg.as_of_ms()};
		if (msg.has_expected())
		{
			op.expected = cursor(msg.expected());
			if (!op.expected->epoch || !op.expected->revision) return reject();
		}
		op.view = msg.view();
		op.language = msg.language();
		if (!op.valid_language()) return reject();
		if (in.has_snapshot_dataset())
		{
			auto* schema = query::dataset(op.dataset);
			if (!schema || !schema->supports_snapshot() || !bounded(file.path(), 4095) ||
				!file.path().starts_with('/') || (file.ttl_seconds() && file.ttl_seconds() < 60))
				return reject();
			op.snapshot = WorldFile{file.path(), file.ttl_seconds()};
		}
		if (in.has_local_dataset())
		{
			if (op.dataset != "items" && op.dataset != "codex" && op.dataset != "mods" && op.dataset != "enemies" &&
				op.dataset != "drops")
				return reject();
			// With no directory, only managed file selection or Codex visibility
			// is permitted. An explicit directory still has to be absolute.
			bool managed = local.directory().empty();
			if ((managed && !local.include_excluded() && !local.export_files_size()) ||
				(!managed && (!bounded(local.directory(), 4095) || !local.directory().starts_with('/'))) ||
				(local.include_excluded() && op.dataset != "codex") || local.export_files_size() > 16 ||
				(local.export_files_size() && op.dataset != "items"))
				return reject();
			auto& bound = op.local.emplace();
			bound.directory = local.directory();
			bound.include_excluded = local.include_excluded();
			for (auto& file : local.export_files())
			{
				if (!identifier(file)) return reject();
				bound.files.push_back(file);
			}
		}
		std::set<std::string> seen;
		for (auto& name : msg.fields())
		{
			if ((!identifier(name) && !query::document_path(name)) || !seen.insert(name).second) return reject();
			op.fields.push_back(name);
		}
		return Request{in.id(), std::move(op)};
	}

	void write(wire::Response& out, DatasetPage const& page)
	{
		auto* msg = out.mutable_dataset_page();
		write_cursor(msg->mutable_cursor(), page.cursor);
		for (auto& field : page.fields) msg->add_fields(field);
		msg->set_total(page.total);
		msg->set_as_of_ms(page.as_of_ms);
		msg->set_stale_observed_ms(page.stale_observed_ms);
		msg->set_world_revision(page.world_revision);
		for (auto& record : page.rows)
		{
			auto* row = msg->add_rows();
			for (auto& value : record)
			{
				auto* dst = row->add_values();
				std::visit(
					[&]<class T>(T const& v)
					{
						if constexpr (std::is_same_v<T, std::string>) dst->set_text(v);
						else if constexpr (std::is_same_v<T, DatasetPage::Json>) dst->set_json(v.bytes);
						else if constexpr (std::is_same_v<T, std::uint64_t>) dst->set_count(v);
						else if constexpr (std::is_same_v<T, std::int64_t>) dst->set_integer(v);
						else if constexpr (std::is_same_v<T, double>) dst->set_number(v);
						else if constexpr (std::is_same_v<T, bool>) dst->set_flag(v);
						else static_assert(std::is_same_v<T, std::monostate>);
					},
					value);
			}
		}
	}

	Result<Response> datasets_response(wire::Response& in)
	{
		auto& src = *in.mutable_dataset_page();
		auto invalid = []
		{
			return fail(Errc::decode, "invalid dataset page");
		};
		if (!src.cursor().epoch() || !src.cursor().revision() || !src.fields_size() || src.fields_size() > 32 ||
			src.rows_size() > 500 || unsigned(src.rows_size()) > src.total())
			return invalid();
		DatasetPage page{
			cursor(src.cursor()), {}, {}, src.total(), src.as_of_ms(), src.stale_observed_ms(), src.world_revision()};
		std::set<std::string> names;
		for (auto& name : src.fields())
		{
			if ((!identifier(name) && !query::document_path(name)) || !names.insert(name).second) return invalid();
			page.fields.push_back(name);
		}
		for (auto& row : *src.mutable_rows())
		{
			if (row.values_size() != src.fields_size()) return invalid();
			auto& values = page.rows.emplace_back();
			values.reserve(row.values_size());
			for (auto& entry : *row.mutable_values())
			{
				using Value = wire::DatasetPage::Value;
				switch (entry.value_case())
				{
				case Value::kText: values.emplace_back(entry.text()); break;
				case Value::kJson:
				{
					auto& bytes = *entry.mutable_json();
					auto* doc = yyjson_read(bytes.data(), bytes.size(), YYJSON_READ_BIGNUM_AS_RAW);
					if (!doc) return invalid();
					yyjson_doc_free(doc);
					values.emplace_back(DatasetPage::Json{std::move(bytes)});
					break;
				}
				case Value::kFlag: values.emplace_back(entry.flag()); break;
				case Value::kCount: values.emplace_back(entry.count()); break;
				case Value::kInteger: values.emplace_back(entry.integer()); break;
				case Value::kNumber:
					if (!std::isfinite(entry.number())) return invalid();
					values.emplace_back(entry.number());
					break;
				case Value::VALUE_NOT_SET: values.emplace_back(); break;
				}
			}
		}
		return Response{in.id(), std::move(page)};
	}
} // namespace retinue::service
