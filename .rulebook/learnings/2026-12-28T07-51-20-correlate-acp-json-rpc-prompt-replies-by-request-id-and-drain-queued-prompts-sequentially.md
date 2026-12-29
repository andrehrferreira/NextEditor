# Correlate ACP JSON-RPC prompt replies by request ID and drain queued prompts sequentially
**Source**: manual
**Date**: 2026-12-28
**Technique**: native-editor
**Check**: Run python -m unittest test_agy.py (covers control acks, deny, always, cancel, error results, meta turnUsage, and sequential queueing).
Cause: AgyLink treated any unregistered JSON-RPC response (e.g. session/set_model, session/set_mode) as completion of session/prompt, emitting a bogus result and dropping the real response; FlushWaiting also tried to send all queued prompts at once and never ran after turn completion. Fix: track m_activePromptId for session/prompt and pop one waiting prompt in FlushWaiting() when a turn completes.