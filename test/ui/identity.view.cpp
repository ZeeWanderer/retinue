#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include <doctest/doctest.h>

import retinue.test;
import retinue.ui;

namespace
{

	using namespace retinue::ui;
	using test::take;

	TEST_CASE("a binding observes only distinct writes made through it")
	{
		Observable value(std::string{"old"});
		unsigned commits{};
		auto binding = value.binding().onChange(
			[&](auto const& updated)
			{
				++commits;
				CHECK(updated == "next");
			});
		value.set("seed");
		CHECK_FALSE(binding.set("seed"));
		CHECK(binding.set("next"));
		CHECK_FALSE(binding.set("next"));
		CHECK(commits == 1);
	}

	struct Preferences
	{
		[[retinue::Observable]] std::string title{"initial"};
		[[retinue::Observable]] int unread;
	};

	struct Title : View
	{
		[[retinue::Binding]] std::string label;

		auto body() const
		{
			return Text(label);
		}
	};

	TEST_CASE("property attributes keep ordinary member access and subscribe to individual fields")
	{
		Preferences model;
		Title view{.labelSource = model.titleSource.binding()};
		auto tree = view.mount();
		auto before = take(tree.update());
		model.unread = 3;
		CHECK_FALSE(tree.pending());
		model.title = std::string{"replacement"};
		REQUIRE(tree.pending());
		CHECK(take(tree.update()) != before);
		std::string title = view.label;
		CHECK(title == "replacement");
		view.label = std::string{"through binding"};
		std::string updated = model.title;
		CHECK(updated == "through binding");
		REQUIRE(tree.pending());
		take(tree.update());
		view.label = std::string{"through binding"};
		CHECK_FALSE(tree.pending());
	}

	struct Counter : View
	{
		unsigned seed;
		bool operator==(Counter const&) const = default;

		auto body() const
		{
			auto count = state<"count">([&] { return seed; });
			return Button(std::to_string(count()), [count] { count.set(count() + 1); });
		}
	};

	struct Counters : View
	{
		Observable<std::vector<unsigned>> rows;
		auto body() const
		{
			return VStack()
			{
				ForEach(rows(), std::identity{}, [](unsigned n) { return Counter{.seed = n}; });
			};
		}
	};

	TEST_CASE("draft and action follow a key; a retired action cannot edit a new owner")
	{
		Observable rows(std::vector{5u, 7u});
		auto root = Counters{.rows = rows}.mount();
		auto first = take(root.update());
		auto tap = (*first->children[0]->body)[0].op.get<Handler>()->action;
		REQUIRE(root.activate(tap));
		auto edited = take(root.update());
		CHECK((*edited->children[0]->body)[1].op.get<ir::Label>()->text == "6");
		CHECK(edited->children[1] == first->children[1]);
		rows.set({7, 5});
		auto moved = take(root.update());
		CHECK(moved->children[1] == edited->children[0]);
		rows.set({7});
		take(root.update());
		rows.set({7, 5});
		auto again = take(root.update());
		CHECK_FALSE(root.activate(tap));
		CHECK_FALSE(root.pending());
		CHECK((*again->children[1]->body)[1].op.get<ir::Label>()->text == "5");
		CHECK((*again->children[1]->body)[0].op.get<Handler>()->action != tap);
	}

	struct Tint
	{
		static constexpr Color initial{0xff00ff00};
	};
	struct Swatch : View
	{
		int* visits;
		bool operator==(Swatch const&) const = default;
		auto body() const
		{
			++*visits;
			return Rectangle{}.fill(inherited<Tint>());
		}
	};
	struct Palette : View
	{
		Observable<Color> accent;
		int* outer;
		int* inner;
		auto body() const
		{
			return HStack()
			{
				Swatch{.visits = outer};
				Swatch{.visits = inner}.environment<Tint>({0xff0000ff});
			}
			.environment<Tint>(accent());
		}
	};

	TEST_CASE("only readers of a changed inherited value are invalidated")
	{
		int outer = 0, inner = 0;
		Observable accent(Color{0xffffffff});
		auto tree = Palette{.accent = accent, .outer = &outer, .inner = &inner}.mount();
		auto first = take(tree.update());
		CHECK(outer == 1);
		CHECK(inner == 1);
		accent.set({0xffff0000});
		auto second = take(tree.update());
		CHECK(second != first);
		CHECK(outer == 2);
		CHECK(inner == 1);
		CHECK_FALSE(tree.pending());
		auto base = Swatch{.visits = &outer}.mount();
		CHECK((*take(base.update())->body)[0].op.get<ir::Fill>()->color == Tint::initial);
	}

	TEST_CASE("equivalent output reuses the program but still refreshes subscriptions and callbacks")
	{
		struct Choice : View
		{
			Observable<bool> first;
			Observable<int> a, b;
			auto body() const
			{
				auto selected = first() ? a : b;
				return Button(std::to_string(selected()), [selected] { selected.set(42); });
			}
		};
		Observable first(true);
		Observable a(0), b(0);
		auto tree = Choice{.first = first, .a = a, .b = b}.mount();
		auto initial = take(tree.update());
		first.set(false);
		CHECK(take(tree.update()) == initial);
		a.set(5);
		CHECK_FALSE(tree.pending());
		REQUIRE(tree.activate((*initial->body)[0].op.get<Handler>()->action));
		CHECK(a() == 5);
		CHECK(b() == 42);
		CHECK(tree.pending());
	}

	TEST_CASE("a bound field keeps preedit local, writes commits through and sees external replacement")
	{
		Observable value(std::string{"initial"});
		auto tree = TextField(value.binding()).mount();
		auto root = take(tree.update());
		auto field = (*root->children.front()->body)[0].op.get<ir::Field>();
		REQUIRE(field);
		auto editor = tree.editor(field->action);
		REQUIRE(editor);
		CHECK(editor->text() == "initial");
		editor->select_all();
		REQUIRE(editor->preedit("draft", 2));
		take(tree.update());
		CHECK(value() == "initial");
		REQUIRE(editor->commit("saved"));
		CHECK(value() == "saved");
		value.set("remote");
		take(tree.update());
		CHECK(editor->text() == "remote");
		CHECK_FALSE(tree.pending());
	}

} // namespace
