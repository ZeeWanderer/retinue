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
		projectedStorage,
		mountedStorage
	};

	enum class Form
	{
		builder,
		seeded,
		projected,
		state,
		focus,
		gesture,
		environment
	};
	struct Attribute
	{
		char const* name;
		Form form;
		Role role;
	};

	// Source attributes expand to the corresponding SDK type and Role. A new
	// control or modifier never needs a registration here.
	inline constexpr char builder[] = "ViewBuilder";
	inline constexpr Attribute attributes[] = {
		{builder, Form::builder, Role::builder},
		{"Observable", Form::seeded, Role::ownedStorage},
		{"Binding", Form::projected, Role::projectedStorage},
		{"State", Form::state, Role::mountedStorage},
		{"FocusState", Form::focus, Role::mountedStorage},
		{"GestureState", Form::gesture, Role::mountedStorage},
		{"Environment", Form::environment, Role::mountedStorage},
	};

	constexpr Attribute const* attribute(std::string_view name)
	{
		for (auto const& item : attributes)
			if (item.name == name) return &item;
		return nullptr;
	}

	inline constexpr char entry[] = "body";
	inline constexpr char identity[] = "self";
	inline constexpr char projection[] = "retinueProject";
	inline constexpr char sdk[] = "::retinue::ui::";
	inline constexpr char keyPath[] = "::retinue::ui::KeyPath";
	inline constexpr char block[] = "::retinue::ui::ViewBuilder::buildBlock";
	inline constexpr char operand[] = "::retinue::ui::ViewBuilder::buildOperand";
	// Only value-producing prefixes may be separated from a modifier chain.
	// Leave borrowed objects and arbitrary C++ temporary lifetimes alone.
	constexpr bool value_prefix(std::string_view type, std::string_view member)
	{
		return (type == "Rectangle" || type == "Circle" || type == "RoundedRectangle") && member == "fill";
	}
	inline constexpr char branch[] = "::retinue::ui::ViewBuilder::buildEither";
	inline constexpr char selection[] = "::retinue::ui::ViewBuilder::buildSwitch";
} // namespace retinue::ui::dialect
