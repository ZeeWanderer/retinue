module;
#include <clang/Basic/LangOptions.h>
#include <clang/Lex/Lexer.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <iomanip>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

export module retinue.viewc.syntax;
import retinue.ui.dialect;

namespace retinue::viewc
{
	struct Token
	{
		std::string_view spelling;
		std::size_t offset;
		std::size_t mate{};
		bool identifier{};
	};

	export struct Edit
	{
		std::size_t start, length;
		std::string replacement;
	};

	export struct Unit
	{
		std::string interface;
		std::string implementation;
	};

	// Lower authoring syntax only. Clang parses and type-checks the expressions.
	class Blocks
	{
		std::string_view file;
		std::string_view input;
		std::vector<Token> tokens;
		std::vector<Edit> changes;

		[[noreturn]] void error(std::size_t pos, char const* reason) const
		{
			auto prefix = input.substr(0, pos);
			auto line = 1 + std::ranges::count(prefix, '\n');
			auto column = pos - (prefix.rfind('\n') + 1);
			std::cerr << file << ':' << line << ':' << column + 1 << ": error: " << reason << '\n';
			std::exit(EXIT_FAILURE);
		}

		void lex(std::string const& source)
		{
			clang::LangOptions language;
			language.CPlusPlus = language.CPlusPlus11 = language.CPlusPlus14 = language.CPlusPlus17 = true;
			language.CPlusPlus20 = language.CPlusPlus23 = language.LineComment = true;
			language.DollarIdents = true;
			auto base = clang::SourceLocation::getFromRawEncoding(1);
			auto begin = source.c_str();
			clang::Lexer lexer(base, language, begin, begin, begin + source.size());
			std::vector<std::size_t> open;
			clang::Token raw;
			for (;;)
			{
				lexer.LexFromRawLexer(raw);
				if (raw.is(clang::tok::eof)) break;
				auto pos = raw.getLocation().getRawEncoding() - base.getRawEncoding();
				auto text = input.substr(pos, raw.getLength());
				auto i = tokens.size();
				tokens.push_back({text, pos, i, raw.is(clang::tok::raw_identifier)});
				if (text == "(" || text == "{" || text == "[") open.push_back(i);
				if (text != ")" && text != "}" && text != "]") continue;
				auto match = text == ")" ? "(" : text == "}" ? "{" : "[";
				if (open.empty() || tokens[open.back()].spelling != match) error(pos, "unmatched closing delimiter");
				tokens[i].mate = open.back();
				tokens[open.back()].mate = i;
				open.pop_back();
			}
			if (!open.empty()) error(tokens[open.back()].offset, "unclosed delimiter");
			tokens.push_back({{}, source.size(), tokens.size()});
		}

		auto at(std::size_t i) const
		{
			return tokens[i].spelling;
		}
		auto next(std::size_t i) const
		{
			return std::max(i, tokens[i].mate) + 1;
		}
		void replace(std::size_t i, std::string text)
		{
			changes.push_back({tokens[i].offset, at(i).size(), std::move(text)});
		}

		enum class Context
		{
			scope,
			expression,
			arguments
		};

		// A trailing block is a postfix call in expression position. A name
		// alone cannot distinguish e.g. a constructor definition from a call.
		bool accepts_block(std::size_t first, std::size_t paren, Context context) const
		{
			if (paren == first) return false;
			auto name = paren - 1;
			if (at(name) == ">" || at(name) == ">>")
			{
				unsigned depth = 0;
				for (;;)
				{
					if (at(name) == ">>") depth += 2;
					else if (at(name) == ">") ++depth;
					else if (at(name) == "<") --depth;
					if (name == first) return false;
					name = std::min(name - 1, tokens[name - 1].mate);
					if (!depth) break;
				}
			}
			if (!tokens[name].identifier) return false;
			while (name > first && at(name - 1) == "::")
			{
				--name;
				if (name == first || !tokens[name - 1].identifier || at(name - 1) == "return" ||
					at(name - 1) == "co_return")
					break;
				--name;
			}
			if (name == first) return context != Context::scope;
			auto before = at(name - 1);
			return before == "return" || before == "co_return" || before == "=" || before == "." || before == "->" ||
			       (context == Context::arguments && before == ",");
		}

		static std::string annotation(std::string_view name)
		{
			return std::string{"annotate(\"retinue\", "} + ui::dialect::sdk + "dialect::attribute(\"" +
			       std::string(name) + "\")->role)";
		}

		// Keep the authored type and initializer in place for clangd. The
		// generated property has no second value: both accessors use the handle.
		std::size_t property(std::size_t start, std::size_t last, ui::dialect::Attribute attribute)
		{
			auto handle = std::string(attribute.name);
			auto type = next(start);
			auto end = type;
			while (end < last && at(end) != ";" && at(end) != "{" && at(end) != "=") ++end;
			if (end >= last || end < type + 2 || at(end) == "=")
				error(tokens[start].offset, "expected one property: Type name; or Type name{value};");
			auto name = std::string(at(end - 1));
			if (name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != name.npos)
				error(tokens[end - 1].offset, "expected a property name");
			auto semicolon = at(end) == "{" ? next(end) : end;
			if (semicolon >= last || at(semicolon) != ";") error(tokens[end].offset, "expected ';' after property");
			using Form = ui::dialect::Form;
			auto projection = name + "Projection";
			auto storage = attribute.form == Form::projected ? projection : name + "Source";
			auto alias = name + "Value";
			auto read = name + "Read";
			auto write = name + "Write";
			replace(start, "using " + alias + " = ");
			for (auto t = start + 1; t < type; ++t) replace(t, "");
			if (attribute.form == Form::environment)
			{
				if (at(end) == "{") error(tokens[end].offset, "the environment key supplies the initial value");
				replace(end - 1, "; [[clang::" + annotation(handle) + "]] auto const& " + read + "() const { return " +
									 ui::dialect::sdk + "inherited<" + alias + ">(); } __declspec(property(get=" +
									 read + ")) " + ui::dialect::sdk + "EnvironmentValue<" + alias + "> " + name);
				return semicolon;
			}
			if (attribute.role == ui::dialect::Role::mountedStorage)
			{
				auto source = std::string(ui::dialect::sdk) + (attribute.form == Form::state ? "Observable" : handle) +
				              "<" + alias + ">";
				auto result =
					attribute.form == Form::state ? std::string(ui::dialect::sdk) + "Binding<" + alias + ">" : source;
				replace(end - 1, "; [[clang::" + annotation(handle) + "]] " + source + " const& " + storage +
									 "() const { return " + ui::dialect::sdk + "mountedProperty<\"" + name + "\", " +
									 source + ">([&]{return " + source + "{" +
									 (attribute.form == Form::focus ? "" : alias));
				if (attribute.form == Form::focus)
				{
					if (at(end) == "{") error(tokens[end].offset, "focus starts unassigned");
				}
				else if (at(end) == "{") lower(end + 1, semicolon - 1);
				else changes.back().replacement += "{}";
				auto getter = name + "Project";
				replace(semicolon, "};}); } " + alias + " const& " + read + "() const { return " + storage +
									   "()(); } __declspec(property(get=" + read + ")) " + alias + " " + name + "; " +
									   result + " " + getter + "() const { return " + storage + "()" +
									   (attribute.form == Form::state ? ".binding()" : "") +
									   "; } __declspec(property(get=" + getter + ")) " + result + " " + projection +
									   ";");
				return semicolon;
			}
			replace(end - 1,
				"; [[clang::" + annotation(handle) + "]] " + ui::dialect::sdk + handle + "<" + alias + "> " + storage);
			if (at(end) == "{") lower(end + 1, semicolon - 1);
			else if (attribute.form == ui::dialect::Form::seeded) changes.back().replacement += "{" + alias + "{}}";
			replace(semicolon, "; " + alias + " const& " + read + "() const { return " + storage + "(); } " + "void " +
								   write + "(" + alias + " value) const { " + storage + ".set(static_cast<" + alias +
								   "&&>(value)); } __declspec(property(get=" + read + ",put=" + write + ")) " + alias +
								   " " + name + ";");
			if (attribute.form == Form::seeded)
				changes.back().replacement += " auto " + name + "Project() const { return " + storage +
				                              ".binding(); } __declspec(property(get=" + name + "Project)) " +
				                              ui::dialect::sdk + "Binding<" + alias + "> " + projection + ";";
			return semicolon;
		}

		std::optional<std::size_t> entry_body(std::size_t i, std::size_t last) const
		{
			if (i + 5 >= last || at(i) != "auto" || at(i + 1) != ui::dialect::entry || at(i + 2) != "(" ||
				tokens[i + 2].mate != i + 3 || at(i + 4) != "const")
				return {};
			auto open = i + 5;
			if (at(open) == "noexcept") ++open;
			if (open >= last || at(open) != "{") return {};
			return open;
		}

		// Explicit returns opt out. Don't mistake a callback or local function
		// returning a value for the enclosing view's result.
		bool has_return(std::size_t open) const
		{
			for (auto i = open + 1; i < tokens[open].mate; i = next(i))
				if (at(i) == "return") return true;
			return false;
		}

		// Resolve each name against the preceding field's type. Keep the
		// actual member tokens in the source map for clangd.
		std::size_t key_path(std::size_t first, std::size_t last, bool binding = false)
		{
			auto i = first + 1;
			replace(first, (binding ? std::string(at(first).substr(1)) + "Projection.binding(" : "") +
							   std::string(ui::dialect::keyPath) + "<");
			bool member = false;
			do
			{
				if (i + 1 >= last || !tokens[i + 1].identifier)
					error(tokens[i].offset, "expected a member name in key path");
				if (!binding && i == first + 1 && at(i + 1) == ui::dialect::identity)
				{
					replace(i, "");
					replace(i + 1, "");
				}
				else
				{
					replace(i, std::string(member ? "," : "") + "[]<class __T>(){return &__T::");
					member = true;
					changes.push_back({tokens[i + 1].offset + at(i + 1).size(), 0, ";}"});
				}
				i += 2;
			} while (i < last && at(i) == ".");
			if (!binding && i < last && (at(i) == "(" || at(i) == "[" || at(i) == "->"))
				error(tokens[i].offset, "use a lambda for computed keys");
			changes.back().replacement += binding ? ">{})" : ">{}";
			return i - 1;
		}

		// A parameter clause selects a trailing callback argument. Without
		// one, the block still supplies children to the result of the call.
		bool trailing_builder(std::size_t paren, std::size_t open, std::size_t close)
		{
			auto begin = open + 1;
			bool captured = at(begin) == "[" && at(begin + 1) != "[";
			auto first = captured ? next(begin) : begin;
			auto marker = first;
			bool typed = at(first) == "(";
			if (typed) marker = next(first);
			else if (at(first) != "in")
			{
				for (;;)
				{
					if (marker >= close || !tokens[marker].identifier) return false;
					++marker;
					if (at(marker) != ",") break;
					++marker;
				}
			}
			if (marker >= close || at(marker) != "in") return false;
			// "in" is not reserved in C++: let declarations like "auto in = ..."
			// and child expressions such as "in.label()" take the ordinary path.
			auto after = at(marker + 1);
			if (after == "=" || after == "." || after == ";" || after == "->" ||
				(first == marker && !captured && after == "("))
				return false;

			replace(open - 1, paren + 1 == open - 1 ? "" : ",");
			replace(open, captured ? "" : "[&]");
			if (captured)
			{
				lower(begin + 1, tokens[begin].mate, Context::arguments);
				replace(tokens[begin].mate, "]");
			}
			if (!typed)
			{
				changes.back().replacement += "(";
				for (auto i = first; i < marker; i += 2)
				{
					if (i != first) replace(i - 1, ",");
					changes.back().replacement += "auto const& ";
				}
			}
			replace(marker, typed ? "{" : "){");
			result_body(marker + 1, close, ");})", true);
			return true;
		}

		// Nested ordinary C++ scopes (including row factories) may themselves
		// return view blocks. Never split their arguments or statements.
		void lower(std::size_t first, std::size_t last, Context context = Context::scope)
		{
			for (auto i = first; i < last; i = next(i))
			{
				if (tokens[i].identifier && at(i).starts_with('$'))
				{
					if (at(i).size() == 1) error(tokens[i].offset, "expected a property after '$'");
					if (at(i + 1) == ".") i = key_path(i, last, true);
					else replace(i, std::string(at(i).substr(1)) + "Projection");
					continue;
				}
				if (at(i) == "\\" && at(i + 1) == ".")
				{
					i = key_path(i, last);
					continue;
				}
				if (auto open = entry_body(i, last); open && !has_return(*open))
				{
					result_block(*open, "{", ");}", true);
					i = tokens[*open].mate;
					continue;
				}
				auto end = tokens[i].mate;
				if (end == i) continue;
				if (at(i) == "[" && end == i + 6 && at(i + 1) == "[" && at(i + 2) == "retinue" && at(i + 3) == "::")
				{
					auto* attribute = ui::dialect::attribute(at(i + 4));
					if (!attribute) error(tokens[i].offset, "unknown retinue authoring attribute");
					if (attribute->form != ui::dialect::Form::builder)
					{
						i = property(i, last, *attribute);
						continue;
					}
					// Opt in at the declaration, independent of the function name.
					auto name = end + 1;
					if (at(name) == "inline" || at(name) == "static") ++name;
					if (name + 2 >= last || at(name) != "auto" || at(name + 2) != "(")
						error(tokens[i].offset, "builder requires an auto function definition");
					auto open = next(name + 2);
					if (at(open) == "const") ++open;
					if (at(open) == "noexcept") ++open;
					if (open >= last || at(open) != "{") error(tokens[i].offset, "expected builder function body");
					replace(i + 2, "clang");
					replace(i + 4, annotation(attribute->name));
					result_block(open, "{", ");}");
					i = tokens[open].mate;
					continue;
				}
				lower(i + 1, end, at(i) == "(" ? Context::arguments : Context::scope);
				if (at(i) != "(" || at(end + 1) != "{" || !accepts_block(first, i, context)) continue;
				auto open = end + 1;
				auto close = tokens[open].mate;
				if (trailing_builder(i, open, close))
				{
					i = close;
					continue;
				}
				auto start = changes.size();
				replace(open, "");
				if (auto args = statements(open + 1, close))
				{
					// Preserve the call itself (including overload selection and arity).
					// A ScrollView with three children is not one child containing a group.
					changes[start].replacement.insert(0, ";");
					replace(close, "return static_cast<decltype(__rt_receiver)&&>(__rt_receiver)(" + *args + ");}()");
					auto pos = tokens[receiver(first, i)].offset;
					auto slot = std::ranges::lower_bound(changes, pos, {}, &Edit::start);
					changes.insert(slot, Edit{pos, 0, "[&](){decltype(auto) __rt_receiver="});
				}
				else
				{
					changes[start].replacement = "(";
					replace(close, ")");
				}
				i = close;
			}
		}

		// Walk left over a postfix chain, skipping complete calls, subscripts,
		// previous trailing blocks and template arguments. Never swallow the
		// enclosing return, assignment or another argument.
		std::size_t receiver(std::size_t first, std::size_t end) const
		{
			auto i = end;
			while (i > first)
			{
				auto t = at(i - 1);
				if (t == ")" || t == "]" || t == "}") i = tokens[i - 1].mate;
				else if (t == ">" || t == ">>")
				{
					unsigned depth{};
					do
					{
						i = std::min(i - 1, tokens[i - 1].mate);
						if (at(i) == ">>") depth += 2;
						if (at(i) == ">") ++depth;
						if (at(i) == "<") --depth;
					} while (depth && i > first);
				}
				else if (t == "." || t == "->" || t == "::" ||
						 (tokens[i - 1].identifier && t != "return" && t != "co_return"))
					--i;
				else break;
			}
			return i;
		}

		std::size_t condition(std::size_t start, std::size_t last)
		{
			auto parens = start + 1;
			if (at(parens) != "(") error(tokens[start].offset, "expected if (condition) { views }");
			auto open = next(parens);
			if (at(open) != "{") error(tokens[open].offset, "a conditional view needs a braced body");
			// A C++ if initializer is visible to both branches, never to the
			// following sibling. Finish building child values before it expires.
			auto separator = parens + 1;
			while (separator < open - 1 && at(separator) != ";") separator = next(separator);
			bool scoped = separator < open - 1;
			if (scoped)
			{
				replace(start, "[&]");
				replace(parens, "(){");
				lower(parens + 1, separator);
				replace(separator, std::string{";return "} + ui::dialect::branch + "(bool(");
				lower(separator + 1, open - 1);
			}
			else
			{
				replace(start, std::string{ui::dialect::branch} + "(bool");
				lower(parens + 1, open - 1);
			}
			auto close = tokens[open].mate;
			bool alternative = close + 1 < last && at(close + 1) == "else";
			result_block(open, ",[&]{", alternative ? ");}" : ");})");
			auto end = close + 1;
			if (alternative)
			{
				auto other = close + 2;
				if (at(other) == "if")
				{
					replace(close + 1, ",[&]{return ");
					end = condition(other, last);
					changes.back().replacement += ";})";
				}
				else
				{
					if (at(other) != "{") error(tokens[other].offset, "expected a view block after else");
					replace(close + 1, "    ");
					result_block(other, ",[&]{", ");})");
					end = next(other);
				}
			}
			if (scoped) changes.back().replacement += ";}()";
			return end;
		}

		// Keep the selector and labels in a C++ switch so Clang checks the
		// cases. Only the chosen braced body is invoked, with no fallthrough.
		std::size_t selection(std::size_t start, std::size_t last)
		{
			auto paren = start + 1;
			if (at(paren) != "(") error(tokens[start].offset, "expected switch (value) { cases }");
			auto open = next(paren);
			if (open >= last || at(open) != "{") error(tokens[paren].offset, "expected a switch body");
			auto close = tokens[open].mate;
			replace(start, std::string(ui::dialect::selection) + "([&](){switch");
			for (auto j = paren + 1; j < open - 1; j = next(j))
				if (at(j) == ";") error(tokens[j].offset, "declare the selector before the switch");
			lower(paren + 1, open - 1);
			auto labels = changes.size();
			replace(open, "{");
			std::size_t count{};
			for (auto i = open + 1; i < close;)
			{
				do
				{
					if (at(i) != "case" && at(i) != "default")
						error(tokens[i].offset, "expected case or default in a view switch");
					while (i < close && at(i) != ":")
					{
						changes[labels].replacement += std::string(at(i)) + " ";
						replace(i++, "");
					}
					if (i == close) error(tokens[i].offset, "expected ':' after case");
					changes[labels].replacement += ":";
					replace(i++, "");
				} while (at(i) == "case" || at(i) == "default");
				if (at(i) != "{") error(tokens[i].offset, "a switch case needs a braced view body");
				changes[labels].replacement += "return " + std::to_string(count++) + ";";
				result_block(i, ",[&]{", ");}");
				i = next(i);
			}
			if (!count) error(tokens[open].offset, "expected a view switch case");
			changes[labels].replacement += "}return " + std::to_string(count) + ";}()";
			replace(close, ")");
			return close + 1;
		}

		// Preserve a declaration prefix, not a registry of types. In particular
		// T{...} is a child, while T name{...} introduces a local for Clang.
		bool starts_local(std::size_t i, std::size_t last) const
		{
			if (at(i) == "auto" || at(i) == "const" || at(i) == "constexpr" || at(i) == "static" || at(i) == "using")
				return true;
			if (at(i) == "return" || at(i) == "if") return false;
			if (at(i) == "::") ++i;
			if (i == last || !tokens[i].identifier) return false;
			for (;;)
			{
				++i;
				if (at(i) == "<")
				{
					unsigned depth = 1;
					while (++i < last && at(i) != ";")
					{
						if (at(i) == "<") ++depth;
						if (at(i) == ">" || at(i) == ">>")
						{
							auto closed = at(i) == ">>" ? 2u : 1u;
							if (depth < closed) return false;
							depth -= closed;
							if (!depth) break;
						}
						i = next(i) - 1;
					}
					if (i == last || depth) return false;
					++i;
				}
				if (at(i) != "::" || i + 1 >= last || !tokens[i + 1].identifier) break;
				++i;
			}
			// Do not consume multiplication or reference expressions. Reference
			// declarations with an explicit type require an initializer.
			while (i + 1 < last && tokens[i].identifier && tokens[i + 1].identifier) ++i;
			while (i < last && (at(i) == "const" || at(i) == "volatile")) ++i;
			bool indirect = at(i) == "&" || at(i) == "&&" || at(i) == "*";
			if (indirect) ++i;
			return i < last && tokens[i].identifier &&
			       (at(i + 1) == "=" || at(i + 1) == "{" || (!indirect && at(i + 1) == ";"));
		}

		void result_block(std::size_t open, char const* prefix, char const* suffix, bool transparent = false)
		{
			replace(open, prefix);
			result_body(open + 1, tokens[open].mate, suffix, transparent);
		}

		void result_body(std::size_t i, std::size_t last, char const* suffix, bool transparent)
		{
			while (i < last && starts_local(i, last))
			{
				auto first = i;
				while (i < last && at(i) != ";") i = next(i);
				if (i == last) error(tokens[first].offset, "expected ';' after local declaration");
				lower(first, i);
				replace(i++, ";");
			}
			auto lead = changes.size() - 1;
			std::size_t count{};
			auto args = statements(i, last, &count);
			// One result stays concrete. A siblings span would change modifier
			// dispatch (and erase control-specific APIs) even without a layout.
			auto result = transparent && count == 1 ? "return (" : std::string{"return "} + ui::dialect::block + "(";
			if (args) replace(last, result + *args + suffix);
			else
			{
				changes[lead].replacement += result;
				replace(last, suffix);
			}
		}

		// Offer the SDK a factory, not a guessed literal. A dynamic modifier on
		// the right must not prevent folding a constant prefix on the left.
		std::size_t operand(std::size_t first, std::size_t last)
		{
			if (first + 5 >= last || !tokens[first].identifier || at(first + 1) != "{") return first;
			auto dot = next(first + 1);
			if (dot + 3 >= last || at(dot) != "." || at(dot + 2) != "(" ||
				!ui::dialect::value_prefix(at(first), at(dot + 1)))
				return first;
			auto end = next(dot + 2);
			if (end < last && at(end) != ".") return first;
			// Calls, projections and blocks need their original evaluation context.
			for (auto i = first + 1; i < end; ++i)
				if ((at(i) == "(" && i != dot + 2) || at(i) == "[" || at(i).starts_with('$') || at(i) == "++" ||
					at(i) == "--")
					return first;
			changes.push_back({tokens[first].offset, 0, std::string(ui::dialect::operand) + "([&]{return "});
			replace(end - 1, ");})");
			return end;
		}

		// Most blocks are just a postfix call. A declaration between children
		// needs a real scope and sequenced initializers, including for branches.
		std::optional<std::string> statements(std::size_t i, std::size_t last, std::size_t* count = nullptr)
		{
			struct Child
			{
				std::size_t before, after;
			};
			std::vector<Child> values;
			bool locals = false;
			while (i < last)
			{
				auto before = changes.size() - 1;
				if (at(i) == "if" || at(i) == "switch")
				{
					i = at(i) == "if" ? condition(i, last) : selection(i, last);
					if (i < last && at(i) == ";") replace(i++, " ");
					values.push_back({before, changes.size() - 1});
					continue;
				}
				if (at(i) == "for" || at(i) == "while" || at(i) == "do")
					error(tokens[i].offset, "use ForEach with a stable key for repeated views");
				if (at(i) == "return" || at(i) == ";") error(tokens[i].offset, "expected a view expression");
				auto start = i;
				bool local = starts_local(i, last);
				while (i < last && at(i) != ";") i = next(i);
				if (i == last)
					error(tokens[start].offset,
						local ? "expected ';' after local declaration" : "expected ';' after view expression");
				lower(local ? start : operand(start, i), i, local ? Context::scope : Context::expression);
				replace(i, local ? ";" : "");
				if (local) locals = true;
				else values.push_back({before, changes.size() - 1});
				++i;
			}
			if (count) *count = values.size();
			if (!locals)
			{
				for (auto [_, after] : values)
				{
					auto& glue = changes[after].replacement;
					if (after != values.back().after) glue += ',';
					else if (glue.empty()) glue = " ";
				}
				return {};
			}
			std::string args;
			std::size_t ordinal{};
			for (auto [before, after] : values)
			{
				auto name = "__rt_child_" + std::to_string(ordinal++);
				changes[before].replacement += "auto " + name + "=(";
				changes[after].replacement += ");";
				if (!args.empty()) args += ',';
				args += "static_cast<decltype(" + name + ")&&>(" + name + ")";
			}
			return args;
		}

		std::string render(std::size_t from, std::size_t to) const
		{
			std::string result;
			for (auto const& edit : changes)
			{
				if (edit.start >= to) break;
				if (edit.start < from) continue;
				result.append(input.substr(from, edit.start - from));
				result += edit.replacement;
				from = edit.start + edit.length;
			}
			result.append(input.substr(from, to - from));
			return result;
		}

		std::string line(std::size_t offset) const
		{
			std::ostringstream out;
			out << "#line " << 1 + std::ranges::count(input.substr(0, offset), '\n') << ' ' << std::quoted(file)
			    << '\n';
			return out.str();
		}

		bool declares_comparison(std::size_t scope) const
		{
			for (auto i = scope + 1; i < tokens[scope].mate; i = next(i))
				if (at(i) == "operator" && (at(i + 1) == "==" || at(i + 1) == "<=>")) return true;
			return false;
		}

		struct Component
		{
			std::size_t partition, semi, scope, name, entry, open;
		};

		// A component unit is a private partition containing one named view.
		// Both the split build and clangd's inline body need the same input type.
		Component prepare_component()
		{
			auto end = tokens.size() - 1;
			auto find = [&](std::size_t start, std::string_view text)
			{
				for (auto i = start; i < end; i = next(i))
					if (at(i) == text) return i;
				error(input.size(), "expected a private view partition with a named namespace");
			};
			auto first = find(0, "module");
			if (at(first + 1) == ";") first = find(first + 2, "module");
			auto semi = find(first, ";");
			auto partition = find(first, ":");
			if (partition >= semi || (first && at(first - 1) == "export"))
				error(tokens[first].offset, "a compiled view requires an internal module partition");
			auto ns = find(semi + 1, "namespace");
			auto scope = find(ns, "{");
			auto preamble = next(semi);
			while (preamble < ns && at(preamble) == "import") preamble = find(preamble, ";") + 1;
			if (preamble != ns || scope == ns + 1)
				error(tokens[ns].offset, "expected imports followed by a named namespace");

			std::optional<Component> result;
			for (auto i = scope + 1; i < tokens[scope].mate; i = next(i))
			{
				if (at(i) != "struct" && at(i) != "class") continue;
				auto record = i + 2;
				while (record < tokens[scope].mate && at(record) != "{" && at(record) != ";") record = next(record);
				if (at(record) != "{") continue;
				for (auto j = record + 1; j < tokens[record].mate; j = next(j))
				{
					auto entry = entry_body(j, tokens[record].mate);
					if (!entry) continue;
					if (result) error(tokens[j].offset, "use one compiled view per partition");
					result = Component{partition, semi, scope, i + 1, j, *entry};
					if (declares_comparison(record) || declares_comparison(scope)) continue;

					// Clang compares every base and field, or deletes the operator.
					// Deletion is intentional only here: Call::bind then always rebinds.
					auto pos = tokens[tokens[record].mate].offset;
					auto slot = std::ranges::lower_bound(changes, pos, {}, &Edit::start);
					changes.insert(
						slot, Edit{pos, 0,
								  "_Pragma(\"clang diagnostic push\") "
								  "_Pragma(\"clang diagnostic ignored \\\"-Wdefaulted-function-deleted\\\"\") "
								  "public: bool operator==(" +
									  std::string(at(i + 1)) +
									  " const&) const = default; "
									  "_Pragma(\"clang diagnostic pop\") "});
				}
			}
			if (!result) error(input.size(), "expected one concrete view with auto body() const");
			return *result;
		}

		Unit component()
		{
			auto [partition, semi, scope, name, entry, open] = prepare_component();
			auto start = tokens[open].offset;
			auto finish = tokens[tokens[open].mate].offset + 1;
			Unit result;
			result.interface = line(0) + render(0, start) + "; void " + ui::dialect::projection +
			                   "(Projection) const;" + render(finish, input.size());
			std::ostringstream impl;
			impl << line(0) << input.substr(0, tokens[partition].offset) << ";\nimport "
			     << input.substr(tokens[partition].offset, tokens[semi].offset - tokens[partition].offset) << ";\n"
			     << render(tokens[semi].offset + 1, tokens[scope].offset + 1) << '\n'
			     << line(tokens[entry].offset) << "auto " << at(name)
			     << "::" << render(tokens[entry + 1].offset, finish) << "\nvoid " << at(name)
			     << "::" << ui::dialect::projection << "(Projection out) const { out(" << ui::dialect::entry
			     << "()); }\n}\n";
			result.implementation = std::move(impl).str();
			return result;
		}

	public:
		Blocks(std::string_view name, std::string const& source) : file(name), input(source)
		{
			lex(source);
			lower(0, tokens.size() - 1);
		}

		auto edits(bool split) &&
		{
			if (split) prepare_component();
			return std::move(changes);
		}
		Unit compile(bool split)
		{
			if (split) return component();
			return {line(0) + render(0, input.size()), {}};
		}
	};

	export std::vector<Edit> lower(std::string_view file, std::string const& source, bool split)
	{
		return Blocks(file, source).edits(split);
	}

	export Unit compile(std::string_view file, std::string const& source, bool split)
	{
		return Blocks(file, source).compile(split);
	}
} // namespace retinue::viewc
