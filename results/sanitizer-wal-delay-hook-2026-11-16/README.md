# WAL delay hook under ASan/UBSan

Clang compiled the fault-injection storage-error test with AddressSanitizer and UndefinedBehaviorSanitizer, then passed the short-write, partial-WAL/checkpoint ENOSPC, and WAL fdatasync EIO recovery cases with a 1 ms injected pre-sync delay. The test printed: short-write loops, partial WAL/checkpoint ENOSPC, and WAL fdatasync EIO recovery passed

Leak detection was disabled because this host does not support the required ptrace behavior. The EBS volume is treated as SSD-equivalent per user direction; the test uses syscall-level error injection and does not measure hardware failures.

The exact database/test source, headers, binary, compiler command, environment, output, and artifact hashes are preserved here.
