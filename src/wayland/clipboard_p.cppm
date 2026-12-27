module;

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <optional>
#include <pthread.h>
#include <signal.h>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <vector>
#include <wayland-client.h>

module retinue.wayland:clipboard_p;
import retinue.controls;
import retinue.loop;

namespace retinue::wayland::detail
{

	class Clipboard final : public session::Clipboard
	{
		using Clock = session::Poll::Clock;
		using Fd = session::Fd;
		static constexpr auto timeout = std::chrono::seconds(3);
		static constexpr std::size_t limit = 4 * 1024 * 1024;
		static constexpr char utf8[] = "text/plain;charset=utf-8";
		static constexpr char plain[] = "text/plain";

		struct Receiver
		{
			Fd fd;
			session::Paste paste;
			ui::Time deadline;
		};
		struct Sender
		{
			Fd fd;
			std::shared_ptr<std::string const> text;
			ui::Time deadline;
			std::size_t sent{};
		};
		struct Offer
		{
			wl_data_offer* object{};
			char const* mime{};
			void clear()
			{
				if (object) wl_data_offer_destroy(object);
				*this = {};
			}
		};
		unsigned manager_id_{};
		wl_data_device_manager* manager_{};
		wl_data_device* device_{};
		Offer pending_, selection_, drag_;
		wl_data_source* source_{};
		std::shared_ptr<std::string const> owned_;
		std::optional<Receiver> reader_;
		std::optional<session::Paste> local_;
		std::vector<Sender> writers_;

		static Clipboard& get(void* data)
		{
			return *static_cast<Clipboard*>(data);
		}
		void reset_source()
		{
			if (source_) wl_data_source_destroy(std::exchange(source_, nullptr));
			owned_.reset();
		}
		static void transfer(Offer& incoming, Offer& target, wl_data_offer* selected)
		{
			target.clear();
			if (selected && selected == incoming.object) target = std::exchange(incoming, {});
		}

		// The receiver can close a pipe between poll and write. Keep SIGPIPE
		// local to this operation, without changing the launched game's signals.
		static bool send(Sender& sender, ui::Time now)
		{
			if (now >= sender.deadline) return true;
			sigset_t mask, saved;
			sigemptyset(&mask);
			sigaddset(&mask, SIGPIPE);
			if (pthread_sigmask(SIG_BLOCK, &mask, &saved)) return true;
			auto remaining = std::string_view(*sender.text).substr(sender.sent);
			auto n = ::write(sender.fd.get(), remaining.data(), std::min<std::size_t>(remaining.size(), 65536));
			int error = errno;
			if (n < 0 && error == EPIPE && !sigismember(&saved, SIGPIPE))
			{
				timespec immediate{};
				while (sigtimedwait(&mask, nullptr, &immediate) < 0 && errno == EINTR)
				{
				}
			}
			pthread_sigmask(SIG_SETMASK, &saved, nullptr);
			if (n < 0) return error != EAGAIN && error != EINTR;
			sender.sent += n;
			return sender.sent == sender.text->size();
		}

	public:
		void bind(wl_registry* registry, unsigned id, char const* name, unsigned version, wl_seat* seat)
		{
			if (!manager_ && version >= 2 && std::strcmp(name, wl_data_device_manager_interface.name) == 0)
			{
				manager_id_ = id;
				manager_ = static_cast<wl_data_device_manager*>(
					wl_registry_bind(registry, id, &wl_data_device_manager_interface, std::min(version, 3u)));
			}
			if (device_ || !manager_ || !seat) return;
			static constexpr wl_data_offer_listener types{[](void* data, wl_data_offer*, char const* mime)
				{
					auto& choice = get(data).pending_.mime;
					if (std::strcmp(mime, utf8) == 0) choice = utf8;
					else if (!choice && std::strcmp(mime, plain) == 0) choice = plain;
				},
				[](void*, auto*, unsigned) {}, [](void*, auto*, unsigned) {}};
			static constexpr wl_data_device_listener events{[](void* data, auto*, wl_data_offer* offer)
				{
					auto& pending = get(data).pending_;
					pending.clear();
					pending.object = offer;
					wl_data_offer_add_listener(offer, &types, data);
				},
				[](void* data, auto*, unsigned, wl_surface*, int, int, wl_data_offer* offer)
				{ transfer(get(data).pending_, get(data).drag_, offer); },
				[](void* data, auto*) { get(data).drag_.clear(); }, [](void*, auto*, unsigned, int, int) {},
				[](void* data, auto*) { get(data).drag_.clear(); }, [](void* data, auto*, wl_data_offer* offer)
				{ transfer(get(data).pending_, get(data).selection_, offer); }};
			device_ = wl_data_device_manager_get_data_device(manager_, seat);
			if (device_) wl_data_device_add_listener(device_, &events, this);
		}

		void cancel_read()
		{
			reader_.reset();
			local_.reset();
		}
		void release_seat()
		{
			cancel_read();
			writers_.clear();
			reset_source();
			pending_.clear();
			selection_.clear();
			drag_.clear();
			if (device_) wl_data_device_release(std::exchange(device_, nullptr));
		}
		void remove(unsigned id)
		{
			if (id != manager_id_ || !manager_) return;
			release_seat();
			wl_data_device_manager_destroy(std::exchange(manager_, nullptr));
		}
		void shutdown()
		{
			remove(manager_id_);
		}

		bool offer(std::string_view text, unsigned serial) override
		{
			if (!device_ || text.empty() || text.size() > limit) return false;
			static constexpr wl_data_source_listener listener{[](void*, auto*, char const*) {},
				[](void* data, wl_data_source* source, char const* mime, int raw)
				{
					Fd fd(raw);
					auto& self = get(data);
					if (source != self.source_ || self.writers_.size() >= 8 ||
						(std::strcmp(mime, utf8) && std::strcmp(mime, plain)))
						return;
					auto flags = ::fcntl(raw, F_GETFL);
					if (flags < 0 || ::fcntl(raw, F_SETFL, flags | O_NONBLOCK) < 0) return;
					self.writers_.push_back({std::move(fd), self.owned_, Clock::now() + timeout});
				},
				[](void* data, wl_data_source* source)
				{
					if (source == get(data).source_) get(data).reset_source();
				},
				[](void*, auto*) {}, [](void*, auto*) {}, [](void*, auto*, unsigned) {}};
			auto* next = wl_data_device_manager_create_data_source(manager_);
			if (!next) return false;
			reset_source();
			source_ = next;
			owned_ = std::make_shared<std::string const>(text);
			wl_data_source_add_listener(source_, &listener, this);
			wl_data_source_offer(source_, utf8);
			wl_data_source_offer(source_, plain);
			selection_.clear();
			wl_data_device_set_selection(device_, source_, serial);
			return true;
		}

		bool read(std::uint64_t ticket) override
		{
			cancel_read();
			// Cut and paste may be in the same keyboard batch, before KWin
			// echoes the new offer. Never read the previous selection instead.
			if (!selection_.mime && owned_)
			{
				local_.emplace(ticket, *owned_);
				return true;
			}
			if (!device_ || !selection_.mime) return false;
			int pipe[2];
			if (::pipe2(pipe, O_CLOEXEC) < 0) return false;
			Fd input(pipe[0]), output(pipe[1]);
			if (::fcntl(input.get(), F_SETFL, O_NONBLOCK) < 0) return false;
			wl_data_offer_receive(selection_.object, selection_.mime, output.get());
			reader_.emplace(std::move(input), session::Paste{ticket, {}}, Clock::now() + timeout);
			return true;
		}

		void watch(session::Poll& poll, std::optional<ui::Time>& until) const
		{
			auto add = [&](auto const& item, bool writing)
			{
				(void)poll.add(item.fd.get(), writing);
				if (!until || item.deadline < *until) until = item.deadline;
			};
			if (reader_) add(*reader_, false);
			if (local_) until = ui::Time{};
			for (auto& writer : writers_) add(writer, true);
		}
		std::optional<session::Paste> advance()
		{
			auto now = Clock::now();
			std::erase_if(writers_, [now](Sender& item) { return send(item, now); });
			if (local_) return std::exchange(local_, {});
			if (!reader_) return {};
			if (now < reader_->deadline)
			{
				char bytes[16384];
				auto n = ::read(reader_->fd.get(), bytes, sizeof(bytes));
				if (n < 0 && (errno == EAGAIN || errno == EINTR)) return {};
				auto& text = reader_->paste.text;
				if (n > 0 && text.size() + n <= limit)
				{
					text.append(bytes, n);
					return {};
				}
				if (n == 0)
				{
					auto paste = std::move(reader_->paste);
					reader_.reset();
					return paste;
				}
			}
			cancel_read();
			return {};
		}
	};

} // namespace retinue::wayland::detail
