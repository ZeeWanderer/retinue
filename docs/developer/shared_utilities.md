# Wire protocol

`src/protocol/service.proto` declares the envelopes. Common types belong in
`src/protocol/common.proto`. Game message files own their individual features.
A client names an operation, not a process, endpoint URL or provider.

[api:id]: retinue.local.v1.Request.id

## Request lifetime

A request has a wire version, an `id` and one operation. The Unix channel
checks the peer identity and bounds frame size. The worker applies
[admission rules](../../src/daemon/admission.cppm) using the connection's
role. Game observations belong to that game's connection. Account edits
belong to a desktop lease. A lease does not grant a different Unix identity.

A channel owns one outstanding request or subscription credit. Use a
different channel for independent traffic. Retain owned values beyond the
decode call. Preserve absence in optional fields: unknown data is not
the same as zero or false.

## Change a contract

1. Add the message to its feature schema. Give the request or response a
   fresh field number. Reserve numbers when removing fields.
2. Update the public C++ operation and its codec in `src/protocol`.
   Keep protobuf-generated types out of domain and view state.
3. Update the dispatch and admission paths and every producer and consumer.
4. Test round trips, missing fields, invalid versions and real client requests.
   Check a change to an imported schema with [build tests](testing.md).

A reconnect starts from semantic intent, not a saved byte stream. See
[daemon lifecycle](daemon.md) for retries and [queries](query-language.md)
for revisions.
