# <Feature Name> — RME Parity Report

## Reference
- RME Redux files consulted: `<path/to/file.cpp>`, `<path/to/file.h>`
- Target modules in TME: `<ImguiMapEditor/...>`

## Behavioral Contract
- Primary flow:
  1. ...
- Modifiers & shortcuts (`Alt` / `Shift` / `Ctrl` / keys):
  - ...
- Stack ordering / mutation semantics:
  - ...

## Edge Cases
- [ ] Empty tile / missing ground
- [ ] Map boundaries / negative coords
- [ ] Upper floors / parallax (`z < 7`)
- [ ] Undo / redo (including selection snapshot if applicable)
- [ ] Preview / commit parity (if applicable)

## Intentional Divergences (if any)
- None yet.

## Verification
- Test target: `<TargetName>` in `ImguiMapEditor/Tests/`
