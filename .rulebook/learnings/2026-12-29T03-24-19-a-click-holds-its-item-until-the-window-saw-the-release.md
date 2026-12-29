# A click holds its item until the window saw the release
**Source**: manual
**Date**: 2026-12-29
**Tags**: imgui, tests, clicks
**Technique**: native-editor
**Check**: tests/test_mods.py PanelTest test_a_click_reaches_what_moves_under_it_once_and_nothing_else: buttons that jump at a known frame
**Proven**: yes
Cause: ImGui sees a press in the frame after the one in which it was sent, and the release one later. Hands pressed at the place that the item had one frame ago and forgot the item, so a button that moved in one of those two frames (limits of the account, a new section over a list) was missed, and what stood there was pressed instead. Load alone did not show it; a sweep that clicks at every frame around the change did. Fix in src/app/hands.cpp: after each frame look if the item is under the mouse; if not, release outside of the window and begin again. To know if a click worked, ask ImGui (ActiveId after the press, HoveredId after the release), because a second click would close again what the first opened.