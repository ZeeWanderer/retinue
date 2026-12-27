#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <doctest/doctest.h>

import retinue.test;
import retinue.layout;

namespace
{
	using namespace retinue::ui;
	using namespace retinue::compute;
	using test::take;

	Layout solve(ViewTree& tree, Layout prior = {})
	{
		Executor pool{2};
		Graph graph;
		auto result = arrange(graph, take(tree.update()), {100, 100}, {}, std::move(prior));
		return take(test::run(pool, std::move(graph), result).second.get());
	}

	struct Tag : View
	{
		int id;
		bool operator==(Tag const&) const = default;
		auto body() const
		{
			return Rectangle{}.fill({0xffffffff}).frame({.width = 10, .height = 10}).wrap(Handler{{unsigned(id)}});
		}
	};

	namespace app
	{
		template <int space>
		auto strip()
		{
			return HStack({.spacing = space});
		}
	} // namespace app

	TEST_CASE("a custom container uses trailing syntax without compiler registration")
	{
		struct Page : View
		{
			bool show;
			auto body() const
			{
				return app::strip<3>()
				{
					Tag{.id = 1};
					if (show)
					{
						Tag{.id = 2};
					}
				}
				.padding(1);
			}
		};
		auto tree = Page{.show = true}.mount();
		auto first = solve(tree);
		CHECK(first->size == (Size{25, 12}));
		CHECK(first->hit({15, 2}) == Action{2});
	}

	TEST_CASE("block syntax branches splice siblings, retain trailing identity and observe only selected input")
	{
		struct Page : View
		{
			Observable<int> mode, hidden;
			auto body() const
			{
				return HStack({.spacing = 3})
				{
					if (auto selected = mode(); selected == 1)
					{
						int id = selected;
						Tag local{.id = id};
						local;
						if (hidden())
						{
							Tag{.id = 2};
						}
					}
					else if (selected == 2)
					{
						constexpr auto delta = 1;
						Tag{.id = selected + delta};
					}
					else
					{
						Tag{.id = 4};
					}
					Tag{.id = 5};
				}
				.padding(1);
			}
		};
		Observable mode(0), hidden(0);
		auto tree = Page{.mode = mode, .hidden = hidden}.mount();
		auto first = solve(tree);
		CHECK(first->size == (Size{25, 12}));
		CHECK(first->hit({2, 2}) == Action{4});
		hidden.set(1);
		CHECK_FALSE(tree.pending());
		mode.set(1);
		auto next = solve(tree, first);
		CHECK(next->size == (Size{38, 12}));
		CHECK(next->hit({15, 2}) == Action{2});
		CHECK(next->hit({28, 2}) == Action{5});
		CHECK(first->children.back() == next->children.back());
		CHECK(first->program->body->code.data() == next->program->body->code.data());
		hidden.set(0);
		CHECK(tree.pending());
		mode.set(2);
		CHECK(solve(tree, next)->hit({2, 2}) == Action{3});
	}

	TEST_CASE("builder helpers emit siblings and scale stays within its layout boundary")
	{
		struct Page : View
		{
			Observable<double> zoom;
			[[retinue::ViewBuilder]]
			auto pair(bool show) const
			{
				Tag{.id = 1};
				if (show)
				{
					Tag{.id = 2}.layoutScale(.5);
				}
			}
			auto body() const
			{
				return HStack({.spacing = 1, .alignment = VerticalAlignment::top})
				{
					HStack({.spacing = 2, .alignment = VerticalAlignment::bottom})
					{
						pair(true);
					}
					.padding(1).layoutScale(zoom());
					Tag{.id = 3};
				};
			}
		};
		Observable zoom(2.);
		auto tree = Page{.zoom = zoom}.mount();
		auto first = solve(tree);
		CHECK(first->size == (Size{49, 24}));
		CHECK(first->hit({3, 3}) == Action{1});
		CHECK_FALSE(first->hit({27, 7}));
		CHECK(first->hit({27, 13}) == Action{2});
		CHECK(first->hit({40, 1}) == Action{3});
		zoom.set(1.);
		auto next = solve(tree, first);
		CHECK(next->size == (Size{30, 12}));
		CHECK(next->hit({14, 7}) == Action{2});
		CHECK(next->hit({21, 1}) == Action{3});
		zoom.set(0.);
		CHECK_FALSE(tree.update());
	}

	struct Tile
	{
		auto body(auto content) const
		{
			return std::move(content).padding(Edge::horizontal, 1).background({0xff332211});
		}
	};

	TEST_CASE("fractional scaling does not wrap an exact fit but still wraps a subpixel excess")
	{
		struct Row : View
		{
			double limit;
			auto body() const
			{
				return HFlow({.spacing = 1})
				{
					Tag{.id = 1}.width(8.8);
					Tag{.id = 2}.width(8.8);
					Tag{.id = 3}.width(8.8);
					Tag{.id = 4}.width(8.8);
					Tag{.id = 5}.width(8.8);
				}
				.width(limit).layoutScale(1.2);
			}
		};
		auto exact = Row{.limit = 48}.mount();
		auto short_by_fraction = Row{.limit = 47.999}.mount();
		CHECK(solve(exact)->size.height == doctest::Approx(12));
		CHECK(solve(short_by_fraction)->size.height == doctest::Approx(24));
	}

	TEST_CASE("wrapped rows use compiled proposals; translation reuses metrics and moves routes")
	{
		struct Board : View
		{
			Observable<double> x;
			auto body() const
			{
				return HFlow({.spacing = 3, .lineSpacing = 5})
				{
					Tag{.id = 1};
					Tag{.id = 2};
					Tag{.id = 3};
				}
				.width(23).modifier(Tile{}).offset({x(), 0});
			}
		};
		Observable x(0.);
		auto tree = Board{.x = x}.mount();
		auto first = solve(tree);
		CHECK(first->size == (Size{25, 25}));
		CHECK(first->hit({2, 16}) == Action{3});
		CHECK(first->children[0]->proposal.width == 23);
		CHECK_FALSE(first->children[0]->proposal.height);
		CHECK(first->program->body->constraints.size() == 6);
		x.set(20);
		auto second = solve(tree, first);
		CHECK(second->metrics == first->metrics);
		CHECK_FALSE(second->hit({2, 16}));
		CHECK(second->hit({22, 16}) == Action{3});
		CHECK(second->ink->bounds().x == 20);
	}

	TEST_CASE("scoped defaults do not override explicit styles or leak across views")
	{
		struct Caption : View
		{
			auto body() const
			{
				return HStack()
				{
					Text(R"(a; { HStack() { } })");
					Text("b").font(11).foregroundStyle({0xff778899});
				}
				.padding(8).font(20).foregroundStyle({0xff112233});
			}
		};
		auto tree = Caption{}.mount();
		auto node = take(tree.update());
		while (node->children.size() == 1) node = node->children.front();
		REQUIRE(node->body->size() == 4);
		auto a = (*node->body)[2].op.label();
		auto b = (*node->body)[3].op.label();
		REQUIRE(a);
		REQUIRE(b);
		CHECK(a->style.size == 20);
		CHECK(a->style.color.argb == 0xff112233);
		CHECK(b->style.size == 11);
		CHECK(b->style.color.argb == 0xff778899);
	}

	TEST_CASE("changing explicit identity replaces local state even at a fixed position")
	{
		struct Draft : View
		{
			int initial;
			auto body() const
			{
				return Text(std::to_string(state<"draft">(initial)()));
			}
		};
		struct Page : View
		{
			Observable<int> seed, key;
			auto body() const
			{
				return Draft{.initial = seed()}.id(key());
			}
		};
		Observable seed(1), key(1);
		auto tree = Page{.seed = seed, .key = key}.mount();
		auto first = take(tree.update())->children[0];
		seed.set(2);
		CHECK(take(tree.update())->children[0]->identity == first->identity);
		key.set(2);
		auto next = take(tree.update())->children[0];
		CHECK(next->identity != first->identity);
		CHECK((*next->body)[0].op.label()->text == "2");
	}

	TEST_CASE("two-way property projections ignore unrelated aggregate writes")
	{
		struct Form
		{
			std::string title;
			int rank;
		};
		Observable form(Form{"a", 0});
		auto title = form.binding<&Form::title>();
		auto tree = TextField(title).mount();
		take(tree.update());
		form.update(
			[](auto& f)
			{
				++f.rank;
				return true;
			});
		CHECK_FALSE(tree.pending());
		form.set({"b", 2});
		REQUIRE(tree.pending());
		take(tree.update());
		CHECK(title() == "b");
		std::string saved;
		title.onChange([&](auto& value) { saved = value; }).set("c");
		CHECK(saved == "c");
		CHECK(form->title == "c");
		CHECK(form->rank == 2);
	}

	TEST_CASE("reprojecting a binding retains the same child as passing a stored handle")
	{
		struct Form
		{
			int name, ignored;
		};
		struct Field : View
		{
			Binding<int> name;
			int* calls;
			bool operator==(Field const&) const = default;
			auto body() const
			{
				++*calls;
				return Text(std::to_string(name()));
			}
		};
		struct Parent : View
		{
			Observable<Form> form;
			Binding<int> stored;
			bool reuse;
			int* calls;
			auto body() const
			{
				(void)form->ignored;
				return Field{.name = reuse ? stored : form.binding<&Form::name>(), .calls = calls};
			}
		};
		for (bool reuse : {false, true})
		{
			int calls = 0;
			Observable form(Form{100, 0});
			auto field = form.binding<&Form::name>();
			CHECK(field == form.binding<&Form::name>());
			CHECK(field != form.binding<&Form::ignored>());
			CHECK(field != Observable(Form{100, 0}).binding<&Form::name>());
			auto tree = Parent{.form = form, .stored = field, .reuse = reuse, .calls = &calls}.mount();
			take(tree.update());
			REQUIRE(calls == 1);
			for (int i = 1; i <= 10; ++i)
			{
				form.set({100, i});
				REQUIRE(tree.pending());
				take(tree.update());
			}
			CHECK(calls == 1);
			CHECK(field.set(101));
			take(tree.update());
			CHECK(calls == 2);
			CHECK(form->name == 101);
			CHECK(form->ignored == 10);
		}
	}

	TEST_CASE("a replacement callback on the same projected input reaches the retained action")
	{
		struct Form
		{
			int number;
		};
		struct Edit : View
		{
			Binding<int> number;
			bool operator==(Edit const&) const = default;
			auto body() const
			{
				return Button("Edit", [value = number] { value.set(42); });
			}
		};
		struct Parent : View
		{
			Observable<Binding<int>> selected;
			auto body() const
			{
				return Edit{.number = selected()};
			}
		};
		Observable form(Form{0});
		auto first = std::make_shared<int>(0), second = std::make_shared<int>(0);
		auto handler = [form](auto output)
		{
			return form.binding().onChange([output](Form const& f) { *output = f.number; });
		};
		auto original = handler(first).binding<&Form::number>();
		auto replacement = handler(second).binding<&Form::number>();
		CHECK(original != replacement);
		Observable selected(original);
		auto tree = Parent{.selected = selected}.mount();
		auto initial = take(tree.update());
		auto edit = (*initial->children.front()->body)[0].op.get<Handler>();
		REQUIRE(edit);
		REQUIRE(selected.set(replacement));
		take(tree.update());
		REQUIRE(tree.activate(edit->action));
		CHECK(*first == 0);
		CHECK(*second == 42);
	}

	TEST_CASE("nested projections subscribe only to their leaf and commit once through the latest owner")
	{
		struct Details
		{
			int number, rank;
			bool operator==(Details const&) const = default;
		};
		struct Form
		{
			Details details;
			int revision;
		};
		struct Label : View
		{
			Binding<Form> form;
			auto body() const
			{
				auto number = form.project<&Form::details, &Details::number>();
				return Text(std::to_string(number()));
			}
		};
		Observable form(Form{{1, 2}, 3});
		ReadOnly<int> number = form.project<&Form::details, &Details::number>();
		Binding<int> edit = form.binding<&Form::details, &Details::number>();
		CHECK(edit == form.binding<&Form::details>().binding<&Details::number>());
		CHECK(number == form.project<&Form::details>().project<&Details::number>());
		CHECK(number == edit.project());

		auto commits = std::make_shared<std::vector<int>>();
		auto owner = form.binding().onChange([commits](Form const& f) { commits->push_back(f.revision); });
		auto details =
			owner.binding<&Form::details>().onChange([commits](Details const& d) { commits->push_back(d.rank); });
		auto field = details.binding<&Details::number>();
		CHECK(field == details.binding<&Details::number>());
		CHECK(field != edit);
		auto observed = field.onChange([commits](int value) { commits->push_back(value); });
		CHECK(observed != field);
		auto tree = Label{.form = owner}.mount();
		take(tree.update());
		form.set({{1, 4}, 5});
		CHECK_FALSE(tree.pending());
		form.update(
			[](Form& f)
			{
				++f.details.rank;
				++f.revision;
				return true;
			});
		CHECK_FALSE(tree.pending());
		CHECK_FALSE(observed.set(1));
		CHECK(commits->empty());
		CHECK(observed.set(7));
		REQUIRE(tree.pending());
		take(tree.update());
		CHECK(number() == 7);
		CHECK(form->details.rank == 5);
		CHECK(form->revision == 6);
		CHECK_FALSE(observed.set(7));
		CHECK_FALSE(tree.pending());
		form.set({{8, 9}, 10});
		CHECK(tree.pending());
		CHECK(observed() == 8);
		CHECK(*commits == (std::vector<int>{6, 5, 7}));
	}

	TEST_CASE("projected handles keep the owner alive without the owner retaining callbacks or itself")
	{
		struct Details
		{
			int number;
		};
		struct Form
		{
			Details details;
			std::shared_ptr<int> lifetime;
		};
		std::weak_ptr<int> lifetime, callback;
		std::optional<ReadOnly<int>> reader;
		std::optional<Binding<int>> writer;
		{
			Observable form(Form{{1}, std::make_shared<int>()});
			lifetime = form->lifetime;
			auto saved = std::make_shared<int>();
			callback = saved;
			writer = form.binding<&Form::details, &Details::number>().onChange([saved](int n) { *saved = n; });
			reader = writer->project();
		}
		REQUIRE_FALSE(lifetime.expired());
		CHECK(writer->set(2));
		CHECK((*reader)() == 2);
		writer.reset();
		CHECK(callback.expired());
		CHECK_FALSE(lifetime.expired());
		reader.reset();
		CHECK(lifetime.expired());
	}

	TEST_CASE("locals between children preserve evaluation order, arity and branch scope")
	{
		struct Row : View
		{
			std::vector<int>* order;
			int mark(int id) const
			{
				order->push_back(id);
				return id;
			}
			auto strip() const
			{
				mark(0);
				return [](Tag a, Tag b, Tag c)
				{
					return HStack()(a, b, c);
				};
			}
			auto body() const
			{
				return strip()
				{
					Tag{.id = mark(1)};
					auto middle = mark(2);
					Tag{.id = middle};
					Tag{.id = mark(3)};
				}
				.padding(1);
			}
		};
		std::vector<int> order;
		auto tree = Row{.order = &order}.mount();
		CHECK(solve(tree)->hit({15, 2}) == Action{2});
		CHECK(order == (std::vector<int>{0, 1, 2, 3}));

		struct Panel : View
		{
			bool show;
			[[retinue::ViewBuilder]]
			auto children() const
			{
				Tag{.id = 1};
				auto next = 2;
				if (show)
				{
					Tag{.id = next};
					auto last = next + 1;
					Tag{.id = last};
				}
			}
			auto body() const
			{
				return HStack()
				{
					int offset = 3;
					if (show)
					{
						children();
					}
					else
					{
						Tag{.id = offset + 1};
					}
				};
			}
		};
		auto full = Panel{.show = true}.mount();
		auto shortRow = Panel{.show = false}.mount();
		CHECK(solve(full)->hit({25, 2}) == Action{3});
		CHECK(solve(shortRow)->hit({5, 2}) == Action{4});
	}
} // namespace
