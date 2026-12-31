# Fence around the programs of the agents

## Goal

Nothing that an agent starts takes the computer from the person: a build, a test run, or a program that starts itself without end.

## Settings

Only the person changes them, and a change counts at once for all the windows. 0 is no limit.

| Setting | Default | The most that all the agents of all the windows have together, with all that they start |
|---------|---------|--------------|
| `agent.cpu-limit` | 40 | Percent of the processors of the computer |
| `agent.memory-limit` | 75 | Percent of the memory of the computer, up to 90, so that something always stays for the person |
| `agent.program-limit` | 800 | Programs open at the same time |

## What a program gets

| Limit | What happens at it |
|-------|--------------------|
| Processor | It runs slower |
| Memory | Windows gives it no more, as on a computer whose memory is full: an exception in C++ and Python, an error of the compiler. The log says it once |
| Programs | The next one does not start, with the error 1816 of Windows. A conversation that needs Claude Code for itself says why it did not start |
| Processors that it may use | They are the same for all, and a program cannot choose its own: `SetProcessAffinityMask` answers yes and changes nothing |

They also run below the normal priority, with or without a limit.

## Processors for the person

The two first of the fastest cores are never of the agents, with both processors of each core: two programs on one core slow each other down, and Windows does the work of the devices on the first ones. It is never more than a half of the computer.

| Computer | Free for the person | Why |
|----------|---------------------|-----|
| 16 cores, 32 processors | 4 processors | |
| 3 cores, 6 processors | 2 processors | Two cores would be more than a half |
| 3 or 4 processors | 1 processor | Two would make every build take twice as long |
| 1 or 2 processors | none | The priority is what helps there |
| More than 64 processors | none | Windows counts them in groups, and this limit takes only one group |

`platform/processors.h` has the rule, checked for each computer of the table when the editor is built.

## How it works

- `platform/agent_ceiling.cpp` keeps a job of Windows with a name, `Local\NextEditor-agents-<folder of the settings>`, which all the windows open. Inside of it each window has a job of its own, which ends its programs when the window ends.
- The conversations and the meters of the accounts are under it. The login is not, because it opens the browser of the person. The editor, its terminals, the plugins and the tools in Python are not.
- The first window gives the job its limits. One that opens later leaves them as they are, and after that the last change wins for all. A job without the processors, from an editor of before, gets what it did not have, and so does one from which a program took them away, in 2 seconds.
- When Windows refuses the shared job, the window has the same limits for itself, and the log says so.
- An editor that an agent opens is under the fence of that agent too. A limit inside of another counts from the one outside: 10% inside of 40% is 4% of the computer.
- The status bar shows what they use every 2 seconds, such as "CPU 23%", "CPU 40% (limit)" or "CPU 8% (slowed down)", and nothing while no program of them runs.
- A program that starts agents for the windows, as [nexthost](nexthost.md) will, has to open the same fence first.

## The guard

The fence cannot stop everything: the person and the agents together can still fill the memory, and Windows can stop answering for another reason than the processor. Then the guard first slows the programs of the agents down, and only when that is not enough it ends one of them and looks again.

### What it measures

One window looks once a second for all of them, on a thread of its own, and another one goes on when that one closes. Without a program of the agents it does nothing.

| Measure | Setting | Default | Why this much |
|---------|---------|---------|---------------|
| Memory that is free, and memory that Windows can still promise, the smaller one | `agent.guard-memory` | 5% of the memory | 3.2 GB of 64 GB. Below it Windows takes the memory of the programs that the person uses, and what cannot be promised makes any program fail |
| Seconds until a new `cmd.exe` ended | `agent.guard-start` | 5 s | At most 0.28 s in 31 tries of the recorder on 2026-12-28, while agents worked |
| How late a sleep of 1 s ends | `agent.guard-late` | 1 s | The thread comes before the usual ones, so only a computer that stands still makes it late |

`agent.guard` turns all of it off. Only the person changes these settings, and 0 is not to look at that measure. `cmd.exe` starts outside of the fence, once a minute, and each 2 seconds for a minute after anything strange.

### What it does

| When | Step |
|------|------|
| Too much for 5 seconds | The agents get a quarter of their processor and the lowest priority. The status bar says "slowed down", and a message says why |
| Still too much for 10 seconds after that | One program ends |
| Still too much for 10 seconds after that | The next one, and so on |
| All is well for 30 seconds | They get their speed back |

The memory counts only when no look in between was good. A sleep that ended late counts for 10 seconds, so one alone does nothing.

### Which program

- The cause is what grew since the last moment in which all was well: memory, or work of the processor when Windows does not answer. When one program outside of the fence, with all its processes of the same name, grew more than all the agents together, nothing ends and the notice names it.
- Of the agents it is the program that grew most. When it was started by the same program as the last one that ended, that one ends instead, because it would start more of them. Of many small ones it is also the one that starts them.
- Never Claude Code, a program of the editor, its server for the tools, or anything outside of the job. It opens the process first and then checks the time of its start, the job, its name and its parent, so an id that is used again cannot hit another program. What it cannot find out counts as a no.
- A server of the person that Claude Code itself starts, such as one for MCP, is a program of the agents.

### Who is told

- A notice in all the windows, until somebody closes it in one: the program, what it took, and the numbers. Also the messages, and the recorder with the kind `guard`.
- The conversation, with the result of its next command, or with the next message when the command worked behind the answer. Its agents are told too, each one once and for 10 minutes, because the editor does not know whose command it was.

### What it cannot catch

- **The two hangs of 2026-12-27 were not of the kind that it knows best.** The memory was not full. Both came while a script of the tests tied programs to one processor, which is strong evidence and no proof. Against that stands the fence, where a program cannot choose its processors. In the second hang no command answered for 5 minutes: the start of `cmd.exe` may show that, but nobody saw the guard do it.
- When Windows stops all at once, the guard stops with it. It needs 5 seconds to slow down, and 15 to end a program.
- When Windows does not answer, the program that worked most is a guess: one that holds a lock and does nothing can be the cause.
- It does not measure the disk or the video card.
- It ends the program and not what that one had started, which goes on and is looked at again.
- A program that ended can stay in the list of Windows for long when the computer is full. Until it is gone, nobody else ends for its memory.
- A hidden editor, such as one of an agent or of a check, has no guard.

`platform/guard_rules.cpp` decides and touches nothing, and `platform/guard.cpp` measures and ends. `tests/test_guard.py` checks both with numbers that are made up and programs that sleep. No test has ever brought a computer near its end.

## Limits

- A program can still put its own threads on one of the processors that it may use, or start others in a job of its own with fewer processors. It can never take those of the person, or have more than the fence gives.
- A program that knows the name of the job, which runs as the same user of Windows, can change its limits. Only one that wants to do that will, and it is not what the fence is for.
- What a service of Windows starts for a program is not under it, such as a scheduled task or a process made through WMI.
- It does not hold the disk or the video card.

From the documentation of Microsoft, and measured by `tests/test_ceiling.py`: [Nested Jobs](https://learn.microsoft.com/windows/win32/procthread/nested-jobs), [JOBOBJECT_BASIC_LIMIT_INFORMATION](https://learn.microsoft.com/windows/win32/api/winnt/ns-winnt-jobobject_basic_limit_information), [Job Objects](https://learn.microsoft.com/windows/win32/procthread/job-objects). In one thing Windows 11 does not do what they say: a program for which the job has no room is not ended, so the editor ends it.
