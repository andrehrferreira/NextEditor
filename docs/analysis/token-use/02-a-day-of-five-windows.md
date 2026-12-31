# A day of five windows

Measured on 2026-12-31 at 02:55 over the last 24 hours, with `zig-out/gate/day.py 24`: 359 agents, 17 conversations, 17,900 requests. Only sizes were read. The unit is the one of [the first study](01-where-the-tokens-go.md): shares are for comparing, not a bill.

## Result

| Window | Agents | Conversation | Together |
|---|---|---|---|
| Assets3D | 28% | 7% | 35% |
| UzMesh | 20% | 4% | 24% |
| UzEngine | 19% | 3% | 22% |
| NextEditor | 9% | 5% | 14% |
| UzPainter | 2% | 1% | 3% |
| All | 79% | 21% | |

Of the agents, 85% is Opus, 10% Fable (photography and hair in Assets3D), 5% Sonnet, and almost nothing Haiku.

## Against the first study

| | 28/12 | 31/12 | Goal |
|---|---|---|---|
| Cache written again | 15.7% | 10.6% | 4% |
| Spent over 200 thousand tokens of context | 48% | 18% | 20% |

Agents hand over at 150 thousand tokens now, so only conversations are long: 80% of what they cost is over 200 thousand.

## What is left to save

| Change | Saves, of everything | What it costs |
|---|---|---|
| Sonnet for the simpler half of the agents that use Opus | about 17% | More work can come back. The choice is by task, not by project |
| Conversations sum themselves up at 300 thousand tokens instead of 530 | about 4% | The conversation forgets details sooner |
| Opus instead of Fable for photography and hair | about 3% | The owner judges the pictures |
| No cache written again by agents that wait | up to 9% | None. 345 times in the day, most in Assets3D and UzEngine |
| A smaller start for agents, now 35 thousand tokens | up to 13%, for all of the start | Not studied: how much of it can go |

The savings overlap. The first line supposes that half of the cost of Opus moves and that the tokens stay the same.

**The table of models in the editor does not help here.** It only acts on agents without a model of their own. Projects name the model for most, and it knew 4 of 344 starts as tests or searches: under 1%.

**Hypothesis:** part of what is written again comes from commands that stood still, because the editor asked for the limits over the pipe of the conversation. That is corrected. Measure again after a day.
