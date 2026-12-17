## Summary

<!-- 2–4 sentences: what changed and why it matters at the system level. -->

## Related work

<!-- Link issue, ticket, member task (e.g. M2), or protocol section. -->

- Task / member:
- Spec: `docs/protocol.md` §
- Issue:

## Type of change

- [ ] New feature
- [ ] Bug fix
- [ ] Breaking change (requires coordinated merge / protocol bump)
- [ ] Refactor (no intended behavior change)
- [ ] Build / Makefile / tooling
- [ ] Tests only
- [ ] Documentation or chore

## Scope

Areas touched (check all that apply):

- [ ] `common/` (protocol, config, taskcfg, transport, crc32)
- [ ] `server/` (queue, dispatch, workers, clients, staging, beacon, main)
- [ ] `worker/`
- [ ] `client/`
- [ ] `tests/unit/`
- [ ] `tests/integration/`
- [ ] `Makefile` / build
- [ ] `docs/` / README
- [ ] Other:

Protocol / config headers changed?

- [ ] No
- [ ] Yes — coordinated with M1 (`protocol.h` + `docs/protocol.md` together)

## Key changes

<!-- Bullets of the important behavioral or API changes. -->

-

## Validation

Checks actually run (check only what you ran):

- [ ] `make test`
- [ ] `make debug` (ASan/UBSan) and re-ran tests
- [ ] `make` / `make all` (binaries that exist)
- [ ] `make server` / `make worker` / `make client` (as applicable)
- [ ] `make integration` (when `tests/integration/run_local.sh` exists)
- [ ] Manual multi-process demo (server + worker + client)

## Manual test steps

<!-- Numbered steps a reviewer can follow. Omit if N/A (pure library/unit-test PR). -->

1.
2.
3.

## Evidence

<!-- Paste `make test` output, note sanitizer results, or describe how to reproduce. -->

```
# paste command output here
```

## Deployment / merge notes

- [ ] No special steps
- [ ] Merge order dependency (e.g. needs M1 / M6 first)
- [ ] Requires build-flag or port overrides (`CFLAGS_EXTRA=…`)
- [ ] Requires local runtime dirs (`staging/`, `workdir.*`) cleanup via `make distclean`
- [ ] Other:

Details:

## Reviewer notes

<!-- Risky areas, known follow-ups, API contracts for other members, review focus. -->

-

## Checklist before review

- [ ] I self-reviewed the diff
- [ ] `make test` passes on this branch
- [ ] I did not edit `protocol.h` / `config.h` unless this is an M1-coordinated change
- [ ] New `.c` files live under the owning folder (`server/`, `worker/`, `client/`, `common/`)
- [ ] Commits use `[Type]: description` and the branch follows `M#-Name`
- [ ] I noted any follow-up work or known gaps for reviewers
