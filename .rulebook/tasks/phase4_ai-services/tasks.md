## 1. Implementation
- [x] 1.1 Interface of an adapter, the table of answers (empty, slow, refused, badKey, broken) and the order, without a network, with tests
- [x] 1.2 web_send with the key put in by the sender only for the addresses of the service, and [key] in what comes back
- [x] 1.3 The page AI Services drawn from a state in a file
- [x] 1.4 Store of the keys with CryptProtectData, and a key typed in the page
- [x] 1.5 First image from end to end: adapter of the local router, generate_image, job, services and the file in the project (first thing to see)
- [x] 1.6 Jobs that go on after the session, the window and the host
- [x] 1.7 Adapters of OpenAI, Meshy, Tripo, ElevenLabs, OpenRouter, Kimi and Jev — tests/test_services.py AdapterTest, MadeTest and QuestionTest, with stand-ins, never with a real service
- [x] 1.8 generate_3d, generate_speech, generate_sound, ask_model and judge — tests/test_services.py MadeTest and QuestionTest; the local router does not answer questions yet
- [x] 1.9 Import of keys from .env files: names only, the operator chooses — tests/test_services.py EnvLookTest and PageTest; a mod that asks the host itself is refused (test_a_mod_does_not_bring_keys)
- [x] 1.10 Questions about the cost and the change to a service paid by use — tests/test_services.py AskTest and PaidTest; to confirm by the owner: credit bought before asks each time too (kCreditAsksFirst), and the limits of an hour
- [ ] 1.11 Try Higgsfield, its Rodin and the image of Codex by hand with the operator, then their adapters
- [ ] 1.12 Local address for the programs of the developer, with a token for each project
- [x] 1.13 Test that looks for the value of a key in everything that was written
- [x] 1.14 First try of a conversation with a real key of OpenRouter, with a limit of money in it (from phase4_other-models-in-a-conversation) — proof: a question reached MiniMax M3 with the key of the owner, and then a whole conversation: the owner answered "Respondeu bem" on 2026-12-29 (.rulebook/sessions, session 0665a05c, 13:48 UTC). Not seen: the limit of money, which is set at OpenRouter; the editor sets none. The owner still has to change that key, because it was typed on the board

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [ ] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) — open: only for 1.11 and 1.12, which are not built; the rest is in docs/specs/ai-services.md, .rulebook/changes/ai-services.md and keys-from-env-files.md
- [ ] 2.2 Write tests covering the new behavior — open: only for 1.11 and 1.12; the rest is in tests/test_services.py and test_other_models.py
- [ ] 2.3 Run tests and confirm they pass — open: only for 1.11 and 1.12; the rest passed in run 52819132146 on 32e0b12
