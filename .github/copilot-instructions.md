# KilnManager project notes

This file is the source of truth for workspace instructions. Keep the root `AGENTS.md` file synchronized with these instructions when either file changes.

- Do not prompt for git actions such as commit, push, branch creation, reset, or checkout. Wait for the user to explicitly request them.
- Develop each new feature on its own feature branch created from `main`; avoid committing directly to `main`. This is a standing request: create the branch when work on a new feature starts. Commits, pushes, merges, and pull requests still wait for the user to ask.

- Target board: `dfrobot_firebeetle2_esp32e`
- Framework: Arduino on PlatformIO
- Keep sensor transport, temperature conversion, kiln control, and HTTP presentation separate.
- Outputs must default to off and remain off when no valid thermocouple reading exists.
- Route every heating decision through `SafetyMonitor` via `KilnController`; latched safety faults must block all output until deliberately cleared.
- Do not treat ordinary AC SSR drive as high-frequency PWM; use time-proportional windows.
- Drive both phase SSRs from one GPIO (GPIO 25) through one shared driver; never bridge the mains phases or allow independent relay commands.
- Keep the Gravity CT1780 1-Wire implementation aligned with its hardware documentation and require live validation before kiln operation.
