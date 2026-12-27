module;
#include <array>
#include <blake3.h>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>
#include <utility>

module retinue.launch;
import retinue.files;
import retinue.settings;

namespace retinue::session
{
	namespace
	{
		namespace fs = std::filesystem;
		constexpr auto profile_limit = 16u << 20;
		constexpr auto receipt_limit = 128u << 10;
		constexpr std::string_view inserted = "\n\t\t\t\t\t\t\"LaunchOptions\"\t\t";

		bool digits(std::string_view s)
		{
			return !s.empty() && s.find_first_not_of("0123456789") == s.npos;
		}

		std::string quote_vdf(std::string_view value)
		{
			std::string result = "\"";
			for (char c : value)
			{
				switch (c)
				{
				case '\n': result += "\\n"; break;
				case '\t': result += "\\t"; break;
				case '\r': result += "\\r"; break;
				case '"':
				case '\\': result += '\\'; [[fallthrough]];
				default: result += c;
				}
			}
			return result + '"';
		}

		std::string fingerprint(std::optional<std::string> const& value)
		{
			if (!value) return "-";
			blake3_hasher hasher;
			blake3_hasher_init(&hasher);
			blake3_hasher_update(&hasher, value->data(), value->size());
			std::array<std::uint8_t, BLAKE3_OUT_LEN> bytes;
			blake3_hasher_finalize(&hasher, bytes.data(), bytes.size());
			std::string out;
			for (auto b : bytes) out += std::format("{:02x}", b);
			return out;
		}

		// The legacy file is exactly an uncompressed three-key ETF map. Never invoke
		// Erlang or decode executable terms; the config is matched against discovery.
		struct Receipt
		{
			fs::path config;
			std::string before, after;
			std::size_t offset{}, length{};
			std::optional<std::string> legacy;

			std::string encode() const
			{
				return std::format("1\n{}\n{}\n{}\n{}\n{}", before, after, offset, length, config.native());
			}

			static std::optional<Receipt> decode(std::string_view data)
			{
				if (data.contains('\0')) return {};
				auto field = [&]()
				{
					auto pos = data.find('\n');
					if (pos == data.npos) return std::string_view{};
					auto text = data.substr(0, pos);
					data.remove_prefix(pos + 1);
					return text;
				};
				auto number = [&](std::size_t& n)
				{
					auto text = field();
					if (!digits(text)) return false;
					return std::from_chars(text.data(), text.data() + text.size(), n).ec == std::errc{};
				};
				Receipt r;
				if (field() != "1") return {};
				r.before = field();
				r.after = field();
				if (!number(r.offset) || !number(r.length) || !r.length || !data.starts_with('/') ||
					(r.before != "-" && r.before.size() != 64) || r.after.size() != 64)
					return {};
				r.config = data;
				return r;
			}

			static std::optional<Receipt> prior(std::string_view bytes)
			{
				bool good = true;
				auto take = [&](std::size_t n)
				{
					if (n > bytes.size())
					{
						good = false;
						return std::string_view{};
					}
					auto result = bytes.substr(0, n);
					bytes.remove_prefix(n);
					return result;
				};
				auto word = [&](unsigned n)
				{
					unsigned result{};
					for (unsigned char c : take(n)) result = result * 256 + c;
					return result;
				};
				if (word(1) != 131 || word(1) != 116 || word(4) != 3) return {};
				std::map<std::string_view, std::string> values;
				for (int i = 0; i < 3; ++i)
				{
					auto tag = word(1);
					if (tag != 100 && tag != 118 && tag != 115 && tag != 119) return {};
					auto key = take(word(tag == 100 || tag == 118 ? 2 : 1));
					auto type = word(1);
					if (type != 109 && type != 107) return {};
					auto value = take(word(type == 109 ? 4 : 2));
					if (!good || value.contains('\0') || !values.emplace(key, value).second) return {};
				}
				if (!bytes.empty() || !values.contains("original") || !values.contains("installed") ||
					!values["config"].starts_with('/'))
					return {};
				return Receipt{values["config"], fingerprint(values["original"]), fingerprint(values["installed"]), 0,
					0, values["original"]};
			}
		};

		struct Profile
		{
			fs::path file;
			SettingsFile settings;
			LaunchField field;
		};

		Result<Profile> select_profile(SteamSetup const& request, std::optional<Receipt> const& receipt)
		{
			auto* home = std::getenv("HOME");
			if (!home || *home != '/') return fail(Errc::io, "no Steam home directory");
			if (!request.account.empty() && !digits(request.account))
				return fail(Errc::invalid, "expected numeric Steam profile");
			std::optional<Profile> choice;
			for (auto base :
				{".steam/steam", ".local/share/Steam", ".var/app/com.valvesoftware.Steam/.local/share/Steam"})
			{
				std::error_code ec;
				fs::directory_iterator it(fs::path(home) / base / "userdata", ec);
				if (ec == std::errc::no_such_file_or_directory) continue;
				for (; !ec && it != fs::directory_iterator{}; it.increment(ec))
				{
					auto account = it->path().filename().string();
					if (!digits(account) || (!request.account.empty() && account != request.account)) continue;
					auto path = it->path() / "config/localconfig.vdf";
					if (receipt && !fs::equivalent(receipt->config, path, ec))
					{
						ec.clear();
						continue;
					}
					auto file = SettingsFile::open(path, profile_limit);
					if (!file) return std::unexpected(file.error());
					if (!file->contents()) continue;
					if (choice && fs::equivalent(choice->file, path, ec)) continue;
					auto field = launch_field(*file->contents(), request.app);
					if (!field) return std::unexpected(field.error());
					if (!*field) continue;
					if (choice) return fail(Errc::invalid, "multiple matching Steam profiles; specify --account ID");
					choice.emplace(path, std::move(*file), std::move(**field));
				}
				if (ec) return fail(Errc::io, "read Steam profiles", ec.value());
			}
			if (!choice) return fail(Errc::invalid, "no matching Steam profile for this game");
			return std::move(*choice);
		}

		Result<std::string> wrap(SteamSetup const& request, Profile const& p, Receipt& r)
		{
			if (!request.companion.starts_with('/') || request.companion.contains("%command%") ||
				::access(request.companion.c_str(), X_OK))
				return fail(Errc::invalid, "companion executable is unavailable");
			auto value = p.field.command.value_or("");
			if (value.contains("wfcompanion") || value.contains("poe2companion"))
				return fail(Errc::invalid, "companion appears to be configured already");
			std::string prefix = "'";
			for (char c : request.companion)
				if (c == '\'') prefix += "'\\''";
				else prefix += c;
			prefix += "' launch -- ";
			auto pos = value.find("%command%");
			if (pos == value.npos)
			{
				pos = 0;
				prefix += value.empty() ? "%command%" : "%command% ";
			}
			else if (value.find("%command%", pos + 1) != value.npos ||
					 (pos && value[pos - 1] != ' ' && value[pos - 1] != '\t'))
				return fail(Errc::invalid, "ambiguous Steam command placeholder");
			value.insert(pos, prefix);
			r = {p.file, fingerprint(p.field.command), fingerprint(value), pos, prefix.size(), {}};
			return value;
		}
	} // namespace

	bool steam_running()
	{
		std::error_code ec;
		fs::directory_iterator it("/proc", ec);
		for (; !ec && it != fs::directory_iterator{}; it.increment(ec))
		{
			if (!digits(it->path().filename().string())) continue;
			auto name = files::read(it->path() / "comm", 128);
			if (name && (*name == "steam\n" || *name == "steamwebhelper\n")) return true;
		}
		return bool(ec);
	}

	Result<SetupReport> configure_steam(SteamSetup const& request, bool (*busy)())
	{
		auto state = SettingsFile::open(request.receipt, receipt_limit);
		if (!state) return std::unexpected(state.error());
		std::optional<Receipt> prior;
		if (state->contents())
		{
			if (!request.restore) return fail(Errc::invalid, "a launch receipt exists; restore it first");
			auto& bytes = *state->contents();
			prior = bytes.starts_with('\x83') ? Receipt::prior(bytes) : Receipt::decode(bytes);
			if (!prior) return fail(Errc::decode, "invalid Steam launch receipt");
		}
		else if (request.restore) return fail(Errc::invalid, "no saved Steam launch setup");

		auto p = select_profile(request, prior);
		if (!p) return std::unexpected(p.error());
		auto& slot = p->field;
		auto bytes = *p->settings.contents();
		SetupReport report{p->file.native(), true};
		if (prior)
		{
			auto current = fingerprint(slot.command);
			// Recover cleanly from interruption between receipt and profile writes.
			if (current == prior->before) report.changed = false;
			else
			{
				if (current != prior->after || !slot.command)
					return fail(Errc::invalid, "Steam launch options changed; refusing to overwrite them");
				auto value = *slot.command;
				if (prior->legacy) value = *prior->legacy;
				else
				{
					if (prior->offset > value.size() || prior->length > value.size() - prior->offset)
						return fail(Errc::invalid, "invalid saved Steam insertion");
					value.erase(prior->offset, prior->length);
				}
				if (prior->before == "-" && value.empty())
				{
					auto start = slot.key;
					auto lead = inserted.substr(0, inserted.find('"'));
					if (std::string_view(bytes).substr(0, start).ends_with(lead)) start -= lead.size();
					bytes.erase(start, slot.end - start);
				}
				else
				{
					if (fingerprint(value) != prior->before) return fail(Errc::invalid, "invalid Steam restore value");
					bytes.replace(slot.value, slot.end - slot.value, quote_vdf(value));
				}
			}
		}
		else
		{
			Receipt receipt;
			auto value = wrap(request, *p, receipt);
			if (!value) return std::unexpected(value.error());
			auto replacement = quote_vdf(*value);
			if (!slot.command) replacement.insert(0, inserted);
			bytes.replace(slot.value, slot.end - slot.value, replacement);
			prior.emplace(std::move(receipt));
		}
		if (request.preview) return report;
		if (busy()) return fail(Errc::invalid, "close Steam before changing launch options");
		if (!request.restore)
			if (auto saved = state->replace(prior->encode()); !saved) return std::unexpected(saved.error());
		if (report.changed)
			if (auto result = p->settings.replace(std::move(bytes), true); !result)
				return std::unexpected(result.error());
		if (request.restore)
			if (auto retired = state->erase(); !retired) return std::unexpected(retired.error());
		return report;
	}
} // namespace retinue::session
