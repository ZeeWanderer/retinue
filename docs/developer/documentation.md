# Documentation workflow

The static site combines guides, exported C++ declarations, CLI arguments,
protobuf messages and measured performance history. Build from the repository
root with Git, Make, Python 3 and Node.js with npm. Use the Node version from
the [workflow](../../.github/workflows/documentation.yml); no installed
Retinue service or game is required.

```bash
make test-docs
make docs
make docs-serve
```

Open [the local site](http://127.0.0.1:4321/retinue/). `make docs-check`
validates the existing output. Set `RETINUE_TEST_CLI` to an absolute path
to a built release executable to compare the command tree with its real
help output during `make test-docs`.

## Guides and declarations

Write a Markdown guide with one title and relative links in `docs/`. Add
its route to `tools/docs/catalog.mjs`. Place a guide and its related module
in the same subsystem. Use an ordinary Markdown link for a specific external
source. A unique inline code name can resolve to a module, declaration, source
file, command or schema field. Use a local definition for ambiguity:

```markdown
[api:Text]: retinue::ui::Text
```

A guide can name an anchor for use elsewhere with a definition such as
`[term:Display list]: #display-lists`. The generator removes these definitions
from prose and checks the actual page fragments. Code fences and explicit
links are not rewritten.

## Reference source

The generator reads module interfaces, not binary debug data. It follows
exported partitions, groups overloads and skips internal modules. Types with
public members get a page automatically. A leading triple-slash comment
gives a standalone declaration a summary and a page. Short undocumented
declarations remain addressable on their module page.

Group related declarations by task in `tools/docs/topic-groups.json`.
Use `topics` for fully qualified declarations and `members` for groups of
member names within a type. The first paragraph introduces the symbol on
both pages. Put discussion and examples after a blank line. Symbols in one
curated group link to one another under **See Also**. Add guide relationships
in `tools/docs/catalog.mjs` so readers can follow the same path in reverse.
Use `namespaces` to separate a lower-level API from the authoring surface
within a module, as with the compiled view program in `retinue.ui`.

This is a source index, not compiler instantiation or a promise of ABI stability.

CLI pages follow the argument declarations. Protocol pages follow imports
from `src/protocol/service.proto`. The [benchmark browser](../../tools/benchmarks/README.md)
uses checked-in records. Neither the published site nor its links require
a local build tree.

## Publication

Local builds include non-ignored new files. `DOCS_TRACKED_ONLY=1 make docs`
restricts the inputs to versioned paths. The workflow checks pull requests
and publishes successful default-branch builds to GitHub Pages. Generated
content and the output in `_build/docs/` are disposable.
