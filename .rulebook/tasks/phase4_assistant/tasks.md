The voice is built (the owner asked for it on 2027-01-01, before 1.1). What is open is its first day with a true microphone and the voice of a person, which holds nothing back of 1.0.

## 1. Implementation
- [x] 1.1 The bar drawn from a state in a file, with zoom, contrast and Esc (first thing to see)
- [x] 1.2 The talk: claude with only the tools of the assistant, the line of the windows, a fresh start, notes and account, tried with tests/fake_claude.py
- [x] 1.3 Sentences of the person kept by number, and tell that passes them word for word
- [x] 1.4 take_order in the window, with the mark by Jarvis, and the text with and without a confirmation (OrderTest in tests/test_assistant.py; the text without a confirmation is written and gets its test with 1.6, which is the first to send one)
- [x] 1.5 Global shortcut, icon beside the clock, and the answer about the open windows from their reports (test_the_keys_and_the_icon_call_the_bar_and_taken_keys_change_nothing, test_with_no_window_open_the_keys_show_the_bar_and_it_names_the_projects_of_before in tests/test_assistant.py; the icon with its number was drawn to a picture and looked at)
- [x] 1.6 Confirmation: list of words, project on the bar, click, Enter, and the order without a risky word that goes after 2 seconds (test_what_waits_for_the_person_and_what_goes_by_itself, test_a_sentence_for_two_projects_waits_in_both, BarTest and OrderTest in tests/test_assistant.py)
- [x] 1.7 Questions and permissions of the windows on the bar, answered by their id (QuestionTest, test_questions_wait_on_the_bar_and_a_number_answers_without_a_model, and the press and the order out of sight in BarTest, tests/test_assistant.py)
- [x] 1.8 News with fixed sentences, by kind, and CI after a push (test_news_are_fixed_sentences_by_kind, test_after_a_push_the_runs_are_watched_until_they_end with a stand-in for gh, tests/test_assistant.py)
- [x] 1.9 Test that a model that claims an approval never gets one through (test_a_model_that_claims_an_approval_reaches_no_conversation, test_an_order_without_a_confirmation_goes_by_itself_and_never_reads_as_confirmed)
- [ ] 1.10 nextvoice.exe: microphone, name and mute, with the dot on the bar and the icon; false calls and CPU measured for a day — open: the day with the microphone of the owner. Built and tried with files of sound: no false call in 89 minutes of speech, about 1% of one core in silence (tests/test_nextvoice.py, tests/test_assistant_voice_bar.py)
- [x] 1.11 Text from speech, confirma with the project, and the voices of Windows; time and errors measured and written in the spec (tests/test_assistant_voice.py; the whole way with the true files: a sentence became an order, confirma sent it, the answer was spoken into a file)
- [x] 1.12 The rest of the first commit of the host: the settings assistant.* and keep.* (settings/editor-default.json, test_every_setting_is_used_and_every_used_one_is_declared). Those of the voice (.voice, .voice-name, .name, .quiet, .full-screen) come with 1.10 and 1.11 (was 1.1 of phase4_host-leftovers)
- [x] 1.13 HostLink in the editor, off the thread of the window: starts the host from its copy outside of the job, and the status bar shows that it runs (first thing to see) (was 1.2 of phase4_host-leftovers)
- [x] 1.14 nexteditor.exe --bar in main.cpp, and the host opens the bar again when it falls (BarLifeTest in tests/test_assistant.py). The voice comes back in the same way with 1.10, which makes it (was 1.3 of phase4_host-leftovers)
- [x] 1.15 Life: two starts at once, end when nothing needs it, 3 falls in 5 minutes, start with Windows by setting (was 1.4 of phase4_host-leftovers)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits)
- [x] 2.2 Write tests covering the new behavior
- [x] 2.3 Run tests and confirm they pass
