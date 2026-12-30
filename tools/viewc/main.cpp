#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

import retinue.viewc.syntax;

// Ninja restats each output independently. In particular, leave an unchanged
// partition alone when only the executable part of a view has changed.
static bool publish(char const* path, std::string const& content)
{
	std::ifstream old(path, std::ios::ate);
	if (old && old.tellg() == static_cast<std::streamoff>(content.size()))
	{
		old.seekg(0);
		std::string previous(std::istreambuf_iterator<char>{old}, {});
		if (!old.bad() && previous == content) return true;
	}
	old.close();
	std::ofstream out(path);
	out << content;
	out.close();
	if (!out) std::cerr << "cannot write " << path << '\n';
	return bool(out);
}

int main(int argc, char** argv)
{
	if (argc != 3 && argc != 4) return 2;
	bool componentEdits = std::string_view(argv[1]) == "--component-edits";
	if (argc == 3 && (componentEdits || std::string_view(argv[1]) == "--edits"))
	{
		std::string source(std::istreambuf_iterator<char>{std::cin}, {});
		for (const auto& edit : retinue::viewc::lower(argv[2], source, componentEdits))
			std::cout << edit.start << ' ' << edit.length << ' ' << edit.replacement << '\n';
		return 0;
	}
	std::ifstream stream(argv[1]);
	if (!stream) return 1;
	std::string source(std::istreambuf_iterator<char>{stream}, {});
	if (stream.bad()) return 1;
	auto unit = retinue::viewc::compile(argv[1], source, argc == 4);
	if (!publish(argv[2], unit.interface)) return 1;
	if (argc == 4 && !publish(argv[3], unit.implementation)) return 1;
	return 0;
}
