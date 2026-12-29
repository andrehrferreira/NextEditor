# Proposal: phase3_emoji-in-colour

## Why
The chat and the question box showed a question mark where a text has an emoji, so the owner could not see what a message has in it before an agent sends it (owner, 2026-12-28).

## What Changes
Every text of the editor shows the emoji of Windows in their colours, opened only when the first one is drawn.

## Impact
- Affected specs: none
- Affected code: src/ui/emoji_font, theme, text_page, sign_fonts, code_view
- Breaking change: NO
- User benefit: A message with emoji can be read before it is sent
