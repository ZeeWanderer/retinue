# Profile and measure

Start with a [frozen replay](../../tools/benchmarks/README.md) of a concrete
interaction. Warm steady scroll, the first frame, idle, resize and a complete
repaint are different workloads. Keep build and profiling activity out of a
timed comparison.

## Locate the cost

Compare end-to-end frame time with process CPU per frame. Look at input,
update, issue, completion wait and acceptance separately. A longer wait can
mean the caller started waiting earlier, not that more CPU work was needed.
Check call stacks on the participating threads before attributing it to paint.

On Linux, profile an individual executable with its normal arguments.
For example, to study a desktop preview on a machine that permits user samples:

```bash
perf record -e cycles:u --call-graph dwarf -- ./wfgui --page foundry --preview foundry.png
perf report
```

That example includes startup and PNG output. It is not a scrolling benchmark.
Keep the binary and matching symbols with the recording. A capture can include
local paths and application data. For a steady comparison run the replay again
without sampling and compare the same workload and input configuration.
