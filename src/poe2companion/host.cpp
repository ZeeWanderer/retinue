module;
#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <utility>
#include <variant>
#include <vector>

module retinue.poe2.companion.host;
import retinue.desktop;
import retinue.wayland;
import retinue.tool;
import retinue.browser;

namespace retinue::poe2::companion
{
	using namespace std::chrono_literals;

	struct Host::Desktop
	{
		Panels& panels;
		compute::Executor& pool;
		std::unique_ptr<session::GameFocus> focus;
		std::unique_ptr<session::WindowKeys> keys;
		std::vector<session::WindowBinding> bindings;
		session::Operation<std::optional<std::string>> copying;
		unsigned copy_request{};
		session::Operation<int> opening;
		std::optional<session::Trigger> held;
		Time sample_at{};
		std::optional<wayland::Display> display;
		std::unique_ptr<wayland::Window> window;
		Assets art;
		bool returning_hud{};
		bool visible{};
		std::pair<int, int> mounted{};

		Desktop(Panels& owner, compute::Executor& executor) : panels(owner), pool(executor) {}

		void cancel_hold()
		{
			held.reset();
			if (panels.model->wheel)
				panels.model.update(
					[](Model& m)
					{
						m.cancel_wheel();
						return true;
					});
		}

		void withdraw()
		{
			visible = false;
			returning_hud = false;
			cancel_hold();
			if (!window && !panels.model->copying) return;
			panels.suspend();
			window.reset();
			mounted = {};
		}

		Status draw(Time now)
		{
			if (!display)
			{
				auto value = wayland::Display::connect();
				if (!value) return std::unexpected(value.error());
				if (!value->overlays()) return fail(Errc::io, "missing Wayland layer shell");
				display.emplace(std::move(*value));
			}
			if (!art)
			{
				auto result = open_art();
				if (!result) return std::unexpected(result.error());
				art = std::move(*result);
			}
			if (!window)
			{
				auto layer = wayland::Window::open(*display, pool,
					{wayland::WindowOptions::Role::overlay, "org.retinue.poe2companion", "Path of Exile 2", {},
						&panels});
				if (!layer) return std::unexpected(layer.error());
				window = std::move(*layer);
			}
			if (window->closed()) return fail(Errc::io, "overlay closed");
			if (auto ok = window->advance(now); !ok) return ok;
			if (!window->configured()) return {};
			auto [width, height] = window->extent();
			if (mounted == std::pair<int, int>{width, height}) return {};
			if (auto ok = window->mount(overlay(panels, art, width, height, returning_hud), art->fonts); !ok) return ok;
			returning_hud = false;
			mounted = {width, height};
			return window->advance(now);
		}

		Status bind()
		{
			panels.model->bindings(bindings);
			auto result = keys->bind(focus->window(), bindings);
			if (!result && result.error().code != Errc::invalid) return result;
			// An inactive shortcut is no longer grabbed, but its last failure must
			// still be visible when the user opens the shortcut editor.
			if (!result || !panels.model->conflicts.empty())
				panels.model.update(
					[&](Model& m)
					{
						bool changed = false;
						for (auto& binding : bindings)
						{
							if (!std::ranges::contains(keys->conflicts(), binding.id))
								changed |= m.conflicts.erase(binding.id) != 0;
							else if (auto [it, added] = m.conflicts.try_emplace(binding.id, binding.chord);
								added || it->second != binding.chord)
							{
								it->second = binding.chord;
								changed = true;
							}
						}
						return changed;
					});
			return {};
		}

		void sample(session::Trigger const& trigger, Time now)
		{
			auto value = keys->sample(trigger);
			if (!value) return cancel_hold();
			if (trigger.id >= unsigned(Shortcut::trade_switch))
			{
				// An autorepeat must not dismiss the next ticket or copy another preset.
				if (!value->down) return cancel_hold();
				held = trigger;
				sample_at = now + 16ms;
				return;
			}
			panels.model.update(
				[&](Model& m)
				{
					if (!held)
						m.begin_wheel(Shortcut(trigger.id),
							{double(trigger.x) / value->width, double(trigger.y) / value->height});
					auto [w, h] = window && mounted.first ? mounted : std::pair{value->width, value->height};
					auto fit = overlay_scale(w, h, m.files.settings.scale);
					ui::Size canvas{w / fit, h / fit};
					return m.steer({canvas.width * value->dx / value->width, canvas.height * value->dy / value->height},
							   canvas, value->down) ||
					       !held;
				});
			if (panels.model->wheel)
			{
				held = trigger;
				sample_at = now + 16ms;
			}
			else held.reset();
		}

		Status input(unsigned pid, Time now)
		{
			if (!focus)
			{
				auto link = session::GameFocus::connect("steam_app_2694490");
				if (!link) return std::unexpected(link.error());
				focus = std::move(*link);
				auto listener = session::WindowKeys::connect();
				if (!listener) return std::unexpected(listener.error());
				keys = std::move(*listener);
			}
			auto active = focus->sample(pid, now);
			if (!active) return std::unexpected(active.error());
			auto target = focus->window();
			auto& m = panels.model();
			if (auto ok = bind(); !ok) return ok;
			auto events = keys->drain();
			if (!events) return std::unexpected(events.error());
			visible = window ? window->overlayActive(*active, now) : *active;
			if (!visible)
			{
				withdraw();
				copying.reset();
				return {};
			}
			if (held && held->window != target) cancel_hold();
			// Clipboard, settings and trade actions need not produce visual damage.
			// Consume them in this turn, before checking demand or admitting work.
			if (window)
			{
				if (auto ok = window->deliverInput(now); !ok) return ok;
			}
			for (auto& trigger : *events)
			{
				if (!target || trigger.window != target) continue;
				auto key = Shortcut(trigger.id);
				if (!m.accepts_shortcut(key)) continue;
				if (held)
				{
					if (panels.model->wheel)
					{
						if (key == Shortcut::close) cancel_hold();
						continue;
					}
					if (trigger.code == held->code) continue;
					cancel_hold();
				}
				if (key >= Shortcut::notes && key <= Shortcut::commands)
				{
					sample(trigger, now);
					continue;
				}
				panels.shortcut(key);
				if (key >= Shortcut::preset || (key >= Shortcut::trade_switch && key < Shortcut::close))
					sample(trigger, now);
			}
			if (held && now >= sample_at) sample(*held, now);
			// A native editor can request a new item too. The keyboard layer
			// must yield to the verified game before starting a fresh copy.
			if (!m.copying || m.copy_request != copy_request) copying.reset();
			if (m.copying && target && !copying.busy())
			{
				copy_request = m.copy_request;
				compute::Graph graph;
				auto copied =
					graph.blocking([target](std::stop_token stop) { return session::copy_from_game(target, stop); });
				if (auto ok = copying.start(pool, std::move(graph), copied); !ok) return ok;
			}
			if (auto read = copying.take())
			{
				panels.model.update(
					[&](Model& owner)
					{
						if (!*read) owner.copied({}, now, std::string(read->error().operation));
						else owner.copied(**read ? std::move(***read) : "", now);
						return true;
					});
			}
			return {};
		}

		Status effects()
		{
			auto& m = panels.model();
			if (auto result = opening.take(); result && (!*result || **result != 0))
				panels.model.update(
					[](Model& m)
					{
						m.status = "Could not open link";
						return true;
					});
			if (!m.copy.empty())
			{
				if (auto ok = keys->offer(std::exchange(m.copy, {})); !ok)
					panels.action(&Model::clipboard_failed, Clock::now())();
			}
			if (!m.browse.empty() && !opening.busy())
			{
				return session::open_browser(opening, pool, std::exchange(m.browse, {}));
			}
			return {};
		}
	};

	Host::Host(compute::Executor& pool, Workspace data, bool enabled, Handoff prior)
		: pool_(pool), panels_(std::move(data)), enabled_(enabled), prior_(std::move(prior)),
		  confirm_by_(Clock::now() + 5s)
	{
	}
	Host::~Host() = default;
	void Host::release()
	{
		if (desktop_) desktop_->withdraw();
		desktop_.reset();
	}
	void Host::recover(Time now)
	{
		release();
		retry_ = now + 5s;
	}
	bool Host::holding() const
	{
		auto& m = panels_.model();
		return prior_.player || m.top() != Panel::hidden || m.wheel || m.saving || m.save || !m.moved.empty() ||
		       !m.offers.empty() || !m.browse.empty() || (desktop_ && desktop_->opening.busy());
	}

	Result<std::string> Host::checkpoint(Client const& client) const
	{
		return Handoff::encode(client, panels_.model());
	}

	void Host::sound()
	{
		auto unavailable = [&](bool failed)
		{
			if (panels_.model->sound_unavailable == failed) return;
			if (failed) std::fputs("poe2companion: desktop alert sound unavailable (canberra-gtk-play)\n", stderr);
			panels_.model.update(
				[&](Model& m)
				{
					m.sound_unavailable = failed;
					return true;
				});
		};
		if (auto result = chime_.take()) unavailable(!*result || **result);
		if (chime_.busy() || panels_.model->sounds.empty()) return;
		std::optional<NotificationSounds::Play> next;
		panels_.model.update(
			[&](Model& m)
			{
				next = m.sounds.take(m.files.settings);
				return false;
			});
		if (!next) return;
		compute::Graph graph;
		auto task = graph.blocking(
			[volume = next->volume, cue = next->cue](std::stop_token)
			{
				char path[] = "/usr/bin/canberra-gtk-play", id[] = "--id";
				std::string name = cue == Cue::request ? "message-new-instant" :
				                   cue == Cue::arrival ? "complete" :
				                                         "message-new-email";
				auto level = std::format("--volume={:.2f}", 20 * std::log10(volume / 100.));
				char* args[]{path, id, name.data(), level.data(), nullptr};
				return session::run_tool(args, 2s);
			});
		if (!chime_.start(pool_, std::move(graph), task)) unavailable(true);
	}

	Status Host::advance(Client& client, Time now)
	{
		if (scope_ != client.scope())
		{
			release();
			panels_.clear();
			chime_.reset();
			scope_ = client.scope();
		}
		auto& m = panels_.model();
		if (prior_.player)
		{
			auto match = client.resume(*prior_.player);
			if (match == Match::same)
				panels_.model.update(
					[&](Model& model)
					{
						prior_.restore(model, now);
						return true;
					});
			if (match != Match::waiting || now >= confirm_by_) prior_ = {};
		}
		if (!prior_.player) panels_.follow(client, pool_, now);
		auto pid = client.process();
		bool available = enabled_ && pid && client.visibility().overlay && std::getenv("DISPLAY") &&
		                 std::getenv("WAYLAND_DISPLAY") && now >= retry_;
		if (available)
		{
			if (!desktop_) desktop_ = std::make_unique<Desktop>(panels_, pool_);
			if (auto ok = desktop_->input(pid->pid, now); !ok) return ok;
		}
		else release();
		auto* snapshot = client.observed() ? std::get_if<poe2::state::Snapshot>(&client.observed()->reading) : nullptr;
		bool visible = desktop_ && desktop_->visible;
		panels_.advance(pool_, now, snapshot, visible);
		if (m.alerts_enabled()) client.subscribe(m.interests.keys);
		else client.subscribe({});
		if (panels_.alert(client.alerts(), now))
			panels_.model.update(
				[](Model& model)
				{
					model.sounds.enqueue(Cue::listing);
					return false;
				});
		sound();
		panels_.hud(client, now, visible);
		if (desktop_)
		{
			// Dispatch and completed writes may both change the active grabs.
			if (auto ok = desktop_->bind(); !ok) return ok;
			if (auto ok = desktop_->effects(); !ok) return ok;
			if (desktop_->visible)
			{
				if (m.show_offers() || m.wheel || m.feedback || m.tutorial.active || m.top() != Panel::hidden ||
					panels_.banner().visible() || !panels_.notices().empty())
					return desktop_->draw(now);
				// A removed HUD may still have a visual exit. Release it after
				// the last frame, but never retain a surface through focus loss.
				if (desktop_->window && desktop_->window->pendingPresentation())
				{
					if (auto ok = desktop_->window->advance(now); !ok) return ok;
					if (desktop_->window->pendingPresentation()) return {};
				}
			}
			desktop_->withdraw();
			desktop_->returning_hud = desktop_->focus->window() && snapshot && snapshot->scene == "in_game";
		}
		return {};
	}

	Status Host::wait(session::Poll& poll, std::optional<Time> until)
	{
		auto now = Clock::now();
		if (prior_.player && (!until || *until > confirm_by_)) until = confirm_by_;
		panels_.watch(poll, until, now);
		chime_.watch(poll);
		if (retry_ > now && (!until || retry_ < *until)) until = retry_;
		if (desktop_)
		{
			auto& d = *desktop_;
			if (d.focus) d.focus->watch(poll, until);
			if (d.keys) d.keys->watch(poll, until);
			if (d.held && (!until || *until > d.sample_at)) until = d.sample_at;
			d.copying.watch(poll);
			d.opening.watch(poll);
			if (d.window) d.window->watch(poll);
			if (d.display)
			{
				if (auto ok = d.display->dispatch(poll, until); !ok)
				{
					release();
					retry_ = Clock::now() + 5s;
					return ok;
				}
				return {};
			}
		}
		return poll.wait(until);
	}
} // namespace retinue::poe2::companion
