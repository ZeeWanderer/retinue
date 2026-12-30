#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <doctest/doctest.h>

import retinue.test;
import retinue.surface;

namespace
{

	using namespace retinue::ui;
	using namespace retinue::compute;
	using test::take;

	TEST_CASE("integer steppers respect the increment grid and publish only explicit changes")
	{
		IntegerSteps lots{3, 11, 3};
		CHECK_FALSE(lots.next("3", false));
		CHECK_FALSE(lots.next("9", true));
		CHECK(lots.next("7", true) == 9);
		CHECK(lots.next("7", false) == 6);
		CHECK(lots.next("6", false) == 3);
		CHECK(lots.next("0", true) == 3);
		CHECK(lots.next("9999999999999999", false) == 9);
		CHECK(lots.next("6x", true) == 3);
		CHECK(lots.next("", false) == 3);
		IntegerSteps empty{3, 2, 3};
		CHECK_FALSE(empty.next("5", true));
		IntegerSteps ranks{0, 10};
		Observable<std::string> draft{""};
		unsigned changes{};
		auto binding = draft.binding().onChange([&](auto const&) { ++changes; });
		REQUIRE(ranks.apply(binding, true));
		CHECK(draft() == "0");
		CHECK_FALSE(ranks.apply(binding, false));
		CHECK(changes == 1);
		CHECK(ranks.apply(binding, true));
		CHECK(changes == 2);
		CHECK(draft() == "1");
	}

	TEST_CASE("a draft, cancellation and changes of selection never notify committed text readers")
	{
		struct search : View
		{
			TextInput model;
			search(TextInput model) : model(model) {}
			bool operator==(search const&) const = default;
			auto body() const
			{
				return Text(model.text());
			}
		};
		TextInput edit;
		REQUIRE(edit.set("alpha beta"));
		auto consumer = search(edit).mount();
		auto field = TextField(edit).mount();
		REQUIRE(consumer.update());
		REQUIRE(field.update());
		edit.focus(true);
		REQUIRE(edit.select({10, 6}));
		REQUIRE(edit.preedit("new", 1));
		REQUIRE(field.pending());
		auto active = take(field.update());
		auto shown = (*active->body)[0].op.get<ir::Field>();
		REQUIRE(shown);
		CHECK(shown->label.text == "alpha new");
		CHECK(shown->selection == (Selection{7, 7}));
		CHECK(shown->marked == (Selection{6, 9}));
		CHECK(edit.text() == "alpha beta");
		CHECK_FALSE(consumer.pending());
		edit.cancel();
		CHECK(edit.selection() == (Selection{10, 6}));
		CHECK(edit.selected() == "beta");
		CHECK_FALSE(consumer.pending());
		REQUIRE(edit.preedit("replacement"));
		REQUIRE(edit.commit("gamma"));
		CHECK(edit.text() == "alpha gamma");
		CHECK(edit.selection() == (Selection{11, 11}));
		CHECK_FALSE(edit.composing());
		CHECK(consumer.pending());
	}

	template <class T>
	T const* find_op(ir::Snapshot const& region)
	{
		for (std::size_t i = 0; i < region->body->size(); ++i)
			if (auto op = (*region->body)[i].op.get<T>()) return op;
		for (auto& child : region->children)
			if (auto op = find_op<T>(child)) return op;
		return nullptr;
	}

	TEST_CASE("numeric edits publish complete values without replacing focused drafts or preedit")
	{
		Observable<int> value{12};
		std::vector<int> writes;
		auto binding = value.binding().onChange([&](int n) { writes.push_back(n); });
		auto tree = TextField(binding, {.size = 14}).prompt(Text("Count")).mount();
		auto initial = take(tree.update());
		auto field = find_op<ir::Field>(initial);
		REQUIRE(field);
		CHECK(field->label.text == "12");
		auto edit = tree.editor(field->action);
		REQUIRE(edit);
		edit->focus(true);
		edit->select_all();
		REQUIRE(edit->erase());
		auto empty = take(tree.update());
		REQUIRE(find_op<ir::Label>(empty));
		CHECK(value() == 12);
		REQUIRE(edit->commit("-"));
		REQUIRE(edit->preedit("02", 1));
		auto marked = take(tree.update());
		auto shown = find_op<ir::Field>(marked);
		REQUIRE(shown);
		CHECK(shown->label.text == "-02");
		CHECK(shown->marked == (Selection{1, 3}));
		CHECK(writes.empty());
		REQUIRE(edit->commit("02"));
		CHECK(value() == -2);
		REQUIRE(edit->select({1, 2}));
		REQUIRE(edit->preedit("3"));
		take(tree.update());
		CHECK(tree.editor(field->action) == edit);
		CHECK(edit->text() == "-02");
		CHECK(edit->selected() == "0");
		CHECK(edit->composing());
		edit->cancel();
		REQUIRE(edit->commit("0"));
		REQUIRE(edit->commit("x"));
		take(tree.update());
		CHECK(edit->text() == "-0x2");
		CHECK(value() == -2);
		edit->focus(false);
		CHECK(edit->text() == "-2");
		CHECK_FALSE(edit->focused());
		REQUIRE(writes.size() == 1);
		CHECK(writes.front() == -2);
	}

	TEST_CASE("numeric drafts follow a projected property, not its callback or formatted spelling")
	{
		struct Pair
		{
			int first{}, second{};
		};
		Observable<Pair> pair{{5, 5}};
		unsigned old_writes{}, new_writes{};
		TextInput edit;
		edit.sync(pair.binding<&Pair::first>().onChange([&](int) { ++old_writes; }));
		edit.focus(true);
		REQUIRE(edit.set("005"));
		REQUIRE(edit.preedit("4"));
		edit.sync(pair.binding<&Pair::first>().onChange([&](int) { ++new_writes; }));
		CHECK(edit.text() == "005");
		CHECK(edit.composing());
		REQUIRE(edit.commit("4"));
		CHECK(pair->first == 54);
		CHECK(old_writes == 0);
		CHECK(new_writes == 1);
		pair.binding<&Pair::second>().set(54);
		edit.focus(false);
		CHECK(edit.text() == "54");
		edit.focus(true);
		REQUIRE(edit.preedit("2"));
		edit.sync(pair.binding<&Pair::second>());
		CHECK_FALSE(edit.composing());
		REQUIRE(edit.commit("3"));
		CHECK(pair->first == 54);
		CHECK(pair->second == 543);
		CHECK(new_writes == 1);
	}

	TEST_CASE("numeric submit normalizes once before actions and rejects invalid or marked drafts")
	{
		Observable<double> value{1.5};
		unsigned writes{}, submits{};
		auto binding = value.binding().onChange([&](double) { ++writes; });
		std::optional<TextInput> edit;
		std::string submitted;
		auto tree = TextField(binding)
		                .onSubmit(
							[&]
							{
								++submits;
								submitted = edit->text();
							})
		                .mount();
		auto initial = take(tree.update());
		auto field = find_op<ir::Field>(initial);
		REQUIRE(field);
		edit = tree.editor(field->action);
		REQUIRE(edit);
		edit->focus(true);
		REQUIRE(edit->set("02.50"));
		take(tree.update());
		CHECK(value() == 2.5);
		CHECK(edit->text() == "02.50");
		REQUIRE(tree.submit(field->action, *edit));
		CHECK(submitted == "2.5");
		CHECK(edit->focused());
		REQUIRE(edit->preedit("0"));
		REQUIRE(tree.submit(field->action, *edit));
		CHECK(edit->composing());
		edit->cancel();
		for (auto invalid : {"2e", "3.2x", "1e9999", "nan", "-inf", ""})
		{
			REQUIRE(edit->set(invalid));
			take(tree.update());
			CHECK(edit->text() == invalid);
			REQUIRE(tree.submit(field->action, *edit));
			CHECK(edit->text() == "2.5");
		}
		CHECK(value() == 2.5);
		CHECK(writes == 1);
		CHECK(submits == 1);
	}

	TEST_CASE("external numeric replacement wins over local text and does not echo through the binding")
	{
		Observable<unsigned> value{7};
		unsigned writes{};
		auto binding = value.binding().onChange(
			[&](unsigned n)
			{
				++writes;
				if (n > 10) value.set(10);
			});
		auto tree = TextField(binding).mount();
		auto initial = take(tree.update());
		auto field = find_op<ir::Field>(initial);
		REQUIRE(field);
		auto edit = tree.editor(field->action);
		REQUIRE(edit);
		edit->focus(true);
		REQUIRE(edit->set("-1"));
		REQUIRE(edit->set("999999999999999999999999"));
		CHECK(value() == 7);
		REQUIRE(tree.submit(field->action, *edit));
		CHECK(edit->text() == "7");
		REQUIRE(edit->set("8x"));
		REQUIRE(edit->preedit("1"));
		value.set(9);
		take(tree.update());
		CHECK(edit->text() == "9");
		CHECK(edit->selection() == (Selection{1, 1}));
		CHECK_FALSE(edit->composing());
		CHECK(edit->focused());
		CHECK(writes == 0);
		REQUIRE(edit->set("012"));
		take(tree.update());
		CHECK(edit->text() == "10");
		CHECK(writes == 1);
		CHECK_FALSE(tree.pending());
		REQUIRE(edit->set(""));
		value.set(3);
		edit->focus(false);
		CHECK(edit->text() == "3");
		CHECK(writes == 1);
	}

	TEST_CASE("a bound prompt follows presentation without replacing the editor or writing its value")
	{
		Observable<std::string> value{""};
		unsigned writes{};
		auto binding = value.binding().onChange([&](auto const&) { ++writes; });
		auto tree = TextField(binding).prompt(Text("Min").font(12), Alignment::center).mount();
		auto initial = take(tree.update());
		auto field = find_op<ir::Field>(initial);
		REQUIRE(field);
		auto editor = tree.editor(field->action);
		REQUIRE(editor);
		auto layer = find_op<ir::Decoration>(initial);
		REQUIRE(layer);
		CHECK(layer->alignment == Alignment::center);
		auto check = [&](std::string_view displayed, bool marked = false)
		{
			auto snapshot = take(tree.update());
			auto input = find_op<ir::Field>(snapshot);
			REQUIRE(input);
			CHECK(input->action == field->action);
			CHECK(input->label.text == displayed);
			CHECK(input->marked.has_value() == marked);
			auto hint = find_op<ir::Label>(snapshot);
			if (displayed.empty())
			{
				REQUIRE(hint);
				CHECK(hint->text == "Min");
				CHECK(hint->style.size == 12);
			}
			else CHECK_FALSE(hint);
		};
		check("");
		editor->focus(true);
		check("");
		REQUIRE(editor->preedit("draft", 2));
		check("draft", true);
		CHECK(value().empty());
		CHECK(editor->selection() == Selection{});
		editor->cancel();
		check("");
		CHECK(writes == 0);
		REQUIRE(editor->preedit("next"));
		REQUIRE(editor->commit("42"));
		check("42");
		CHECK(value() == "42");
		value.set("");
		check("");
		CHECK(writes == 1);
	}

	TEST_CASE("a search prompt leaves fitted width, hit testing, caret and scroll to the editor")
	{
		Executor pool(2);
		Fonts fonts = std::make_shared<std::vector<std::vector<retinue::paint::Face>>>(
			std::vector<std::vector<retinue::paint::Face>>{
				{take(retinue::paint::Face::open("assets/fonts/roboto/Roboto-Regular.ttf"))}});
		auto solve = [&](ViewTree& tree, Layout prior = {})
		{
			Graph graph;
			auto layout = arrange(graph, take(tree.update()), {180, 30}, fonts, std::move(prior));
			return take(test::run(pool, std::move(graph), layout).second.get());
		};
		TextInput edit;
		edit.focus(true);
		TextFieldStyle style{.fit = ContentWidth{48, 80, 11}};
		auto plain = TextField(edit).textFieldStyle(style).mount();
		auto prompted = TextField(edit).prompt(Text("A long search prompt")).textFieldStyle(style).mount();
		auto base = solve(plain);
		auto shown = solve(prompted);
		auto layer = find_op<ir::Decoration>(shown->program);
		REQUIRE(layer);
		CHECK(layer->alignment == Alignment::leading);
		REQUIRE(find_op<ir::Label>(shown->program));
		CHECK(shown->size == (Size{48, 30}));
		CHECK(shown->size == base->size);
		auto hit = shown->pick({40, 15}).control;
		auto reference = base->pick({40, 15}).control;
		REQUIRE(hit);
		REQUIRE(reference);
		CHECK(hit->target.handler.role == Role::editor);
		CHECK(hit->caret() == reference->caret());
		CHECK(hit->place(edit, {40, 15}));
		CHECK(edit.selection() == Selection{});
		REQUIRE(edit.preedit("a long line of marked search text"));
		auto marked = solve(prompted, shown);
		auto original = solve(plain, base);
		CHECK(marked->size == original->size);
		CHECK_FALSE(find_op<ir::Label>(marked->program));
		auto next = marked->locate(hit->target).control;
		auto expected = original->locate(reference->target).control;
		REQUIRE(next);
		REQUIRE(expected);
		REQUIRE(next->field);
		REQUIRE(expected->field);
		CHECK(next->field->marked);
		CHECK(next->field->offset.x < 0);
		CHECK(next->field->offset == expected->field->offset);
		CHECK(next->caret() == expected->caret());
		edit.cancel();
		auto restored = solve(prompted, marked);
		CHECK(find_op<ir::Label>(restored->program));
		CHECK(restored->size == shown->size);
		CHECK(restored->locate(hit->target).control.has_value());
	}

	TEST_CASE("secure field layout contains only masked graphemes including preedit and selection")
	{
		TextInput password(TextMode::secure);
		REQUIRE(password.set("a"
							 "e\xcc\x81"
							 "b"));
		REQUIRE(password.select({4, 1}));
		auto view = TextField(password).mount();
		auto published = take(view.update());
		auto shown = (*published->body)[0].op.get<ir::Field>();
		REQUIRE(shown);
		std::string mask = "\xe2\x80\xa2";
		CHECK(shown->label.text == mask + mask + mask);
		CHECK(shown->selection == (Selection{6, 3}));
		REQUIRE(password.preedit("XY", 1));
		published = take(view.update());
		shown = (*published->body)[0].op.get<ir::Field>();
		REQUIRE(shown);
		CHECK(shown->label.text == mask + mask + mask + mask);
		CHECK(shown->selection == (Selection{6, 6}));
		CHECK(shown->marked == (Selection{3, 9}));
		password.cancel();
		REQUIRE(password.commit("new"));
		CHECK(password.text() == "anewb");
	}

	TEST_CASE("rebinding a search field preserves selection and writes through the current binding")
	{
		Observable<std::string> first{"abc"}, second{"abc"};
		TextInput editor;
		auto field = editor.bound(first.binding());
		field.focus(true);
		REQUIRE(field.select({1, 2}));
		auto next = editor.bound(second.binding());
		CHECK(next.focused());
		CHECK(next.selected() == "b");
		REQUIRE(next.commit("X"));
		CHECK(first() == "abc");
		CHECK(second() == "aXc");
		CHECK(editor.text() == "aXc");
	}

	TEST_CASE("editing is grapheme-safe before the next layout and malformed insertions are atomic")
	{
		TextInput edit;
		REQUIRE(edit.set("a"
						 "e\xcc\x81"
						 "b"));
		CHECK_FALSE(edit.select({1, 2}));
		edit.move(Cursor::back);
		edit.move(Cursor::back, true);
		CHECK(edit.selection() == (Selection{4, 1}));
		CHECK(edit.selected() == "e\xcc\x81");
		CHECK_FALSE(edit.commit("\xc3"));
		CHECK_FALSE(edit.commit("\n"));
		CHECK_FALSE(edit.preedit("e\xcc\x81", 1));
		CHECK(edit.selection() == (Selection{4, 1}));
		REQUIRE(edit.erase());
		CHECK(edit.text() == "ab");
		REQUIRE(edit.commit("\xcc\x81"));
		CHECK(edit.selection() == (Selection{3, 3}));
		REQUIRE(edit.erase());
		CHECK(edit.text() == "b");
		edit.select_all();
		REQUIRE(edit.erase());
		CHECK(edit.text().empty());
		edit.move(Cursor::forward);
		CHECK(edit.selection() == Selection{});
	}

	TEST_CASE("the accepted field drives pointer hit, drag selection and candidate position")
	{
		struct page : View
		{
			TextInput edit;
			page(TextInput edit) : edit(edit) {}
			bool operator==(page const&) const = default;
			auto body() const
			{
				return TextField(edit, {.size = 15}).frame({78, 30}).padding(6);
			}
		};
		Executor pool(2);
		Fonts fonts = std::make_shared<std::vector<std::vector<retinue::paint::Face>>>(
			std::vector<std::vector<retinue::paint::Face>>{
				{take(retinue::paint::Face::open("assets/fonts/roboto/Roboto-Regular.ttf"))}});
		Surface surface({180, 84}, 2);
		TextInput edit;
		REQUIRE(edit.set("a long line of search text"));
		edit.focus(true);
		auto root = page(edit).mount();
		auto display = [&]
		{
			Graph g;
			auto target = take(surface.draw(
				g, take(retinue::paint::Buffer::allocate({180, 84})), take(root.update()), {90, 42}, fonts));
			auto frame = take(test::run(pool, std::move(g), target).second.get());
			REQUIRE(surface.present(frame, [](auto&, auto&) noexcept { return true; }));
		};
		display();
		auto& in = surface.input();
		REQUIRE(in.tab());
		REQUIRE(in.focus());
		auto old = *in.focus();
		CHECK(old.target.handler.role == Role::editor);
		REQUIRE(old.caret());
		CHECK(old.caret()->right() <= old.visible.right());
		CHECK(old.caret()->y + old.caret()->height / 2 == doctest::Approx(21.));
		REQUIRE(old.field);
		CHECK(old.field->offset.x < 0);
		auto layout = surface.accepted()->children[0]->metrics;
		auto first = in.press({12, 12});
		REQUIRE(first.control);
		CHECK(first.control->place(edit, {12, 12}));
		auto next = in.move({110, 12});
		REQUIRE(next.control);
		CHECK(next.control->place(edit, {110, 12}, true));
		CHECK_FALSE(edit.selected().empty());
		CHECK_FALSE(in.release({110, 12}));
		display();
		CHECK(surface.accepted()->children[0]->metrics == layout);
		REQUIRE(edit.set("new"));
		CHECK_FALSE(old.place(edit, {10, 12}));
		display();
		REQUIRE(in.focus());
		CHECK(in.focus()->place(edit, {6, 12}));
		CHECK(edit.selection() == Selection{});
	}

} // namespace
