#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <doctest/doctest.h>

import retinue.test;
import retinue.ui;
import retinue.layout;
import retinue.raster;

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
		Title view{.$label = model.$title};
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
		[[retinue::State]] unsigned count{seed};
		bool operator==(Counter const&) const = default;

		auto body() const
		{
			Button(std::to_string(count), [value = $count] { value.set(value() + 1); });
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
		auto tap = (*first->children[0]->children.at(0)->body)[0].op.get<Handler>()->action;
		REQUIRE(root.activate(tap));
		auto edited = take(root.update());
		CHECK((*edited->children[0]->children.at(0)->body)[1].op.get<ir::Label>()->text == "6");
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
		CHECK((*again->children[1]->children.at(0)->body)[1].op.get<ir::Label>()->text == "5");
		CHECK((*again->children[1]->children.at(0)->body)[0].op.get<Handler>()->action != tap);
	}

	struct Tint
	{
		static constexpr Color initial{0xff00ff00};
	};

	TEST_CASE("switch evaluates once and gives each case a different mounted lifetime")
	{
		struct Panel : View
		{
			Observable<int> selection;
			int* reads;
			auto body() const
			{
				switch ((++*reads, selection()))
				{
				case 0:
				case 1:
				{
					Counter{.seed = 1};
				}
				default:
				{
					Counter{.seed = 2};
				}
				}
			}
		};
		int reads{};
		Observable value(0);
		auto root = Panel{.selection = value, .reads = &reads}.mount();
		auto first = take(root.update());
		REQUIRE(first->children.size() == 1);
		value.set(1);
		CHECK(take(root.update()) == first);
		value.set(2);
		auto next = take(root.update());
		CHECK(reads == 3);
		CHECK((*next->children.at(0)->children.at(0)->body)[1].op.get<ir::Label>()->text == "2");
	}

	TEST_CASE("inherited text control styles reach nested labels and respect local overrides")
	{
		struct Style
		{
			int* visits;
			auto body(Text title, ButtonState) const
			{
				++*visits;
				return title;
			}
			auto body(Text title, bool selected, ButtonState) const
			{
				*visits += selected ? 10 : 1;
				return title;
			}
		};
		struct Controls : View
		{
			int* local;
			[[retinue::State]] bool enabled{true};
			[[retinue::FocusState]] bool editing;
			[[retinue::GestureState]] int drag;
			auto body() const
			{
				VStack()
				{
					Button("A", [] {}).focused($editing);
					Button("B", [] {}).buttonStyle(Style{local});
					Toggle("C", $enabled);
					Picker($enabled)
					{
						Text("D").tag(true);
						Text("E").tag(false);
					};
					Text(std::to_string(drag));
				};
			}
		};
		int buttons{}, toggles{}, options{}, local{};
		auto tree = Controls{.local = &local}
		                .buttonStyle(Style{&buttons})
		                .toggleStyle(Style{&toggles})
		                .pickerStyle(Style{&options})
		                .mount();
		take(tree.update());
		CHECK(buttons == 1);
		CHECK(local == 1);
		CHECK(toggles == 10);
		CHECK(options == 11);
	}
	struct Swatch : View
	{
		[[retinue::Environment]] Tint color;
		int* visits;
		bool operator==(Swatch const&) const = default;
		auto body() const
		{
			++*visits;
			return Rectangle{}.fill(color);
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

	TEST_CASE("text treatment inherits per property and explicit defaults win")
	{
		auto plain = Text("local")
		                 .minimumScaleFactor(1)
		                 .truncationMode(TruncationMode::none)
		                 .multiline(false)
		                 .multilineTextAlignment(HorizontalAlignment::leading);
		auto tree = HStack()(Text("inherited"), Text("single").multiline(false), plain)
		                .minimumScaleFactor(.75)
		                .truncationMode(TruncationMode::tail)
		                .multiline()
		                .multilineTextAlignment(HorizontalAlignment::trailing)
		                .mount();
		ir::Snapshot node = take(tree.update());
		while (node->children.size() == 1) node = node->children.front();
		REQUIRE(node->body->size() == 4);
		auto wrapped = (*node->body)[1].op.label();
		auto single = (*node->body)[2].op.label();
		auto local = (*node->body)[3].op.label();
		REQUIRE(wrapped);
		REQUIRE(single);
		REQUIRE(local);
		CHECK(wrapped->style.wrap);
		CHECK(wrapped->style.alignment == HorizontalAlignment::trailing);
		CHECK_FALSE(single->style.wrap);
		CHECK(single->style.minimum_scale == .75);
		CHECK(single->style.truncation == TruncationMode::tail);
		CHECK(local->style == Typeface{});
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

	TEST_CASE("formatted text keeps inline colors at logical byte offsets under inherited typography")
	{
		constexpr Font::Role heading{1};
		constexpr Color accent{0xff445566}, base{0xff112233};
		auto title = Text::formatted("\u00e9 {:02}", 3).appending("", base).appending(" kg", accent).appending(".");
		auto tree = HStack()(title).font(heading(18)).foregroundStyle(base).mount();
		auto node = take(tree.update());
		auto label = find_op<ir::Label>(node);
		REQUIRE(label);
		CHECK(label->text == "\u00e9 03 kg.");
		CHECK(label->style.family == 1);
		CHECK(label->style.size == 18);
		CHECK(label->style.color.at(4) == base);
		CHECK(label->style.color.at(5) == accent);
		CHECK(label->style.color.at(7) == accent);
		CHECK(label->style.color.at(8) == base);
		CHECK(heading(18).typeface(base).family == label->style.family);
	}

	TEST_CASE("inline foreground changes repaint one shaped line without remeasuring it")
	{
		using namespace retinue::compute;
		namespace paint = retinue::paint;
		struct Readout : View
		{
			Observable<Color> amount;
			auto body() const
			{
				return Text("A").appending("42", amount()).appending("B", {0xff0000ff}).foregroundStyle({0}).font(24);
			}
		};
		Observable amount(Color{0xffff0000});
		auto tree = Readout{.amount = amount}.mount();
		Executor pool{2};
		auto fonts = std::make_shared<std::vector<std::vector<paint::Face>>>();
		fonts->push_back({take(paint::Face::open("assets/fonts/roboto/Roboto-Regular.ttf"))});
		auto solve = [&](Layout previous = {})
		{
			Graph graph;
			auto result = arrange(graph, take(tree.update()), {160, 48}, fonts, std::move(previous));
			return take(test::run(pool, std::move(graph), result).second.get());
		};
		auto channels = [&](Layout const& view)
		{
			paint::Extent size{160, 48};
			paint::Output window(size);
			Graph graph;
			auto pass = take(window.prepare(take(paint::Buffer::allocate(size)), {}));
			auto product = std::move(pass).encode(graph, view->ink);
			auto frame = take(test::run(pool, std::move(graph), product).second.get());
			std::uint32_t rgb{};
			for (auto pixel : frame.buffer().pixels()) rgb |= pixel;
			return (rgb & 0xff0000 ? 4 : 0) | (rgb & 0xff00 ? 2 : 0) | (rgb & 0xff ? 1 : 0);
		};
		auto red = solve();
		REQUIRE(red->metrics->labels.size() == 1);
		auto text = red->metrics->labels.front().text;
		REQUIRE(text->lines.size() == 1);
		CHECK(text->lines.front().clusters.size() == 4);
		CHECK(channels(red) == 0b101);
		amount.set({0xff00ff00});
		auto green = solve(red);
		CHECK(green->metrics == red->metrics);
		CHECK(channels(green) == 0b011);
	}

	TEST_CASE("template images inherit foreground while original images keep their own ink")
	{
		using Mode = Image::RenderingMode;
		struct Icon : View
		{
			retinue::paint::Asset asset;
			Observable<Mode> mode;
			Observable<Color> color;
			auto body() const
			{
				return Image(asset).renderingMode(mode()).foregroundStyle(color());
			}
		};
		auto asset = take(retinue::paint::Asset::open(TEST_ART "/wfgui/ui/nav_builds.svg"));
		Observable mode(Mode::templateImage);
		Observable color(Color{0xff112233});
		auto tree = Icon{.asset = asset, .mode = mode, .color = color}.mount();
		auto masked = take(tree.update());
		auto layer = find_op<ir::Decoration>(masked);
		auto frame = find_op<ir::Frame>(masked);
		auto fill = find_op<ir::Fill>(masked);
		REQUIRE(layer);
		REQUIRE(frame);
		REQUIRE(fill);
		CHECK(layer->kind == DecorationKind::mask);
		CHECK(frame->width.minimum == asset.width());
		CHECK(frame->height.minimum == asset.height());
		CHECK(fill->color == color());
		color.set({0xff445566});
		auto updated = take(tree.update());
		auto changed = find_op<ir::Fill>(updated);
		REQUIRE(changed);
		CHECK(changed->color == color());
		mode.set(Mode::original);
		auto original = take(tree.update());
		CHECK_FALSE(find_op<ir::Decoration>(original));
		CHECK_FALSE(find_op<ir::Fill>(original));
		auto picture = find_op<ir::Picture>(original);
		REQUIRE(picture);
		REQUIRE(picture->image);
		CHECK(*picture->image == asset);
	}

	TEST_CASE("an explicitly tinted template keeps the proposed rendition and sizing")
	{
		struct Provider final : ImageProvider
		{
			mutable std::vector<unsigned> requests;
			Lease resolve(unsigned edge) const override
			{
				requests.push_back(edge);
				return std::make_shared<Observable<Pixels>>(nullptr);
			}
		};
		auto source = std::make_shared<Provider>();
		constexpr Color tint{0x80123456};
		auto tree = Image(source)
		                .scaledToFit()
		                .renderingMode(Image::RenderingMode::templateImage, tint)
		                .frame({.width = 40, .height = 32})
		                .foregroundStyle({0xff112233})
		                .mount();
		auto masked = take(tree.update());
		CHECK(source->requests == std::vector<unsigned>{40});
		auto fill = find_op<ir::Fill>(masked);
		auto picture = find_op<ir::Picture>(masked);
		REQUIRE(fill);
		REQUIRE(picture);
		CHECK(fill->color == tint);
		CHECK(picture->sizing == ir::Picture::Sizing::fit);
		CHECK_FALSE(picture->image);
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
		REQUIRE(tree.activate((*initial->children.at(0)->body)[0].op.get<Handler>()->action));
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
