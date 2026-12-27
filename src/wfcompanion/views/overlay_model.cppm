module;

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

export module retinue.wf.overlay:model;
export import retinue.wf.panels;
export import retinue.surface;
export import retinue.pictures;

export namespace retinue::wf
{
	enum class Icon
	{
		platinum,
		ducats,
		traces,
		vaulted,
		close,
		owned,
		mastered,
		subsumed
	};

	struct Art
	{
		std::filesystem::path root;
		ui::Fonts fonts;
		std::vector<paint::Asset> icons;
		paint::Asset const& operator[](Icon id) const
		{
			return icons[std::size_t(id)];
		}
	};
	using Assets = std::shared_ptr<Art const>;
	Result<Assets> open_art(std::filesystem::path root = {});

	struct Suggestion
	{
		std::uint64_t key;
		std::string name, owned, platinum, ducats;
		bool vaulted, favorite;
		bool operator==(Suggestion const&) const = default;
	};

	struct Part
	{
		std::string name;
		std::uint64_t owned, required;
		bool current;
		AssetKey source;
		session::PictureSlot picture{nullptr};
		bool operator==(Part const&) const = default;
	};

	struct Reward
	{
		std::string name;
		std::optional<unsigned> platinum, ducats, set_price;
		std::optional<bool> crafted;
		std::string stock;
		bool vaulted{}, best{};
		std::vector<Part> parts;
		bool operator==(Reward const&) const = default;
	};

	struct RelicPanel
	{
		enum class Kind
		{
			loading,
			suggestions,
			rewards,
			message
		};
		Kind kind{};
		ui::Collection<Suggestion> suggestions;
		std::vector<Reward> rewards;
		std::string traces, platinum, ducats, message;
	};
	using Panel = std::shared_ptr<RelicPanel const>;
	Panel project(Relics const&);
	std::vector<session::PictureRequest> artwork(Panel const&, Relics const&);
	Panel project(Recommendations const&);
	Panel project(std::span<RewardSlot const>, RewardContext const*);

	struct Notice
	{
		std::string title, line, hint;
		bool operator==(Notice const&) const = default;
	};

	struct Viewport
	{
		int width, height;
		double scale = 1;
		bool operator==(Viewport const&) const = default;
	};

	struct Overlay
	{
		ui::Observable<Panel> relic{nullptr};
		ui::Observable<std::optional<PriceTag>> tooltip{std::nullopt};
		ui::Observable<std::optional<Notice>> notice{std::nullopt};
		ui::Observable<bool> interactive{false};
		ui::Scroll scroll;
		ui::Observable<bool> dismissed{false};
		bool operator==(Overlay const&) const = default;
		void deactivate() const
		{
			interactive.set(false);
			scroll.release();
			scroll.set(scroll());
		}
		void dismiss() const
		{
			if (!interactive() || !relic() || relic()->kind != RelicPanel::Kind::suggestions) return;
			dismissed.set(true);
			relic.set(nullptr);
			deactivate();
		}

		[[nodiscard]] ui::ViewTree compose(Assets, Viewport, std::optional<paint::Image> background = {}) const;
	};
} // namespace retinue::wf
