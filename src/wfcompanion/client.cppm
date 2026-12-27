module;

#include <array>
#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

export module retinue.wf.client;
export import retinue.wf.panels;
export import retinue.wf.commands;
import retinue.wf.stock;

namespace retinue::wf
{
	export struct Handoff
	{
		Visibility visibility;
		std::string inventory;

		static Result<Handoff> decode(std::string_view);
		static bool compatible(std::string_view);
	};

	export class Client
	{
		compute::Executor& executor_;
		session::GameLink link_{service::Game::warframe};
		StockPublisher stock_;
		Report data_;
		GameEvents events_;
		Screens screens_;
		Relics relics_;
		Ducats ducats_;
		PanelChecks panel_;
		Metadata metadata_;
		Commands commands_;
		bool dirty_{true}, sending_rotation_{};
		session::ArtworkChecks artwork_;
		bool sending_images_{};
		std::array<std::uint64_t, 4> sent_{};
		Time now_{};

		friend class session::GameLink;
		void connected()
		{
			artwork_.finish(false, now_);
			sending_images_ = false;
			stock_ = {};
			metadata_.connected();
			dirty_ = true;
			ducats_.disconnected();
			relics_.renewed(now_);
		}
		service::CommandResult apply(service::Dispatch const& job, Time now)
		{
			if (job.command.action == service::Action::sample_collectors)
				return {job.ticket, true, {}, diagnostics().collectors()};
			return commands_.apply(job, now);
		}
		std::optional<service::ReportHealth> health(bool force)
		{
			auto& checks = screens_.current().checks;
			std::array revisions{data_.checks.revision, checks.revision, panel_.revision, commands_.revision()};
			if (!force && !dirty_ && revisions == sent_) return {};
			dirty_ = false;
			sent_ = revisions;
			auto state = presence();
			auto health = diagnostics().health(state.overlay, state.hud);
			health.capture = commands_.status();
			health.player_sources = diagnostics().sources(health.capture);
			return health;
		}
		std::optional<service::Operation> next()
		{
			sending_rotation_ = false;
			if (auto op = stock_.next(data_.inventory)) return op;
			if (auto rotation = metadata_.next(data_))
			{
				sending_rotation_ = true;
				return std::move(*rotation);
			}
			if (auto report = artwork_.next(now_))
			{
				sending_images_ = true;
				return std::move(*report);
			}
			return {};
		}
		bool accept(service::Answer const& result)
		{
			if (std::exchange(sending_images_, false))
			{
				artwork_.finish(result.has_value() || result.error() == service::Fault::invalid, now_);
				return !result || std::holds_alternative<service::Receipt>(*result);
			}
			if (sending_rotation_)
			{
				if (!result) metadata_.failed(now_);
				return !result || std::holds_alternative<service::Receipt>(*result);
			}
			auto* receipt = result ? std::get_if<service::StockReceipt>(&*result) : nullptr;
			return receipt && stock_.accept(*receipt);
		}

	public:
		explicit Client(compute::Executor& executor, Visibility visibility = {})
			: executor_(executor), commands_(visibility)
		{
		}

		void observe(Report report)
		{
			if (report.process != data_.process)
			{
				link_.bind(report.process);
				stock_ = {};
				metadata_.reset();
				screens_.reset();
				relics_ = {};
				ducats_ = {};
				panel_ = {};
			}
			if (report.session != data_.session)
			{
				if (data_.session) commands_.interrupt();
				events_ = {};
				dirty_ = true;
			}
			data_ = std::move(report);
		}

		Result<std::string> checkpoint() const;
		void release_helpers() noexcept
		{
			events_ = {};
		}
		Relics const& relics() const
		{
			return relics_;
		}
		Ducats const& ducats() const
		{
			return ducats_;
		}
		Snapshot diagnostics() const
		{
			return {data_, events_.status(), metadata_.status(), screens_.current().checks, panel_};
		}
		auto const& capture() const
		{
			return commands_.status();
		}
		Presence presence() const
		{
			return commands_.presence(data_, events_.status(), link_.connected(), RETINUE_VERSION);
		}
		bool holding() const
		{
			return commands_.holding() || link_.settling();
		}

		void advance(Time now, session::Poll const& previous, std::optional<Opening> dismissed = {})
		{
			now_ = now;
			// Apply the click to the displayed opening before draining new game events.
			if (dismissed) events_.signals().dismiss(*dismissed);
			auto interruptions = events_.status().interruptions;
			if (data_.session && events_.advance(*data_.session, now)) dirty_ = true;
			if (interruptions != events_.status().interruptions) commands_.interrupt();
			commands_.advance(executor_, data_, events_.signals(), now);
			if (metadata_.advance(executor_, data_, now)) dirty_ = true;
			if (screens_.advance(executor_, data_, events_.signals(), panel_, now))
			{
				relics_.observe(screens_.current(), now);
				ducats_.observe(screens_.current(), now, panel_);
			}
			relics_.tick(now, panel_);
			relics_.settle(events_.signals(), screens_.recovery(), now);
			ducats_.tick(now, panel_);
			link_.advance(now, previous, *this);
		}

		void images(service::ReportArtwork report)
		{
			artwork_.observe(std::move(report), now_);
		}
		void watch(session::Poll& poll, std::optional<Time>& until)
		{
			link_.watch(poll, until);
			if (auto at = artwork_.deadline(); link_.ready() && at && (!until || *at < *until)) until = *at;
			if (data_.session) events_.watch(poll, until);
			metadata_.watch(poll, until);
			screens_.watch(poll, until);
			relics_.watch(poll, until);
			ducats_.watch(poll, until);
			commands_.watch(poll, until);
		}
	};
} // namespace retinue::wf
