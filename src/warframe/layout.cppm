module;

#include <array>
#include <cstdint>
#include <expected>
#include <initializer_list>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

export module retinue.warframe.layout;
export import retinue.checks;
export import retinue.image;
import retinue.pattern;

export namespace retinue::warframe::layout
{
	using image::Rva;
	using Offset = std::uint32_t;

	struct Registry
	{
		Rva address;
		Offset vector;
		std::uint32_t rules;
	};
	struct Account
	{
		Registry registry;
		Rva selector, getter, begin, end;
		Offset profiles, slot;
		bool packed;
		Offset preferred, alternate;
	};
	struct Http
	{
		Rva manager;
		Offset table, item, body;
	};
	struct Resources
	{
		Rva blocks;
		Offset type, holder, parent, prefix, leaf;
		bool operator==(Resources const&) const = default;
	};
	enum class QuantityMode
	{
		xor_address,
		subtract_address,
		negated
	};
	struct Quantity
	{
		QuantityMode mode;
		std::uint32_t count_mask, check_mask, rotation, shift;
	};
	struct Inventory
	{
		Registry registry;
		Resources resources;
		Rva profile;
		Offset sync, misc, recipes, pending;
		Quantity quantity;
	};
	struct Store
	{
		Offset category, resource, description, flags, exclusion, start, expiry;
	};
	struct Manifests
	{
		Offset store, store_stride, variants, variant_stride, modes;
	};
	struct Equipment
	{
		Registry registry;
		Resources resources;
		Store store;
		Manifests manifests;
		Rva items, variants, weapon, time;
	};
	struct Weapon
	{
		Resources resources;
		Rva descriptor, caller;
		Offset count_slot, index_slot;
	};
	struct Accessors
	{
		Rva count, index;
		Offset vector, stride, holder, target, count_bytes, index_bytes;
	};
	Result<Weapon> weapon(image::Image const&);
	Result<Accessors> accessors(image::Image const&, Rva count, Rva index);
	struct Damage
	{
		Rva hud, native, flash, mode;
		Rva hud_constructor, native_constructor, initializer, getter, writer, consumer, updater;
	};
	Result<Damage> damage(image::Image const&);
	struct Tables
	{
		Rva primary, secondary;
		bool operator==(Tables const&) const = default;
	};
	struct Display
	{
		Rva registry, descriptor, vtable;
		Tables root, container, text;
		std::optional<Offset> name;
		Offset children, label;
		bool tagged;
		Offset text_size() const
		{
			return label + (tagged ? 16 : 8);
		}
	};
	struct Geometry
	{
		Offset matrix, parent, control, name, alpha, flags;
		std::map<Rva, Offset> leaves, rectangles;
	};
	struct Bindings
	{
		Result<Account> account;
		Result<Http> http;
		Result<Inventory> inventory;
		Result<Equipment> equipment;
		Result<Display> display;
		Result<Geometry> geometry;
	};
	Bindings discover(image::Image const& image);
	image::Checks compatibility(Result<image::Image> const& image);
	void check_movies(std::string const& path, image::Checks& checks);
} // namespace retinue::warframe::layout

namespace retinue::warframe::layout::detail
{
	using namespace image;

	// Repeated calls can prove the same binding. Contradictory operands cannot.
	template <class T>
	class Agreement
	{
		std::optional<T> found_;
		bool conflict_{};

	public:
		bool add(T value)
		{
			if (found_ && *found_ != value) conflict_ = true;
			else found_ = value;
			return !conflict_;
		}
		Result<T> require(Bytes label) const
		{
			if (conflict_) return fail(Errc::decode, "conflicting Warframe binding evidence");
			if (!found_) return std::unexpected(Error{Errc::decode, label});
			return *found_;
		}
	};

	inline Result<Site> match(Section code, Pattern const& pattern, Bytes label, auto accept)
	{
		std::optional<Site> result;
		bool conflict = false;
		pattern.each(code,
			[&](Site const& site)
			{
				if (!accept(site)) return true;
				if (result && result->operands != site.operands) conflict = true;
				else result = site;
				return !conflict;
			});
		if (conflict) return fail(Errc::decode, "inconsistent Warframe operands");
		if (!result) return std::unexpected(Error{Errc::decode, label});
		return *result;
	}

	inline Result<Site> match(Section code, Pattern const& pattern, Bytes label)
	{
		return match(code, pattern, label, [](Site const&) { return true; });
	}

	inline bool named(Image const& image, Rva at, Bytes label)
	{
		auto name = image.tail(at);
		return name.size() > label.size() && name.starts_with(label) && !name[label.size()];
	}

	struct Field
	{
		Offset at, width;
	};
	inline bool separate(std::initializer_list<Field> fields, Offset min, Offset max, Offset alignment = 0)
	{
		for (auto i = fields.begin(); i != fields.end(); ++i)
		{
			if (i->at < min || i->at >= max || i->at % (alignment ? alignment : i->width)) return false;
			for (auto j = fields.begin(); j != i; ++j)
				if (i->at < j->at + j->width && j->at < i->at + i->width) return false;
		}
		return true;
	}

	struct Descriptor
	{
		Rva address, constructor;
		bool operator==(Descriptor const&) const = default;
	};
	enum Type
	{
		profile,
		store_manifest,
		variants,
		weapon,
		store_item,
		flash,
		hud,
		hud_status,
		type_count
	};
	struct Descriptors
	{
		std::array<Agreement<Descriptor>, type_count> entries;
		std::array<Agreement<Rva>, type_count> constructors;
		Result<Descriptor> get(Type type) const
		{
			return entries[type].require("missing named resource descriptor");
		}
	};
	Descriptors registrations(Image const&);
	Result<Damage> damage(Image const&, Descriptors const&);
	bool class_table(Image const&, Rva, unsigned entries);
	Result<Rva> flash_class(Image const&, Descriptors const&);

	struct Header
	{
		Offset type, holder, prefix, leaf;
		Rva blocks;
	};
	struct Index
	{
		Image const& pe;
		Result<Registry> registry;
		Descriptors descriptors;
		Result<Header> header;

		Result<Resources> resources(Descriptor d) const;
	};
	Result<Account> account(Index const&);
	Result<Http> http(Image const&);
	Result<Inventory> inventory(Index const&);
	Result<Equipment> equipment(Index const&);
	Result<Weapon> attachments(Index const&);
	struct Movie
	{
		Display tables;
		Rva constructor;
	};
	Result<Movie> display(Index const&);
	Result<Geometry> geometry(Image const&, Movie const&);
} // namespace retinue::warframe::layout::detail
