# CI evidence - the green pipeline

Workflow `.github/workflows/ci.yml`: labs with gcc, clang and sanitizers, clang-tidy, coverage
floors, traceability (strict), the capstone gates (`tools/capstone_gates.sh all`) and the
gate demonstration (`tools/demo_gates.sh`). Latest successful runs, queried with `gh run list`:

| Branch | Commit | Trigger | Result | Started (UTC) | Run |
|---|---|---|---|---|---|
| capstone/verification-closure | `5682a3b` | pull_request | success | 2026-12-11T01:03:55Z | https://github.com/hmtien259-arch/spacecraft-fsw-lab/actions/runs/48687006122 |
| capstone/verification-closure | `5682a3b` | push | success | 2026-12-11T01:03:42Z | https://github.com/hmtien259-arch/spacecraft-fsw-lab/actions/runs/48686976454 |
| main | `c202bc9` | push | success | 2026-12-11T00:37:52Z | https://github.com/hmtien259-arch/spacecraft-fsw-lab/actions/runs/48683260841 |
| main | `3ad8fee` | push | success | 2026-12-09T00:55:12Z | https://github.com/hmtien259-arch/spacecraft-fsw-lab/actions/runs/48200296537 |
