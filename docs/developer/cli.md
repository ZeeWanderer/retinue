# Terminal interface

The [entry point](../../src/cli/main.cpp) declares the command groups.
`retinue.arguments` supplies shared options. Help, completions and dataset
descriptions work without a service connection. A read or edit invokes a
[typed operation](shared_utilities.md); formatting belongs to the client.

## Add a command

Add the command and help to the existing group. Reuse the dataset options
for a tabular query. Parse and validate the complete input before dispatch.
Use the same underlying values for terminal and JSON output. Avoid adding
a second service endpoint for a different presentation.

`retinue mcp` uses JSON-RPC over standard input and output and shares
operations, not the terminal parser. Its catalog and player access are scoped
at startup. [MCP usage](../mcp.md) describes the default tools.

Exercise the installed command, invalid arguments and structured output.
Set `RETINUE_TEST_CLI` to that executable for `make test-docs` to check
the generated help tree. See [terminal tests](../../test/daemon/tools.py).
