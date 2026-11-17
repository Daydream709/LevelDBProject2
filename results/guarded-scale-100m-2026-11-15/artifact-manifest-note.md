# Artifact manifest note

The original `artifacts.sha256` referenced the workspace path
`build/smoke_bench` with recorded SHA-256
`7339918887b57bdd23981f845e1b64a1e09fdfe734f0be45496d975b02fc03b2`.
That executable was not copied into this run directory and is no longer
available at the recorded hash. The current workspace binary differs. The
run-local engine source, smoke driver, scale guard, environment, status, and
raw samples remain available. The regenerated `artifacts.sha256` covers those
retained run-local evidence files and excludes `database-retained`, the
persistent base dataset. It does not claim to reproduce the unavailable
executable byte-for-byte.
