// Shared by the SDK, source translator and Clang plugin. No Clang headers
// or target UI dependencies: both tools must build before scanning views.
module;
#include <string_view>

export module retinue.ui.dialect;

export namespace retinue::ui::dialect
{
	enum class Role : unsigned
	{
		content,
		view,
		retained,
		builder,
		ownedStorage,
		projectedStorage
	};

	enum class Form
	{
		builder,
		seeded,
		projected
	};
	struct Attribute
	{
		char const* name;
		Form form;
		Role role;
	};

	// Source attributes expand to the corresponding SDK type and Role. A new
	// control or modifier never needs a registration here.
	inline constexpr Attribute attributes[] = {
		{"ViewBuilder", Form::builder, Role::builder},
		{"Observable", Form::seeded, Role::ownedStorage},
		{"Binding", Form::projected, Role::projectedStorage},
	};

	constexpr Attribute const* attribute(std::string_view name)
	{
		for (auto const& item : attributes)
			if (item.name == name) return &item;
		return nullptr;
	}

	inline constexpr char entry[] = "body";
	inline constexpr char projection[] = "retinueProject";
	inline constexpr char sdk[] = "::retinue::ui::";
	inline constexpr char block[] = "::retinue::ui::ViewBuilder::buildBlock";
	inline constexpr char branch[] = "::retinue::ui::ViewBuilder::buildEither";
} // namespace retinue::ui::dialect
