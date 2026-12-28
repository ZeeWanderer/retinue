module;

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <pthread.h>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <utility>

module retinue.wf.collector;
import retinue.document;
import retinue.warframe.process;

namespace retinue::wf
{
	namespace
	{
		using namespace std::chrono;
		using warframe::layout::Bindings;
		using warframe::responses::Feed;

		std::string player_name(session::Proton const& proton)
		{
			if (!proton.wine_prefix) return {};
			auto path =
				std::filesystem::path(*proton.wine_prefix) / "drive_c/users/steamuser/AppData/Local/Warframe/EE.log";
			std::unique_ptr<FILE, decltype(&std::fclose)> log(std::fopen(path.c_str(), "re"), std::fclose);
			if (!log) return {};
			char buffer[4096];
			std::string latest;
			constexpr std::string_view marker = "Logged in ";
			for (unsigned i = 0; i < 32768 && std::fgets(buffer, sizeof buffer, log.get()); ++i)
			{
				std::string_view line(buffer);
				auto pos = line.find(marker);
				if (pos == line.npos) continue;
				line.remove_prefix(pos + marker.size());
				line = line.substr(0, line.find_first_of("(\r\n"));
				auto first = line.find_first_not_of(" \t");
				if (first != line.npos && line.size() <= 256)
					latest = line.substr(first, line.find_last_not_of(" \t") - first + 1);
			}
			return latest;
		}

		Result<Profile> bindings(session::Loaded const& game)
		{
			auto file = session::read_executable(game);
			if (!file) return std::unexpected(file.error());
			auto pe = image::Image::parse(file->bytes);
			if (!pe) return std::unexpected(pe.error());
			auto fields = warframe::layout::discover(*pe);
			if (!file->unchanged(game.path) || session::identify(game.process.pid) != game.process)
				return fail(Errc::cancelled, "Warframe changed during discovery");
			return Profile{std::move(file->identity), std::move(fields)};
		}
	} // namespace

	std::uint64_t now_ms()
	{
		return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
	}

	void Evidence::observe(std::optional<Error> issue, std::uint64_t& revision)
	{
		if (!checked || absent_since || bool(issue) != failing ||
			(issue && (issue->operation != error->operation || issue->detail != error->detail)))
			++revision;
		absent_since.reset();
		checked = std::max(checked, now_ms());
		failing = bool(issue);
		if (issue)
		{
			error = issue;
			failed = checked;
		}
	}

	void Evidence::absent(Clock::time_point now, bool required, Error issue, std::uint64_t& revision)
	{
		// The login screen can stay open indefinitely. Start the grace period
		// only on positive demand, and confirm absence on a later live read.
		if (failing || (!required && !checked && !absent_since)) return;
		if (!absent_since)
		{
			absent_since = now;
			++revision;
		}
		else if (now - *absent_since >= 3s) observe(issue, revision);
	}

	void Checks::profile_absent(Clock::time_point now)
	{
		native.absent(now, true, {Errc::decode, "inventory profile unavailable"}, revision);
	}

	void Checks::inventory_result(Result<Change> const& result)
	{
		if (result == Change::unrelated) return;
		if (result) native.observe({}, revision);
		else native.observe(result.error(), revision);
	}

	void Checks::gear_result(GearStatus status)
	{
		switch (status)
		{
		case GearStatus::unobserved: break;
		case GearStatus::complete: gear.observe({}, revision); break;
		case GearStatus::invalid_collection:
			gear.observe(Error{Errc::decode, "Invalid equipment collection in inventory"}, revision);
			break;
		case GearStatus::invalid_instance:
			gear.observe(Error{Errc::decode, "Invalid equipment instance or configuration in inventory"}, revision);
			break;
		}
	}

	Result<std::string> describe(session::Running const& state)
	{
		json::Document doc;
		json::Object out{doc, doc.root};
		out.flag("running", bool(state.game));
		out.flag("launcher_running", bool(state.launcher));
		out.text("phase", state.game ? "game" : state.launcher ? "launcher" : "stopped");
		if (state.game) out.number("pid", state.game->process.pid);
		else if (state.launcher) out.number("pid", state.launcher->pid);
		if (state.proton.compat_data) out.text("compat_data", *state.proton.compat_data);
		return doc.encode();
	}

	struct Collector::State
	{
		enum class Action
		{
			run,
			pause,
			stop
		};
		std::atomic<Action> desired{Action::run};
		std::atomic<bool> paused{};
		session::Wake control;
		session::Inbox<Report> reports;
		pthread_t worker{};
		std::optional<pid_t> selected;
		std::string checkpoint;
		Report report;
		session::Running state;
		std::uint64_t generation{};
		Bindings const* layout{};
		std::optional<InventoryStream> stream;
		std::unique_ptr<Feed> feed;
		unsigned identity_attempts{};
		Clock::time_point scan{}, refresh{}, retry{}, bind{};

		State(session::Wake cancel, session::Wake notify, std::optional<pid_t> pid, std::string resume)
			: control(std::move(cancel)), reports(std::move(notify), 1, sizeof(Report)), selected(pid),
			  checkpoint(std::move(resume))
		{
		}

		void publish()
		{
			if (feed) report.stats = feed->statistics();
			if (stream)
			{
				auto pair = stream->latest();
				if (pair.account && pair.account != report.inventory.account)
					report.checks.gear_result(pair.account->gear_status);
				report.inventory = std::move(pair);
			}
			reports.push(report, sizeof(Report));
		}

		void retire()
		{
			feed.reset();
			stream.reset();
			layout = nullptr;
			identity_attempts = 0;
			state = {};
			report = {};
			refresh = retry = bind = {};
		}

		void discover()
		{
			scan = Clock::now() + 2s;
			auto current = session::discover(warframe::policy(), selected);
			if (!current)
			{
				if (state.game && session::identify(state.game->process.pid) != state.game->process) retire();
				report.discovery = current.error();
				publish();
				return;
			}
			auto process = current->game ? std::optional{current->game->process} : std::nullopt;
			if (process != report.process)
			{
				retire();
				report.process = process;
				if (process) report.generation = ++generation;
			}
			state = std::move(*current);
			report.launcher = state.launcher;
			if (process && (!report.session || state.proton.wine_prefix != report.session->proton.wine_prefix))
				report.session = std::make_shared<session::Running const>(state);
			report.discovery.reset();
			publish();
			if (!process) return;
			if (!stream)
			{
				auto next = InventoryStream::start(*process, report.generation, checkpoint);
				if (!next)
				{
					report.discovery = next.error();
					publish();
					return;
				}
				stream.emplace(std::move(*next));
				std::string{}.swap(checkpoint);
			}
			if (!layout && Clock::now() >= bind)
			{
				auto fields = bindings(*state.game);
				if (!fields)
				{
					report.discovery = fields.error();
					report.checks.bindings.observe(fields.error(), report.checks.revision);
					bind = Clock::now() + 30s;
				}
				else
				{
					report.profile = std::make_shared<Profile const>(std::move(*fields));
					layout = &report.profile->fields;
					auto& checks = report.checks;
					if (!layout->display) checks.bindings.observe(layout->display.error(), checks.revision);
					else checks.bindings.observe({}, checks.revision);
					if (!layout->account) checks.account.observe(layout->account.error(), checks.revision);
					if (!layout->inventory) checks.inventory_result(std::unexpected(layout->inventory.error()));
					if (!layout->http) checks.http.observe(report.response = layout->http.error(), checks.revision);
				}
			}
			if (!feed && layout && layout->http && Clock::now() >= retry)
			{
				auto active = Feed::start(*state.game, *layout->http, Feed::Mode::inventory);
				if (active)
				{
					feed = std::move(*active);
					report.response.reset();
				}
				else
				{
					report.response = active.error();
					retry = Clock::now() + 10s;
				}
			}
			publish();
		}

		void published()
		{
			++report.updates;
			report.received = now_ms();
		}

		void receive()
		{
			auto next = feed->next();
			if (!next)
			{
				report.response = next.error();
				report.sampling = false;
				report.stats = feed->statistics();
				feed.reset();
				retry = Clock::now() + 10s;
			}
			else
			{
				auto started = feed->started();
				report.sampling = started && bool(*started);
				if (*next)
				{
					auto begin = Clock::now();
					report.delay.add(begin - (**next).captured);
					auto name = (**next).payload.inventory ? player_name(state.proton) : std::string{};
					auto result = stream->accept(**next, name);
					report.decode.add(Clock::now() - begin);
					if (result == Change::published)
					{
						identity_attempts = 0;
						published();
					}
					if (result != Change::unrelated)
					{
						if (result) report.response.reset();
						else report.response = result.error();
						report.checks.http.observe(report.response, report.checks.revision);
					}
				}
			}
			publish();
		}

		void observe()
		{
			auto& game = *state.game;
			auto pair = stream->latest();
			if (pair.account && pair.account->profile.name.empty() && pair.late_name.empty() && identity_attempts < 10)
			{
				++identity_attempts;
				if (stream->identify(player_name(state.proton))) publish();
			}
			bool account = layout->account && !report.seed;
			bool native = layout->inventory && pair.baseline;
			auto& checks = report.checks;
			refresh = Clock::now() + 1s;
			if (!account && !native) return;
			auto started = Clock::now();
			auto memory = session::Observation::live(game, {2s, 128ull << 20, 0});
			if (!memory)
			{
				if (session::identify(game.process.pid) != game.process)
				{
					retire();
					publish();
					return;
				}
				if (account) checks.account.observe(memory.error(), checks.revision);
				if (native) report.checks.inventory_result(std::unexpected(memory.error()));
			}
			else
			{
				if (account)
				{
					auto seed = warframe::player::account_seed(*memory, game.base, *layout->account);
					if (!memory->current())
					{
						retire();
						publish();
						return;
					}
					if (!seed) checks.account.observe(seed.error(), checks.revision);
					else if (!*seed)
						checks.account.absent(Clock::now(), bool(pair.baseline),
							{Errc::decode, "account profile unavailable"}, checks.revision);
					else
					{
						report.seed = **seed;
						checks.account.observe({}, checks.revision);
					}
				}
				if (native)
				{
					auto data = warframe::player::inventory(*memory, game.base, *layout->inventory);
					if (!memory->current())
					{
						retire();
						publish();
						return;
					}
					if (!data) report.checks.inventory_result(std::unexpected(data.error()));
					else if (!*data) checks.profile_absent(Clock::now());
					else
					{
						auto result = stream->accept(
							{game.process, started, Clock::now(), system_clock::now(), std::move(**data)});
						if (result == Change::published) published();
						report.checks.inventory_result(result);
					}
				}
			}
			refresh = Clock::now() + 1s;
			publish();
		}

		Status run()
		{
			session::Poll wait;
			for (;;)
			{
				auto command = desired.load();
				if (command == Action::stop) return {};
				wait.clear();
				auto wake = wait.add(control.fd());
				std::optional<Clock::time_point> until;
				std::optional<session::Poll::Watch> incoming;
				if (command == Action::pause)
				{
					paused.store(true);
					publish();
				}
				else
				{
					paused.store(false);
					if (Clock::now() >= scan) discover();
					until = scan;
					if (layout && stream)
					{
						if (Clock::now() >= refresh) observe();
						until = std::min(*until, refresh);
					}
					if (feed) incoming = wait.add(feed->fd());
				}
				if (auto ok = wait.wait(until); !ok) return ok;
				if (wait.readable(wake))
				{
					auto cleared = control.consume();
					if (!cleared) return std::unexpected(cleared.error());
				}
				else if (incoming && wait.readable(*incoming)) receive();
			}
		}

		static void* collect(void* context)
		{
			auto& self = *static_cast<State*>(context);
			if (auto ok = self.run(); !ok) self.reports.fail(ok.error());
			return nullptr;
		}
	};

	Collector::Collector(std::unique_ptr<State> state) : state_(std::move(state)) {}

	Result<std::unique_ptr<Collector>> Collector::start(std::optional<pid_t> selected, std::string checkpoint)
	{
		auto cancel = session::Wake::open(), notify = session::Wake::open();
		if (!cancel) return std::unexpected(cancel.error());
		if (!notify) return std::unexpected(notify.error());
		auto state = std::make_unique<State>(std::move(*cancel), std::move(*notify), selected, std::move(checkpoint));
		if (auto e = ::pthread_create(&state->worker, nullptr, State::collect, state.get()))
			return fail(Errc::io, "start Warframe collector", e);
		return std::unique_ptr<Collector>(new Collector(std::move(state)));
	}

	Collector::~Collector()
	{
		state_->desired.store(State::Action::stop);
		(void)state_->control.notify();
		::pthread_join(state_->worker, nullptr);
	}

	int Collector::fd() const
	{
		return state_->reports.fd();
	}
	Result<std::optional<Report>> Collector::next()
	{
		return state_->reports.next();
	}
	bool Collector::paused() const
	{
		return state_->paused.load();
	}

	void Collector::pause(bool desired)
	{
		auto action = desired ? State::Action::pause : State::Action::run;
		if (state_->desired.exchange(action) != action) (void)state_->control.notify();
	}
} // namespace retinue::wf
