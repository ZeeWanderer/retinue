module;

#include <algorithm>
#include <array>
#include <blake3.h>
#include <chrono>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <time.h>
#include <utility>
#include <yyjson.h>

module retinue.wf.inventory;
import retinue.document;
import retinue.warframe.reports;
import retinue.player.archive;

namespace retinue::wf
{
	namespace
	{
		using namespace std::chrono;
		using Doc = std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>;
		using Text = std::unique_ptr<char, decltype(&std::free)>;

		std::string_view text(yyjson_val* v)
		{
			if (!yyjson_is_str(v)) return {};
			return {yyjson_get_str(v), yyjson_get_len(v)};
		}

		std::string_view sync_key(yyjson_val* value)
		{
			if (yyjson_is_obj(value)) value = yyjson_obj_get(value, "$oid");
			return text(value);
		}

		bool full(yyjson_val* object)
		{
			if (!yyjson_obj_get(object, "LastInventorySync")) return false;
			for (auto key : {"Suits", "LongGuns", "Pistols", "Melee", "SpaceSuits", "MiscItems", "XPInfo", "Recipes"})
				if (yyjson_is_arr(yyjson_obj_get(object, key))) return true;
			return false;
		}

		// Responses can wrap the inventory in objects, arrays or another encoded
		// document. Keep only the document owning the chosen subtree.
		struct Envelope
		{
			Doc owner{nullptr, yyjson_doc_free};
			std::size_t remaining = 3 * warframe::responses::max_body;

			yyjson_val* parse(std::string_view bytes, unsigned depth = 0)
			{
				if (depth > 16 || bytes.size() > remaining) return nullptr;
				remaining -= bytes.size();
				Doc doc(yyjson_read(bytes.data(), bytes.size(), YYJSON_READ_BIGNUM_AS_RAW), yyjson_doc_free);
				if (!doc) return nullptr;
				auto* found = find(yyjson_doc_get_root(doc.get()), depth);
				if (found && !owner) owner = std::move(doc);
				return found;
			}

			yyjson_val* find(yyjson_val* node, unsigned depth)
			{
				if (depth > 16) return nullptr;
				if (yyjson_is_obj(node))
				{
					if (full(node)) return node;
					auto* preferred = yyjson_obj_get(node, "InventoryJSON");
					if (preferred)
						if (auto* result = find(preferred, depth + 1)) return result;
					auto it = yyjson_obj_iter_with(node);
					while (auto* key = yyjson_obj_iter_next(&it))
					{
						auto* child = yyjson_obj_iter_get_val(key);
						if (child != preferred)
							if (auto* result = find(child, depth + 1)) return result;
					}
				}
				else if (yyjson_is_arr(node))
				{
					auto it = yyjson_arr_iter_with(node);
					while (auto* child = yyjson_arr_iter_next(&it))
						if (auto* result = find(child, depth + 1)) return result;
				}
				else if (auto encoded = text(node); encoded.contains("LastInventorySync"))
				{
					return parse(encoded, depth + 1);
				}
				return nullptr;
			}
		};

		void profile(json::Object out, yyjson_val* raw, std::string_view name)
		{
			if (!name.empty()) out.text("player_name", name);
			else yyjson_mut_obj_add_null(out.doc(), out.node, "player_name");
			auto copy = [&](char const* from, char const* to, bool string = false)
			{
				auto* value = yyjson_obj_get(raw, from);
				if (string ? yyjson_is_str(value) : yyjson_is_int(value))
					yyjson_mut_obj_add_val(out.doc(), out.node, to, yyjson_val_mut_copy(out.doc(), value));
				else yyjson_mut_obj_add_null(out.doc(), out.node, to);
			};
			copy("PlayerLevel", "player_level");
			copy("RegularCredits", "regular_credits");
			copy("PremiumCredits", "premium_credits");
			copy("PremiumCreditsFree", "premium_credits_free");
			copy("FusionPoints", "fusion_points");
			copy("TradesRemaining", "trades_remaining");
			copy("DailyFocus", "daily_focus");
			copy("FocusCapacity", "focus_capacity");
			copy("LastRegionPlayed", "last_region_played", true);
		}

		auto digest(std::string_view bytes)
		{
			std::array<unsigned char, BLAKE3_OUT_LEN> result;
			blake3_hasher hash;
			blake3_hasher_init(&hash);
			blake3_hasher_update(&hash, bytes.data(), bytes.size());
			blake3_hasher_finalize(&hash, result.data(), result.size());
			return result;
		}

		struct Epoch
		{
			session::ProcessId process;
			std::string_view boot;
			std::uint64_t stream, generation, sequence;

			void write(json::Object out, system_clock::time_point wall, Clock::time_point start, Clock::time_point end,
				std::uint64_t baseline) const
			{
				out.number("process_pid", process.pid);
				out.number("collected_at", duration_cast<milliseconds>(wall.time_since_epoch()).count());
				auto stamp = out.object("observation");
				stamp.text("boot_id", boot);
				stamp.number("game_started", process.started);
				stamp.number("stream", stream);
				stamp.number("generation", generation);
				stamp.number("sequence", sequence);
				stamp.number("baseline", baseline);
				stamp.number("started_ns", duration_cast<nanoseconds>(start.time_since_epoch()).count());
				stamp.number("finished_ns", duration_cast<nanoseconds>(end.time_since_epoch()).count());
			}

			Result<std::shared_ptr<Publication const>> publish(std::string encoded) const
			{
				if (encoded.size() > warframe::responses::max_body)
					return fail(Errc::invalid, "oversized inventory handoff");
				if (session::identify(process.pid) != process)
					return fail(Errc::cancelled, "inventory game session ended");
				auto clean = player::archive::sanitize(encoded);
				auto packed = player::archive::pack(clean);
				if (packed.empty()) return fail(Errc::decode, "invalid inventory observation");
				return std::make_shared<Publication const>(std::move(clean), sequence, std::move(packed));
			}
		};

		using Inventory = warframe::player::Inventory;

		std::shared_ptr<Inventory const> stock_from(yyjson_val* raw)
		{
			auto rows = [](yyjson_val* array, Inventory::Stacks& values)
			{
				if (!yyjson_is_arr(array) || yyjson_arr_size(array) > 32768) return false;
				auto it = yyjson_arr_iter_with(array);
				while (auto* row = yyjson_arr_iter_next(&it))
				{
					auto item = text(yyjson_obj_get(row, "ItemType"));
					auto* count = yyjson_obj_get(row, "ItemCount");
					if (item.empty() || item.size() > 1024 || item.contains('\0') || !yyjson_is_uint(count) ||
						yyjson_get_uint(count) > INT32_MAX)
						return false;
					auto quantity = unsigned(yyjson_get_uint(count));
					if (quantity && !values.emplace(item, quantity).second) return false;
				}
				return true;
			};
			auto stock = std::make_shared<Inventory>();
			if (!rows(yyjson_obj_get(raw, "MiscItems"), stock->items) ||
				!rows(yyjson_obj_get(raw, "Recipes"), stock->recipes))
				return {};
			return stock;
		}

		struct Saved
		{
			session::ProcessId process;
			std::uint64_t stream, generation, sequence, baseline;
			Clock::time_point captured;
			std::string boot, sync, body;
			std::array<unsigned char, BLAKE3_OUT_LEN> fingerprint;
			std::shared_ptr<Inventory const> stock;
			std::shared_ptr<Account const> account;
		};

		Result<std::optional<Saved>> decode(std::string_view state)
		{
			if (state.empty() || state == "{}") return std::nullopt;
			Doc checkpoint(yyjson_read(state.data(), state.size(), 0), yyjson_doc_free);
			auto* root = yyjson_doc_get_root(checkpoint.get());
			auto sequence = yyjson_get_uint(yyjson_obj_get(root, "sequence"));
			auto body = text(yyjson_obj_get(root, "http"));
			if (!sequence || sequence == UINT64_MAX || body.empty() || body.size() > warframe::responses::max_body)
				return fail(Errc::invalid, "invalid inventory handoff");
			Doc doc(yyjson_read(body.data(), body.size(), YYJSON_READ_BIGNUM_AS_RAW), yyjson_doc_free);
			auto* data = yyjson_doc_get_root(doc.get());
			auto* raw = yyjson_obj_get(data, "raw");
			auto sync = sync_key(yyjson_obj_get(data, "sync"));
			auto pid = yyjson_get_uint(yyjson_obj_get(data, "process_pid"));
			if (yyjson_get_uint(yyjson_obj_get(data, "schema")) != 2 ||
				text(yyjson_obj_get(data, "collector")) != "native_http_buffer" || !pid || pid > INT_MAX ||
				!full(raw) || sync.empty() || sync != sync_key(yyjson_obj_get(raw, "LastInventorySync")))
				return fail(Errc::invalid, "invalid inventory baseline");
			auto* stamp = yyjson_obj_get(data, "observation");
			auto number = [&](char const* name)
			{
				return yyjson_get_uint(yyjson_obj_get(stamp, name));
			};
			auto boot = text(yyjson_obj_get(stamp, "boot_id"));
			auto finished = number("finished_ns");
			auto baseline = number("baseline");
			if (boot.size() != 36 || !number("stream") || !number("generation") || !baseline ||
				baseline != number("sequence") || baseline > sequence ||
				!yyjson_is_uint(yyjson_obj_get(stamp, "game_started")) || !finished || finished > INT64_MAX ||
				finished != number("started_ns"))
				return fail(Errc::invalid, "invalid inventory observation stamp");
			std::size_t size{};
			Text bytes(yyjson_val_write(raw, 0, &size), std::free);
			if (!bytes) return fail(Errc::decode, "invalid saved inventory");
			auto player = text(yyjson_obj_get(root, "player_name"));
			if (player.empty()) player = text(yyjson_ptr_get(data, "/profile/player_name"));
			return Saved{{pid_t(pid), number("game_started")}, number("stream"), number("generation"), sequence,
				baseline, Clock::time_point{nanoseconds{finished}}, std::string(boot), std::string(sync),
				std::string(body), digest({bytes.get(), size}), stock_from(raw), extract_account(raw, player)};
		}
	} // namespace

	Result<std::string> InventoryPair::checkpoint() const
	{
		if (!baseline) return "{}";
		json::Document saved;
		json::Object root{saved, saved.root};
		root.number("sequence", revision());
		if (!late_name.empty()) root.text("player_name", late_name);
		else if (account && !account->profile.name.empty()) root.text("player_name", account->profile.name);
		root.text("http", baseline->body);
		return saved.encode();
	}

	bool InventoryStream::compatible(std::string_view state)
	{
		return !state.empty() && bool(decode(state));
	}

	Result<InventoryStream> InventoryStream::start(
		session::ProcessId process, std::uint64_t generation, std::string_view checkpoint)
	{
		if (!generation || session::identify(process.pid) != process)
			return fail(Errc::invalid, "invalid inventory game session");
		InventoryStream out;
		std::ifstream id("/proc/sys/kernel/random/boot_id");
		timespec now{};
		if (!(id >> out.boot_) || out.boot_.size() != 36 || ::clock_gettime(CLOCK_BOOTTIME, &now))
			return fail(Errc::io, "identify inventory stream");
		out.stream_ = std::uint64_t(now.tv_sec) * 1'000'000'000 + now.tv_nsec;
		out.generation_ = generation;
		out.process_ = process;
		auto saved = decode(checkpoint);
		if (!saved) return std::unexpected(saved.error());
		if (*saved && (**saved).process == process && (**saved).boot == out.boot_)
		{
			auto& previous = **saved;
			if (previous.captured > Clock::now() || previous.stream > out.stream_)
				return fail(Errc::invalid, "future inventory checkpoint");
			out.stream_ = previous.stream;
			out.generation_ = previous.generation;
			out.sequence_ = previous.sequence;
			out.baseline_time_ = previous.captured;
			out.fingerprint_ = previous.fingerprint;
			out.sync_ = std::move(previous.sync);
			Epoch stamp{process, out.boot_, out.stream_, out.generation_, previous.baseline};
			auto baseline = stamp.publish(std::move(previous.body));
			if (!baseline) return std::unexpected(baseline.error());
			out.latest_.baseline = std::move(*baseline);
			out.latest_.stock = std::move(previous.stock);
			out.latest_.account = std::move(previous.account);
		}
		return out;
	}

	Result<Change> InventoryStream::accept(warframe::responses::Sample const& sample, std::string_view name)
	{
		if (sample.process != process_) return fail(Errc::cancelled, "retired inventory sample");
		if (!sample.payload.inventory || (latest_.baseline && sample.captured < baseline_time_))
			return Change::unrelated;
		if (!sample.payload.bytes || sample.payload.bytes->size() >= warframe::responses::max_body)
			return fail(Errc::invalid, "invalid inventory payload size");

		Envelope envelope;
		auto* raw = envelope.parse(*sample.payload.bytes);
		if (!raw) return fail(Errc::decode, "no complete inventory in response");
		auto* sync = yyjson_obj_get(raw, "LastInventorySync");
		auto key = sync_key(sync);
		if (key.empty()) return fail(Errc::decode, "invalid inventory sync");
		std::size_t size{};
		Text bytes(yyjson_val_write(raw, 0, &size), std::free);
		if (!bytes) return fail(Errc::decode, "encode inventory");
		auto fingerprint = digest({bytes.get(), size});
		if (latest_.baseline && fingerprint == fingerprint_)
			return identify(name) ? Change::published : Change::repeated;

		json::Document doc;
		json::Object out{doc, doc.root};
		out.number("schema", 2);
		out.text("collector", "native_http_buffer");
		if (!doc.put("sync", yyjson_val_mut_copy(doc.doc, sync)) ||
			!doc.put("raw", yyjson_mut_rawn(doc.doc, bytes.get(), size)))
			return fail(Errc::allocation, "attach inventory snapshot");
		profile(out.object("profile"), raw, name);
		Epoch stamp{process_, boot_, stream_, generation_, sequence_ + 1};
		stamp.write(out, sample.timestamp, sample.captured, sample.captured, stamp.sequence);
		auto encoded = doc.encode();
		if (!encoded) return std::unexpected(encoded.error());
		auto publication = stamp.publish(std::move(*encoded));
		if (!publication) return std::unexpected(publication.error());
		latest_ = {std::move(*publication), {}, stock_from(raw), extract_account(raw, name)};
		sequence_ = stamp.sequence;
		baseline_time_ = sample.captured;
		fingerprint_ = fingerprint;
		sync_ = key;
		return Change::published;
	}

	// Login can reach the log after the initial HTTP response. Publish just
	// the new profile on the same equipment baseline, without a fake native read.
	bool InventoryStream::identify(std::string_view name)
	{
		if (!latest_.account || !latest_.account->profile.name.empty() || !latest_.late_name.empty() || name.empty() ||
			name.size() > 256 || name.contains('\0'))
			return false;
		latest_.late_name = name;
		latest_.identity_revision = ++sequence_;
		return true;
	}

	Result<Change> InventoryStream::accept(NativeRead read)
	{
		if (read.process != process_) return fail(Errc::cancelled, "retired native inventory sample");
		if (read.finished < read.started) return fail(Errc::invalid, "inverted inventory interval");
		if (!latest_.baseline || read.started < baseline_time_ || read.fields.sync != sync_ ||
			(latest_.native && read.finished < native_time_))
			return Change::unrelated;
		if (latest_.native && read.fields == *latest_.stock)
		{
			native_time_ = read.finished;
			return Change::repeated;
		}

		if (session::identify(process_.pid) != process_) return fail(Errc::cancelled, "inventory game session ended");
		json::Document doc;
		json::Object out{doc, doc.root};
		out.number("schema", 1);
		out.text("collector", "native_inventory");
		Epoch stamp{process_, boot_, stream_, generation_, sequence_ + 1};
		stamp.write(out, read.timestamp, read.started, read.finished, latest_.baseline->sequence);
		warframe::reports::inventory_report(out, read.fields, false);
		auto encoded = doc.encode();
		if (!encoded) return std::unexpected(encoded.error());
		auto packed = player::archive::pack(player::archive::sanitize(*encoded));
		if (packed.empty()) return fail(Errc::decode, "invalid native inventory fields");
		latest_.native_source = std::make_shared<std::string const>(std::move(packed));
		latest_.native = ++sequence_;
		native_time_ = read.finished;
		latest_.stock = std::make_shared<Inventory const>(std::move(read.fields));
		return Change::published;
	}
} // namespace retinue::wf
