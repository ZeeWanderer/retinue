module;

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>
#include <utility>

export module retinue.wf.log_p;
import retinue.document;
import retinue.journal;
import retinue.paths;
import retinue.locations;
import retinue.wf.client;
import retinue.wf.host;

namespace retinue::wf
{
	namespace fs = std::filesystem;
	using namespace std::chrono_literals;

	namespace
	{
		struct Stamp
		{
			std::uint64_t generation, inventory, screen, panel, interruptions;
			bool bridge, received, cached, metadata_ready, metadata_failed;
			bool operator==(Stamp const&) const = default;
		};

		struct Failures
		{
			std::optional<Error> retained, copy;
		};

		Result<bool> append_copy(fs::path const& retained, fs::path const& copy, std::string_view text)
		{
			// A relative path or a symlinked directory may name the journal or its archive.
			auto name = copy.filename();
			auto archive = retained.filename().native() + ".1";
			if (name == retained.filename() || name == archive)
			{
				std::error_code ec;
				auto parent = copy.has_parent_path() ? copy.parent_path() : fs::path(".");
				if (fs::equivalent(retained.parent_path(), parent, ec))
				{
					if (name == archive) return fail(Errc::invalid, "reserved companion log archive");
					return true;
				}
			}
			return journal::append(copy, journal::Rotation::one, text);
		}
	} // namespace

	// The reactor observes transitions only. Bound queued text independently of
	// the file limit and serialize appends through one blocking graph operation.
	export class Log
	{
		compute::Executor& pool_;
		fs::path retained_, copy_;
		session::Operation<Failures> writer_;
		std::string queued_;
		std::optional<Stamp> stamp_;
		std::map<std::string, service::Check> checks_;
		std::optional<session::ProcessId> process_;
		std::optional<Opening> relic_;
		std::optional<bool> connected_, hud_, overlay_;
		Host::Mode mode_{Host::Mode::hidden};
		std::string capture_;
		bool pending_{}, tooltip_{};
		unsigned dropped_{};
		Time retry_{}, copy_retry_{};

		void record(std::string_view name, std::string_view detail, bool error = false)
		{
			if (retained_.empty()) return;
			if (queued_.size() > 64 * 1024)
			{
				++dropped_;
				return;
			}
			json::Document doc;
			json::Object row{doc, doc.root};
			row.number("timestamp_ms", now_ms());
			row.number("pid", ::getpid());
			row.text("version", RETINUE_VERSION);
			row.text("level", error ? "warn" : "info");
			row.text("event", name);
			row.text("message", detail.substr(0, 512));
			if (auto bytes = doc.encode()) queued_ += *bytes + "\n";
		}
		void failed(Error error, Time& retry)
		{
			std::fprintf(
				stderr, "wfcompanion: %.*s (%u)\n", int(error.operation.size()), error.operation.data(), error.detail);
			retry = Clock::now() + 60s;
		}
		void writer_failed(Error error)
		{
			failed(error, retry_);
			copy_retry_ = retry_;
		}
		void pump()
		{
			if (auto result = writer_.take())
			{
				if (!*result) writer_failed(result->error());
				else
				{
					if (auto error = (**result).retained)
					{
						failed(*error, retry_);
						if (!copy_.empty()) record("log.unavailable", "Cannot write companion journal", true);
					}
					if (auto error = (**result).copy)
					{
						failed(*error, copy_retry_);
						record("log.unavailable", "Cannot write WFCOMPANION_LOG", true);
					}
				}
			}
			if (writer_.busy() || queued_.empty()) return;
			auto now = Clock::now();
			bool save = now >= retry_;
			bool mirror = !copy_.empty() && now >= copy_retry_;
			if (!save && !mirror)
			{
				queued_.clear();
				return;
			}
			if (dropped_)
			{
				auto count = std::exchange(dropped_, 0);
				auto batch = std::move(queued_);
				queued_.clear();
				record("log.queue_overflow", std::to_string(count), true);
				queued_.insert(0, batch);
			}
			compute::Graph graph;
			// Only publish events produced here. Never import an override file or send its path to the daemon.
			auto job = graph.blocking(
				[retained = retained_, copy = copy_, save, mirror, text = std::exchange(queued_, {})](std::stop_token)
				{
					Failures errors;
					if (save)
						if (auto ok = journal::append(retained, journal::Rotation::one, text); !ok)
							errors.retained = ok.error();
					if (mirror)
						if (auto ok = append_copy(retained, copy, text); !ok) errors.copy = ok.error();
					return errors;
				});
			if (auto ok = writer_.start(pool_, std::move(graph), job); !ok) writer_failed(ok.error());
		}

	public:
		Log(compute::Executor& pool, bool resumed) : pool_(pool)
		{
			if (auto roots = session::Paths::discover())
			{
				retained_ = session::companion_journal(*roots);
				if (auto path = session::companion_log(*roots); path != retained_) copy_ = std::move(path);
			}
			record(resumed ? "reload.resumed" : "session.start", "wfcompanion");
		}
		~Log()
		{
			flush("session.stop");
		}
		void flush(std::string_view event)
		{
			record(event, "wfcompanion");
			auto until = Clock::now() + 1s;
			for (;;)
			{
				pump();
				if (!writer_.busy() || Clock::now() >= until) return;
				session::Poll poll;
				writer_.watch(poll);
				if (!poll.wait(until)) return;
			}
		}
		void watch(session::Poll& poll) const
		{
			writer_.watch(poll);
		}

		void observe(Client const& client, Host::Mode mode, bool pending)
		{
			auto p = client.presence();
			if (p.process != process_)
			{
				process_ = p.process;
				record("session.process", p.launcher ? "launcher" : p.process ? "game" : "stopped");
				checks_.clear();
				stamp_.reset();
			}
			if (connected_ != p.connected)
			{
				connected_ = p.connected;
				record("daemon.connection", p.connected ? "connected" : "disconnected");
			}
			auto toggle = [&](auto& previous, bool value, char const* event)
			{
				if (previous != value)
				{
					previous = value;
					record(event, value ? "on" : "off");
				}
			};
			toggle(hud_, p.hud, "overlay.hud");
			toggle(overlay_, p.overlay, "overlay.enabled");
			toggle(pending_, pending, "reload.pending");
			toggle(tooltip_, bool(client.ducats().tag()), "kiosk.tooltip");
			if (mode != mode_)
			{
				mode_ = mode;
				record("overlay.input", mode == Host::Mode::interactive ? "interactive" :
										mode == Host::Mode::passive     ? "passive" :
																		  "hidden");
			}
			if (auto opening = client.relics().opening(); opening != relic_)
			{
				relic_ = opening;
				record("relic.opening", !opening                                     ? "closed" :
										opening->type == warframe::Signal::selection ? "selection" :
																					   "rewards");
			}
			if (auto& capture = client.capture(); capture && capture->state != capture_)
			{
				capture_ = capture->state;
				record("relic.capture", capture_, capture_ == "failed");
			}
			auto snapshot = client.diagnostics();
			auto& events = snapshot.events;
			auto& metadata = snapshot.metadata;
			Stamp stamp{snapshot.report.generation, snapshot.report.checks.revision, snapshot.screen.revision,
				snapshot.panel.revision, events.interruptions, events.active, events.received, metadata.cached,
				bool(metadata.received), bool(metadata.error)};
			if (stamp_ != stamp)
			{
				stamp_ = stamp;
				for (auto& check : snapshot.health(p.overlay, p.hud).checks)
				{
					auto& previous = checks_[check.name];
					if (previous == check) continue;
					if (check.passed || !check.detail.empty() || previous.passed)
						record(check.name,
							!check.detail.empty() ? check.detail :
							!check.passed         ? "waiting" :
							*check.passed         ? "ok" :
													"failed",
							check.passed == false);
					previous = std::move(check);
				}
			}
			pump();
		}
	};
} // namespace retinue::wf
