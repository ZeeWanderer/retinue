# Add a feature

Consider showing a new Warframe world-state value in both the terminal and
the desktop app.

1. Look for an existing [world record](worldstate.md). If the value is
   already exposed through a [dataset](query-language.md), reuse it.
2. If a new projection is needed, define its types and source requirements
   in `src/protocol/datasets.cppm`. For a new operation, follow the
   [wire contract](shared_utilities.md) through request, response and admission.
3. Compute the result in `src/daemon/warframe`. Specify its revision, freshness
   and behavior on a failed refresh. Add a fixture with missing as well as
   valid data.
4. In the client, distinguish waiting, failure, empty and populated states.
   Keep the previous valid result during refresh when it still represents the
   same request. Read the value from a [view](../ui/first-view.md).
5. Exercise the [CLI](cli.md), the typed client and the [installed workflow](testing.md).
   Update the affected architecture views, usage examples and command help.

For an entirely visual feature, start at step four. A new window position or
an expanded row is not a reason to change the service contract.
