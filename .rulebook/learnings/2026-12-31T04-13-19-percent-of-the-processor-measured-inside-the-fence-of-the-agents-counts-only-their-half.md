# Percent of the processor measured inside the fence of the agents counts only their half
**Source**: manual
**Date**: 2026-12-31
**Technique**: coordination
**Check**: Before saying how busy the computer is: compare ProcessorCount with NumberOfLogicalProcessors.
Cause: a shell of an agent sees 16 of the 32 processors (affinity of the job), so CPU time divided by ProcessorCount gives percent of the half and not of the computer; the owner was told 80% when it was 40%. Fix: Win32_Processor.NumberOfLogicalProcessors for the whole, and Win32_PerfFormattedData_PerfOS_Processor for each one, which shows at once that 16-31 are full and 0-15 idle. zig-out/gate/where_time.py tells whether agents wait for tools or for the model.