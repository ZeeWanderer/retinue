module;

#include <cstdio>
#include <string>
#include <string_view>

export module retinue.completion;

namespace retinue::arguments
{

	// Shell glue only. Ask the same command parser that will execute the input
	// for candidates, so a command or flag is declared just once.
	export int completion_script(std::string_view shell, std::string_view path)
	{
		auto name = path.substr(path.rfind('/') + 1);
		if (name != "wfinspect" && name != "wfinspectd" && name != "retinue-inspectd" && name != "retinue" &&
			name != "retinued")
			name = "retinue-inspect";
		std::string script;
		if (shell == "bash")
			script = R"(
_@function@() {
    mapfile -t COMPREPLY < <("${COMP_WORDS[0]}" --complete bash "$COMP_CWORD" "${COMP_WORDS[@]}" 2>/dev/null)
}
complete -o default -F _@function@ @command@
)";
		else if (shell == "zsh")
			script = R"(#compdef @command@
_@function@() {
    local -a candidates
    candidates=("${(@f)$(command @command@ --complete zsh $((CURRENT-1)) "${words[@]}" 2>/dev/null)}")
    compadd -a candidates || _files
}
compdef _@function@ @command@
)";
		else if (shell == "fish")
			script = R"(
function __@function@_complete
    set -l words (commandline -opc)
    command @command@ --complete fish (count $words) $words (commandline -ct | string collect --allow-empty)
end
complete -c @command@ -a '(__@function@_complete)'
)";
		else if (shell == "powershell")
			script = R"(
Register-ArgumentCompleter -Native -CommandName @command@ -ScriptBlock {
    param($wordToComplete, $commandAst, $cursorPosition)
    $words = @($commandAst.CommandElements | ForEach-Object { $_.Extent.Text })
    if (!$wordToComplete) { $words += '' }
    & @command@ --complete powershell ($words.Count - 1) @words
}
)";
		else if (shell == "elvish")
			script = R"(
set edit:completion:arg-completer[@command@] = {|@words|
    @command@ --complete elvish (- (count $words) 1) $@words
}
)";
		else
		{
			std::fputs("unknown completion shell\n", stderr);
			return 2;
		}
		auto function = name == "retinue" || name == "retinued" ? "retinue" : "retinue_inspect";
		for (auto at = script.find("@function@"); at != script.npos; at = script.find("@function@", at))
			script.replace(at, 10, function);
		for (auto at = script.find("@command@"); at != script.npos; at = script.find("@command@", at + name.size()))
			script.replace(at, 9, name);
		return std::fputs(script.c_str(), stdout) < 0 ? 1 : 0;
	}
} // namespace retinue::arguments
