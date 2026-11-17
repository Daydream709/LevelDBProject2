# Post-unlock 24 MB WAL recovery

Using source `b019db52a517a9d032f69b1e23658d0e900283ba31ce0ddbe738235caf8fa458`, the guarded runner cloned the retained 100M-point checkpoint, wrote and acknowledged 1,000 uncheckpointed transactions of 1,000 points each, then SIGKILLed the engine and reopened it.

| Measurement | Result |
| --- | ---: |
| WAL size / bytes read | 24,028,036 / 24,028,036 bytes |
| Transactions / points replayed | 1,000 / 1,000,000 |
| Recovery ready | 0.418864 s |
| Recovery process peak HWM (sampled) | 32,756 KiB |
| Full verification | Passed for all 101,000,000 points |
| Runner wall time including full verification | 172.852 s |

Raw result, samples, events, environment, status, source snapshots and hashes
are retained here. `disk-device.txt` identifies Amazon Elastic Block Store on
ext4. The run used a warm page cache and SIGKILL; it is not a power-loss or
local-SSD test. `status.json` records `success: true` and `course_acceptance:
false`.
