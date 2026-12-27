# Path of Exile 2 windows

`src/poe2companion/views` describes panels. The
[workspace](../../src/poe2companion/workspace.cpp) holds settings and saved
searches. The host owns event delivery; the [trade client](../../src/poe2companion/trade.cpp)
exchanges requests with the daemon. Keep a window's identity separate from
the item or search it is currently displaying.

## Interaction paths

| Action | Expected result |
| --- | --- |
| Alt+E on an item | Evaluate opens for that item. Reading, waiting and no matches are different states. |
| F9 with Evaluate open | Settings has its own title, drag position and lifetime. Closing it restores access to the same item. |
| Open Market | Market can move independently. Editing a saved search doesn't turn Evaluate into that editor. |
| Click an exposed control on a lower window | Activate that control on the first click, also raising its window. |
| Scroll under a stationary pointer | Re-evaluate the listing under the pointer and update the comparison. |
| Another response arrives | Match it to the originating request and ignore obsolete results. |

## Validation

Render `poe2companion preview image armour-peers peers.png` and inspect
placement and clipping. Then test the real input and focus changes separately.
Check that a notice fades, a pending search does not show an empty result
prematurely, and the merchandise being compared follows the hovered row.
See [player controls](../poe2.md) and [window placement](../ui/hosts.md).
