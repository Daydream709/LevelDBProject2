# Corrected unpinned checkpoint backlog run

The corrected harness completed successfully and verified all 36,800 points
after reopen. It recorded a peak of 32,768 buffered points, 7,755 buffer-limit
rejections, three completed checkpoints, and a 0.648 s drain after writer stop.

This run was not CPU-pinned and lacks a complete environment/provenance snapshot;
it is retained as an exploratory repeat. The pinned and fully recorded result is
[`maintenance-backlog-pinned-2026-11-16`](../maintenance-backlog-pinned-2026-11-16/README.md).
