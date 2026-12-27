module;
#include <cstdint>
#include <functional>
#include <csignal>
#include <deque>
#include <string>
#include <utility>
#include <uv.h>

export module retinue.daemon.warframe.alerts;

export namespace retinue::service
{
	// Desktop delivery is serialized separately from observing the feed. Reap
	// the helper even across shutdown, and bound the queue and execution time.
	class Alerts
	{
		uv_loop_t* loop_{};
		uv_process_t child_{};
		std::uint64_t deadline_{};
		std::deque<std::string> queue_;
		bool running_{};
		std::function<void(char const*)> warn_;

		void pump()
		{
			if (running_ || queue_.empty()) return;
			std::string text = std::move(queue_.front());
			queue_.pop_front();
			char const* args[]{"notify-send", "--app-name=wfgui", "--icon=wfgui", "--hint=string:desktop-entry:wfgui",
				"Warframe fissure", text.c_str(), nullptr};
			uv_process_options_t opts{};
			opts.file = args[0];
			opts.args = const_cast<char**>(args);
			opts.exit_cb = [](uv_process_t* child, std::int64_t code, int signal)
			{
				if (code || signal) static_cast<Alerts*>(child->data)->warn_("Fissure notification failed");
				finish(child);
			};
			running_ = true;
			deadline_ = uv_now(loop_) + 4000;
			child_ = {};
			child_.data = this;
			if (uv_spawn(loop_, &child_, &opts))
			{
				warn_("Could not launch notify-send");
				finish(&child_);
			}
		}
		static void finish(uv_process_t* child)
		{
			uv_close(reinterpret_cast<uv_handle_t*>(child),
				[](uv_handle_t* h)
				{
					auto& owner = *static_cast<Alerts*>(h->data);
					owner.running_ = false;
					owner.pump();
				});
		}

	public:
		void start(uv_loop_t& loop, std::function<void(char const*)> warn)
		{
			loop_ = &loop;
			warn_ = std::move(warn);
		}
		void enqueue(std::string text)
		{
			if (queue_.size() >= 64)
			{
				warn_("Fissure notification queue full");
				return;
			}
			queue_.push_back(std::move(text));
			pump();
		}
		void tick()
		{
			if (running_ && uv_now(loop_) >= deadline_ && !uv_is_closing(reinterpret_cast<uv_handle_t*>(&child_)))
				uv_process_kill(&child_, SIGKILL);
		}
		void stop()
		{
			queue_.clear();
			if (running_ && !uv_is_closing(reinterpret_cast<uv_handle_t*>(&child_))) uv_process_kill(&child_, SIGKILL);
		}
	};
} // namespace retinue::service
