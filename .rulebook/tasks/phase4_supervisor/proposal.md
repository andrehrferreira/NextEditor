# Proposal: phase4_supervisor

## Why
A smaller model errs in simple steps and judges its own pictures as right, so the person finds the faults. Asked by the owner on 2026-12-29 after the Llama of Assets3D.

## What Changes
A larger model checks each step that a smaller model hands in, the editor keeps the next step shut, after two failures the larger model does the step, and repaired faults become lines of the directive. Design: docs/specs/supervisor.md

## Impact
- Affected specs: none
- Affected code: none
- Breaking change: NO
- User benefit: none
