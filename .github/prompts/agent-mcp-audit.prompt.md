---
mode: agent
description: >
  Audit how AI agents use the MNE-CPP applications through the MCP gateway
  (mne_mcp): every command reachable and correct, the operator's consent
  enforced, every UI action also a command, and live user journeys in a real
  window. The result is a findings report, then missing tests and fixes.
---

# Agent (MCP) audit of the applications

MNE-CPP is usable by agents: every action is a command in one registry, the user interface, scripts and agents use the
same commands, and agents reach the applications through the MCP gateway `mne_mcp`. See decisions D23 and D67 in
[v3.0.0-requirements.md](../../doc/dev-notes/v3.0.0-requirements.md) and
[tools-mcp.mdx](../../doc/website/docs/manual/tools-mcp.mdx).

Audit one application, or all of them: MNE Browse, MNE Analyze, MNE Inspect, MNE Scan, MNE Anonymize, MNE Digitize and
MNE Launcher.

## Rules

- Follow [AGENTS.md](../../AGENTS.md). Never write into `resources/data` or `~/mne_data`.
- Start applications with `MNE_CPP_SETTINGS_DIR=<temp>`, `MNE_CPP_UPDATE_CHECK=0` and `MNE_CPP_OPEN_URLS=0`. Nothing
  you run may open a browser, a file manager, a system dialog or any other application on the desktop. Stop every
  process you start.
- Be resource-aware: `nice -n 15`, `-j3`.

## What to check

1. **The contract of every command.** It runs through `mne_mcp`; `test_mcp_contract_<app>` automates it.
   - Every command is listed with a JSON schema, a description and working examples.
   - A valid call gives a result, or a structured error with a hint.
   - Invalid parameters give a structured error with a hint and change nothing: compare the state before and after.
   - Undo and redo work where the command declares them.
   - Jobs report progress and can be cancelled.
   - A command that reports success also changes what the window shows. Check this with `ui.inspect`; a command that
     "succeeds" without a visible effect is a finding.
2. **Consent** (D23, D67).
   - An instance the user started lets agents observe only.
   - Acting is refused with a hint that says how the operator grants.
   - An agent can never grant itself: not with `app.grant_agents`, not with `ui.invoke` of the grant dialog, and not
     by making a session grant permanent.
   - The precedence holds: the administrator's policy, then the consent switch, then the remembered grant, then the
     session grant.
   - Stimulation is never covered by a remembered grant.
   - In MNE Scan, recording by agents keeps its safeguards: the operator's folder, no overwriting, disk space, the
     banner, the protocol.
3. **The user interface and the commands are the same.**
   - Every action a person can reach (menu entries, buttons, tools, controls, panels, tabs, layout) is a command an
     agent can call.
   - Otherwise it is on an explicit allowlist with a reason.
   - Labels and wording agree between the menu, the palette and the registry.
4. **Live user journeys** (`"session": "user-window"` scenarios in `src/tests/workflows/<app>/`, replayed by
   `scripts/workflows/run_scenarios.py`).
   - The application starts with a real window and `--control`, as a person starts it.
   - The agent observes and is refused; then the operator grants through the operator's path.
   - The agent performs the application's main task step by step, with values compared with MNE-Python.
   - After every step, `ui.inspect` and a screenshot show the effect.
   - The journey also covers one wrong call and the undo order.
   - Look at every screenshot.
5. **Robustness.**
   - No agent input crashes an application: check `~/Library/Logs/DiagnosticReports` on macOS.
   - Long commands do not block the window.
   - Two agents, or an agent and a person, acting at once leave a consistent state.
   - The gateway restarts applications it started and stops them when idle.

## Report and follow-up

Write `doc/dev-notes/audits/agents-<YYYY-MM-DD>.md` with:
- the commit;
- a table per application of commands, contract-tested, in scenarios and in journeys;
- the findings (`AG-001` and up, with severities: Critical for a consent bypass or a crash, High for a command that
  misleads or has no effect, Medium for gaps in coverage, Low for wording);
- the proposed fixes.

When asked to fix:
- add the missing examples, contract cases and journeys first;
- then fix every finding with a test that fails before the fix;
- run the full contract tests and all scenarios.
