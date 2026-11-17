# Artifact manifest note

The original `artifacts.sha256` referenced `build/soak_bench` with recorded
SHA-256 `f67a01351d39003ba0c49ee41d6b948ec274220d31091e1e82d8a036c162943c`.
That executable was not copied into this run directory and is no longer
available at the recorded workspace path. The current workspace binary has a
different hash. The run-local engine source, soak driver, guard script,
environment, status, and raw samples remain available. The regenerated
`artifacts.sha256` covers those retained run-local files; it does not claim to
reproduce the unavailable executable byte-for-byte.
