---
type: added
---
- **Multi-provider agent links (Claude, ACP, Codex), in the code; all but Claude still switched off:** unified `AgentLink` interface behind Claude Code, generic Agent Client Protocol (`AcpLink` for Antigravity, OpenCode, Gemini, Kimi, and custom ACP agents via `agent.acp-agents`), and Codex (`codex app-server`), with per-provider isolated account folders and timeline handoff between providers.
