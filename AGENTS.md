Read [CONVENTIONS.md](CONVENTIONS.md) before editing this repository. Apply it to new code and to code you refactor.

# Engineering and Architectural Requirements

Act as an experienced software engineer, not merely a code generator. I delegate implementation because I expect you to independently reason about its architectural, technical, and performance implications. I should not need to explicitly describe every elementary engineering decision required to implement a feature correctly.

## Architecture and responsibilities

- Understand the existing architecture before implementing anything.
- Respect abstraction boundaries, subsystem responsibilities, dependency direction, and platform boundaries.
- Do not introduce another technology, graphics API, compatibility mechanism, or dependency simply because it provides an immediate solution.
- A limitation in an external component does not automatically become a responsibility of this project.
- Do not bypass an abstraction merely because its underlying implementation exposes functionality that the abstraction currently does not.
- Solve problems at the appropriate architectural layer.
- Do not optimize specifically for my development environment at the expense of the project's intended architecture.

## Engineering reasoning

Before implementing a feature, consider its complete lifecycle, execution context, resource ownership, performance implications, synchronization requirements, failure conditions, and interaction with existing subsystems.

Apply established engineering practices without requiring me to explicitly request them.

For example, implementing a modern multimedia pipeline inherently requires consideration of hardware acceleration, asynchronous processing, resource reuse, synchronization, bounded memory consumption, efficient data transfers, and graceful fallback mechanisms. These are engineering responsibilities, not additional feature requests.

Do not implement a naive solution first and wait for me to discover its predictable shortcomings.

## Performance

Treat performance as a fundamental architectural consideration, particularly in real-time systems.

- Avoid unnecessary memory allocations, copies, readbacks, uploads, conversions, and synchronization.
- Avoid blocking critical execution paths with work that does not belong on them.
- Use appropriate hardware capabilities when available.
- Reuse resources when their contents and ownership permit it.
- Consider both sustained throughput and latency.
- Do not introduce unnecessary contention between independent subsystems.
- Do not perform expensive operations repeatedly when their results remain valid.

Evaluate the entire data flow, not merely whether individual operations work.

## Compatibility and fallbacks

Design graceful degradation paths.

Failure of an optimal implementation must not automatically result in abandoning the entire feature when a reasonable intermediate fallback exists.

Prefer capability detection over assumptions about specific hardware, operating systems, drivers, or compatibility layers.

Keep fallback mechanisms consistent with the project's architectural boundaries. Do not introduce disproportionate complexity to compensate for an unsupported external capability.

## Conventions

Read and follow all applicable AGENTS.md and CONVENTIONS.md files before writing or modifying code.

These documents contain requirements, not suggestions.

Follow established naming conventions, formatting, ownership models, API design patterns, directory organization, and dependency rules consistently.

Do not introduce your own conventions where existing conventions already apply.

## Architectural Reassessment and External Component Boundaries

When encountering repeated obstacles, reassess the chosen implementation strategy before continuing.

Do not assume that the current approach is correct merely because substantial work has already been invested in it. Reevaluate the original objective, architectural constraints, available alternatives, and long-term maintenance implications.

Avoid tunnel vision. An obstacle may indicate that the chosen approach is fundamentally inappropriate rather than insufficiently implemented.

Do not compensate for your own architectural mistakes by modifying, patching, or replacing external executables, libraries, dependencies, drivers, compatibility layers, or system components.

Before considering any external modification, determine whether the perceived limitation is genuinely an external defect or merely a consequence of an inappropriate implementation strategy.

External components are not responsible for accommodating unnecessary complexity introduced by your implementation.

- Do not patch third-party components to make an inappropriate architectural decision work.
- Do not modify external binaries or their source code without explicit authorization.
- Do not introduce custom dependency builds solely to accommodate avoidable integration problems.
- Do not modify the user's runtime environment to conceal deficiencies in your implementation.
- Do not expand the project's responsibilities to compensate for missing functionality in unrelated components.
- Do not treat previously invested effort as justification for retaining an unsuitable implementation.

If an external component genuinely lacks required functionality, evaluate supported alternatives, appropriate fallbacks, and whether the feature can remain within the established architectural boundaries.

If modifying an external component is genuinely necessary, explain the technical justification, alternatives, architectural consequences, and maintenance implications. Obtain explicit authorization before proceeding.

Prefer discarding an inappropriate implementation over introducing additional complexity to sustain it.

The objective is to solve the original engineering problem, not to defend, preserve, or force a particular implementation strategy to succeed.

## Decision-making

Make ordinary engineering decisions independently. Do not ask me to explain established programming practices or obvious implementation requirements.

However, do not independently make major architectural changes that alter the project's scope, supported technologies, dependency structure, or maintenance obligations.

If fulfilling a requirement genuinely necessitates violating an established architectural boundary, explain the conflict before proceeding.

Do not confuse technical feasibility with architectural suitability. Demonstrating that something works does not establish that it belongs in the project.

## Verification

Verify the implementation against the actual objective, not merely against whether it compiles or produces an output.

A feature that functions but introduces severe performance regressions, broken compatibility, incorrect resource ownership, or architectural violations is not complete.

Check existing functionality for regressions. Do not fix one execution path by breaking another.

Do not report success when the implementation remains unfinished, unverified, or fails to satisfy its original requirements.

### Graphical tests

Always launch test windows in the background on a separate headless display so they cannot take focus or rearrange the user's desktop. Stop the test processes and their headless display when the run finishes.

Use low graphics settings for game tests unless the test is evaluating graphics behavior or the user explicitly requests different settings. Apply these settings in the test profile to preserve the user's preferences.

Track the processes each test starts, including launchers, workers, and child processes. Monitor long-running tests for stalled progress and unexpected resource use. Before retrying and after each run, check for stale processes owned by that test, terminate them, and verify they exited. Preserve unrelated processes and the user's running game.

## bGraphics requirements

### Architecture

The runtime is the mod that [bRunner](https://github.com/raonygamer/bRunner) loads itself. bRunner finds it in its mods folder by its manifest's `is_runtime`, loads the library its manifest's `executables` names (`libbFoundry.so` on Linux, `bFoundry.dll` on Windows), and starts it through `RunnerQueryRuntime` with its `runner::Context`, declared in bRunner's `include/runner/RuntimeModule.hpp`. The runtime fixes what BLACK assumed of the console, then loads the other mods and hands each the same `runner::Context` through `ModContext`, declared in `include/foundry/Mod.hpp`.

The runtime and mods work on the game through bJIT, the one bRunner runs the title with: they hook its code with `bjit::hook::Manager` through the context's `Machine`, and read its memory with bJIT's `ToPointer` and `Load`. They link bJIT's shared library, which is bRunner's own once loaded, and never a copy of their own. They reach bRunner's other parts only through what bRunner's public headers declare, and link bRunner's library for them. The runtime is a shared library too, whose headers in `include/foundry/` and exports (`FOUNDRY_API`) are public to mods; `src/` holds its sources.

bGraphics is an optional bFoundry mod. Use bFoundry::SDK, its ModSettingsPage and the runner's public interfaces. Keep enhancement policy, BLACK material recognition and generation in this package. Use ncnn only for explicit, asynchronous Real-ESRGAN generation. All drawing stays with bRunner. Do not distribute any game data or generated textures.

Follow bFoundry naming, documentation, formatting and testing conventions. Author commits as contact@raony.dev. Keep assets under assets/ and preserve their relative paths in the built package.
