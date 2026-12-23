# Migration notes

Migration notes describe user-visible breaking changes, deprecations, and
automatic or manual fixes between Aegir versions.

- [0.1.0-m0](0.1.0-m0.md) — initial M0 baseline (no migrations).
- [0.2.0-m1](0.2.0-m1.md) — M1 adds structs/enums, match, casts, moves, and parameter-only references; 5 new keywords, new token bytes, 17 new diagnostics.
- [0.3.0-m2](0.3.0-m2.md) — M2 adds native C backend/runtime/optimizer, value-only `extern "C"` FFI, OS-thread concurrency (`spawn`/channels/mutex/atomics), 5 new keywords, 14 new builtins, 3 diagnostics, 2 traps, bytecode v3, and verification gates.
- [0.4.0-m3](0.4.0-m3.md) — M3 adds contracts/verification, debug info/timing, JSON diagnostics, and security/CI/release tooling.
- [0.5.0-m4](0.5.0-m4.md) — M4 adds modules/packages, in-language stdlib, arrays/`for`/strings/generics, and fmt/lint/doc/test/lsp/bench tools.
- [0.6.0-m5](0.6.0-m5.md) — M5 adds stability/deprecation policy, `aegir fix` codemods and `W0200`/`E0347` diagnostics, compatibility corpus, agent-ergonomics JSON/determinism harness, community process/onboarding, and the self-hosting subset compiler/fixpoint lane.

Future milestones add one `<version>.md` page per release with breaking
changes, before/after examples, deprecation tables, and fix guidance. The
compatibility policy is normative in [`spec/version.md`](../../../spec/version.md).
