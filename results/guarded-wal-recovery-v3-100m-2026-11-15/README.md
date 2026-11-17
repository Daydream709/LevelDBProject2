# Current v3 100M-base WAL recovery

This run cloned the retained, fully verified 100M-point baseline, synchronously
committed 1,000 batches of 1,000 points, and SIGKILLed the writer after every
batch was acknowledged and before a new checkpoint. It used the current v3
source and executable hashes in `provenance/sha256.json`, with the engine
pinned to CPUs 0–3. `disk-device.txt` identifies Amazon EBS storage. SIGKILL is
not a power-loss test.

The uncheckpointed WAL was 24,028,036 bytes. Reopen read the full WAL, replayed
1,000 transactions and 1,000,000 points, and became ready in 0.422404 seconds.
The recovery process HWM was 30,300 KiB; the supervisor sampled 32,656 KiB peak
HWM. The full scan verified all 101,000,000 baseline and replayed points.

`result.jsonl`, `events.log`, `samples.jsonl`, `environment.json`, and source
hashes preserve the evidence. The 233-second overall run includes the complete
post-readiness scan; service readiness itself was under half a second. This is
a warm-cache EBS run, not local-SSD or power-loss acceptance.
