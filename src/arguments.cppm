module;

#include <args.hxx>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

export module retinue.arguments;

export namespace retinue::arguments
{
	using String = args::Positional<std::string>;
	using Option = args::ValueFlag<std::string>;
	using args::Options;

	// args selects the leaf directly. A namespace has no invocation of its own;
	// dispatch below requires a leaf, and the leaf shares its parent's flags.
	struct Branch : args::Command
	{
		Branch(args::Group& parent, std::string name, std::string help)
			: Command(parent, std::move(name), std::move(help))
		{
			RequireCommand(false);
		}
	};

	struct Commands : args::ArgumentParser
	{
		using ArgumentParser::ArgumentParser;

		void print_help()
		{
			std::string prefix = Prog();
			args::Command* parent = this;
			while (parent != &SelectedCommand())
			{
				args::Command* next = nullptr;
				for (auto* child : parent->Children())
				{
					if (child->Matched() && (next = dynamic_cast<args::Command*>(child))) break;
				}
				if (!next || next == &SelectedCommand()) break;
				prefix += " " + next->Name();
				parent = next;
			}
			Prog(prefix);
			// args renders only the selected command's own descriptions.
			auto& command = SelectedCommand();
			if (&command != this)
			{
				for (auto* option : Children())
					if ((option->GetOptions() & Options::Global) != Options::None) command.Add(*option);
			}
			for (auto* option : command.Children())
			{
				if (dynamic_cast<args::Command*>(option))
				{
					helpParams.optionsString = "Commands and options:";
					break;
				}
			}
			std::printf("Usage:\n%s", Help().c_str());
		}
	};

	struct Parser : Commands
	{
		args::HelpFlag help{*this, "help", "Show help", {'h', "help"}, Options::Global};
		args::Flag version{*this, "version", "Show version", {'V', "version"}, Options::Global};

		Parser(std::string const& name, std::string const& description, std::string const& epilog = {})
			: Commands(description, epilog)
		{
			Prog(name);
			helpParams.showTerminator = false;
		}

		bool at_root() const
		{
			return &SelectedCommand() == this;
		}

		std::optional<int> parse(int argc, char** argv)
		{
			if (argc == 2 && std::string_view(argv[1]) == "help")
			{
				print_help();
				return 0;
			}
			ParseCLI(argc, argv);
			if (GetError() == args::Error::Completion)
			{
				for (auto* child : Children())
				{
					auto* completion = dynamic_cast<args::CompletionFlag*>(child);
					if (completion)
						for (auto& word : completion->reply) std::puts(word.c_str());
				}
				return 0;
			}
			if (help)
			{
				print_help();
				return 0;
			}
			if (version)
			{
				std::printf("%s %s\n", Prog().c_str(), RETINUE_VERSION);
				return 0;
			}
			if (GetError() != args::Error::None)
			{
				std::fprintf(stderr, "%s: %s\n", Prog().c_str(), GetErrorMsg().c_str());
				return 2;
			}
			return {};
		}
	};

	// The payload belongs to the child, including empty strings and literal flags.
	inline char** launch_command(int argc, char** argv)
	{
		if (argc >= 4 && std::string_view(argv[1]) == "launch" && std::string_view(argv[2]) == "--") return argv + 3;
		return nullptr;
	}
} // namespace retinue::arguments
