## 1. Implementation
- [x] 1.1 Interface of an adapter, the table of answers (empty, slow, refused, badKey, broken) and the order, without a network, with tests
- [x] 1.2 web_send with the key put in by the sender only for the addresses of the service, and [key] in what comes back
- [x] 1.3 The page AI Services drawn from a state in a file
- [x] 1.4 Store of the keys with CryptProtectData, and a key typed in the page
- [x] 1.5 First image from end to end: adapter of the local router, generate_image, job, services and the file in the project (first thing to see)
- [x] 1.6 Jobs that go on after the session, the window and the host
- [x] 1.7 Adapters of OpenAI, Meshy, Tripo, ElevenLabs, OpenRouter, Kimi and Jev — tests/test_services.py AdapterTest, MadeTest and QuestionTest, with stand-ins, never with a real service
- [x] 1.8 generate_3d, generate_speech, generate_sound, ask_model and judge — tests/test_services.py MadeTest and QuestionTest; the local router does not answer questions yet
- [ ] 1.9 Import of keys from .env files: names only, the operator chooses
- [x] 1.10 Questions about the cost and the change to a service paid by use — tests/test_services.py AskTest and PaidTest; to confirm by the owner: credit bought before asks each time too (kCreditAsksFirst), and the limits of an hour
- [ ] 1.11 Try Higgsfield, its Rodin and the image of Codex by hand with the operator, then their adapters
- [ ] 1.12 Local address for the programs of the developer, with a token for each project
- [x] 1.13 Test that looks for the value of a key in everything that was written
- [ ] 1.14 First try of a conversation with a real key of OpenRouter, with a limit of money in it (from phase4_other-models-in-a-conversation)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [ ] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits)
- [ ] 2.2 Write tests covering the new behavior
- [ ] 2.3 Run tests and confirm they pass
