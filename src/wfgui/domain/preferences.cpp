module;
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <string_view>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <yyjson.h>

module retinue.wfgui.domain.preferences;
import retinue.document;
import retinue.settings;

namespace retinue::wfgui
{
	namespace
	{
		using namespace std::chrono_literals;
		namespace fs = std::filesystem;
		constexpr std::size_t limit = 1u << 20;

		struct Values
		{
			unsigned scale{100};
			std::set<std::string, std::less<>> favorites;
		};

		struct Edits
		{
			std::optional<unsigned> scale;
			std::map<std::string, bool> favorites;
			bool empty() const
			{
				return !scale && favorites.empty();
			}
			void restore(Edits older)
			{
				if (!scale) scale = older.scale;
				favorites.merge(older.favorites);
			}
		};

		Result<Values> decode(session::SettingsFile const& file, json::Document* copy = nullptr)
		{
			Values values;
			auto& bytes = file.contents();
			if (!bytes) return values;
			std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
				yyjson_read(bytes->data(), bytes->size(), 0), yyjson_doc_free);
			auto* root = yyjson_doc_get_root(doc.get());
			if (!yyjson_is_obj(root)) return fail(Errc::decode, "invalid desktop preferences");
			if (auto* scale = yyjson_obj_get(root, "ui_scale"))
			{
				if (!yyjson_is_uint(scale) || yyjson_get_uint(scale) < 75 || yyjson_get_uint(scale) > 200)
					return fail(Errc::decode, "invalid desktop scale");
				values.scale = unsigned(yyjson_get_uint(scale));
			}
			if (auto* favorites = yyjson_obj_get(root, "favorites"))
			{
				if (!yyjson_is_arr(favorites)) return fail(Errc::decode, "invalid favorites");
				std::size_t index, size;
				yyjson_val* value;
				yyjson_arr_foreach(favorites, index, size, value)
				{
					if (!yyjson_is_str(value)) return fail(Errc::decode, "invalid favorite identity");
					values.favorites.emplace(yyjson_get_str(value), yyjson_get_len(value));
				}
			}
			if (copy)
			{
				copy->root = yyjson_val_mut_copy(copy->doc, root);
				if (!copy->root) return fail(Errc::allocation, "copy desktop preferences");
			}
			return values;
		}

		Result<bool> merge(fs::path const& file, Edits const& edits)
		{
			std::error_code error;
			auto folder = file.parent_path();
			if (fs::create_directories(folder, error) && ::chmod(folder.c_str(), 0700))
				return fail(Errc::io, "protect desktop preferences", errno);
			if (error) return fail(Errc::io, "create desktop preferences directory", error.value());
			auto lock = file;
			lock.replace_extension("lock");
			session::Fd guard(::open(lock.c_str(), O_CREAT | O_CLOEXEC | O_WRONLY | O_NOFOLLOW | O_NONBLOCK, 0600));
			struct stat st{};
			if (guard.get() < 0 || ::fstat(guard.get(), &st) || !S_ISREG(st.st_mode) || st.st_uid != ::geteuid())
				return fail(Errc::io, "open desktop preferences lock");
			if (::flock(guard.get(), LOCK_EX | LOCK_NB)) return fail(Errc::io, "lock desktop preferences", errno);

			// Read under gui.lock: a different window may have edited other keys.
			auto document = session::SettingsFile::open(file, limit);
			if (!document) return std::unexpected(document.error());
			json::Document output;
			auto values = decode(*document, &output);
			if (!values) return std::unexpected(values.error());
			bool scale = edits.scale && values->scale != *edits.scale;
			bool favorites = false;
			for (auto& [id, on] : edits.favorites)
			{
				if (on) favorites |= values->favorites.insert(id).second;
				else favorites |= values->favorites.erase(id) != 0;
			}
			if (!scale && !favorites) return true;
			if (scale)
			{
				yyjson_mut_obj_remove_key(output.root, "ui_scale");
				if (!output.number("ui_scale", *edits.scale)) return fail(Errc::allocation, "store scale");
			}
			if (favorites)
			{
				yyjson_mut_obj_remove_key(output.root, "favorites");
				auto* array = yyjson_mut_obj_add_arr(output.doc, output.root, "favorites");
				if (!array) return fail(Errc::allocation, "store favorites");
				for (auto& id : values->favorites)
					if (!yyjson_mut_arr_add_strn(output.doc, array, id.data(), id.size()))
						return fail(Errc::allocation, "store favorite identity");
			}
			auto bytes = output.encode();
			if (!bytes) return std::unexpected(bytes.error());
			if (auto saved = document->replace(std::move(*bytes)); !saved) return std::unexpected(saved.error());
			return true;
		}
	} // namespace

	struct Preferences::State
	{
		std::optional<fs::path> file;
		Values values;
		Edits pending, writing;
		session::Operation<bool> job;
		std::optional<Error> error;
		Time due{Time::max()}, contention{};

		void changed(Time now)
		{
			due = std::min(due, now + 250ms);
		}
		void failed(Error issue, Time now)
		{
			bool newer = !pending.empty();
			pending.restore(std::exchange(writing, {}));
			if (issue.code == Errc::io && issue.detail == EWOULDBLOCK && now < contention)
			{
				due = now + 10ms;
				return;
			}
			error = issue;
			contention = {};
			if (!newer) due = Time::max();
		}
	};

	Preferences::Preferences(std::optional<fs::path> file, std::optional<unsigned> scale_override)
		: state_(std::make_unique<State>())
	{
		auto& s = *state_;
		s.file = std::move(file);
		if (s.file)
		{
			auto doc = session::SettingsFile::open(*s.file, limit);
			if (!doc) s.error = doc.error();
			else if (auto read = decode(*doc)) s.values = std::move(*read);
			else s.error = read.error();
		}
		if (scale_override) s.values.scale = std::clamp(*scale_override, 75u, 200u);
	}
	Preferences::~Preferences() = default;
	unsigned Preferences::scale() const
	{
		return state_->values.scale;
	}
	bool Preferences::favorite(std::string_view id) const
	{
		return state_->values.favorites.contains(id);
	}
	std::string_view Preferences::error() const
	{
		return state_->error ? state_->error->operation : std::string_view{};
	}
	bool Preferences::dirty() const
	{
		return state_->job.busy() || !state_->pending.empty();
	}

	void Preferences::scale(unsigned value, Time now)
	{
		auto& s = *state_;
		value = std::clamp(value, 75u, 200u);
		if (value == s.values.scale) return;
		s.values.scale = value;
		if (!s.file) return;
		s.pending.scale = value;
		s.changed(now);
	}
	void Preferences::toggle(std::string id, Time now)
	{
		if (id.empty()) return;
		auto& s = *state_;
		bool on = !s.values.favorites.erase(id);
		if (on) s.values.favorites.insert(id);
		if (!s.file) return;
		s.pending.favorites.insert_or_assign(std::move(id), on);
		s.changed(now);
	}
	void Preferences::watch(session::Poll& poll) const
	{
		if (state_->job.busy()) state_->job.watch(poll);
		else if (state_->due != Time::max()) poll.wake_at(state_->due);
	}
	void Preferences::advance(compute::Executor& executor, Time now)
	{
		auto& s = *state_;
		if (auto result = s.job.take())
		{
			if (!*result) return s.failed(result->error(), now);
			s.error.reset();
			s.writing = {};
			s.contention = {};
		}
		if (s.job.busy() || now < s.due || s.pending.empty()) return;
		if (s.contention == Time{}) s.contention = now + 250ms;
		s.writing = std::exchange(s.pending, {});
		s.due = Time::max();
		compute::Graph graph;
		auto output =
			graph.blocking([file = *s.file, edits = s.writing](std::stop_token) { return merge(file, edits); });
		if (auto ok = s.job.start(executor, std::move(graph), output); !ok) s.failed(ok.error(), now);
	}
	Status Preferences::flush(compute::Executor& executor)
	{
		auto& s = *state_;
		if (!s.pending.empty()) s.due = Time{};
		auto until = Time::clock::now() + 3s;
		while (dirty())
		{
			auto now = Time::clock::now();
			if (now >= until) return fail(Errc::io, "save desktop preferences timed out");
			advance(executor, now);
			if (!dirty()) break;
			if (!s.job.busy() && s.error && s.due == Time::max()) return std::unexpected(*s.error);
			session::Poll poll;
			watch(poll);
			if (auto ok = poll.wait(until); !ok) return ok;
		}
		return {};
	}
} // namespace retinue::wfgui
