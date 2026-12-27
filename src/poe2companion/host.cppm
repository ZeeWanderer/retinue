module;
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <filesystem>

export module retinue.poe2.companion.host;
export import retinue.poe2.companion.overlay;
export import retinue.launch;

export namespace retinue::poe2::companion
{
	struct Handoff
	{
		Visibility visibility;
		std::optional<PlayerPosition> player;
		LiveInterests interests;
		bool away{}, report{};

		static Result<std::string> encode(Client const&, Model const&);
		static Result<Handoff> decode(std::string_view);
		void restore(Model&, Time);
	};

	class Host
	{
		struct Desktop;
		compute::Executor& pool_;
		Panels panels_;
		std::unique_ptr<Desktop> desktop_;
		session::Operation<int> chime_;
		void sound();
		std::uint64_t scope_{};
		Time retry_{};
		bool enabled_;
		Handoff prior_;
		Time confirm_by_{};

	public:
		Host(compute::Executor&, Workspace, bool enabled, Handoff prior = {});
		~Host();
		bool holding() const;
		Result<std::string> checkpoint(Client const&) const;
		void release();
		void recover(Time);
		Status advance(Client&, Time);
		Status wait(session::Poll&, std::optional<Time>);
	};
	Status preview(std::string_view name, std::filesystem::path const& output);
} // namespace retinue::poe2::companion
