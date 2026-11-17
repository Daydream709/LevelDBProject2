# Future horizontal scaling design

The current implementation is a single-process, single-node database. It has
no network protocol, replication, distributed transaction coordinator, or
cross-node recovery. This note describes a possible future design; none of the
items below are implemented or validated by this project.

## Virtual partitions and routing

Partition series IDs into a fixed, large set of virtual partitions using a
stable hash. A routing table maps each virtual partition to a node and an
ownership epoch. Keep a series and its high-watermark state in the same
partition so strict timestamp ordering can be checked by its owner. Clients
route requests through a coordinator or a versioned routing cache; stale
owners reject writes whose epoch is no longer current.

## Migration and old read views

To move a partition, record a migration epoch and a source commit watermark.
Copy its immutable segments and high-watermark metadata to the destination,
then stream the source WAL suffix while the source continues accepting writes.
At cutover, fence source writes, persist the final source watermark, install the
partition at the destination, and publish a new routing epoch. The migration
log must make each copied transaction idempotent and distinguish source-owned
from destination-owned versions.

Readers capture a global read version, expiration boundary, and routing epoch.
During migration, the old owner must retain files and serve views that route to
its epoch; newer views route to the destination. Retire the source copy only
after no registered view, recovery root, or migration replay can reference it.
This needs durable lease or epoch reclamation across nodes, beyond the
process-local cursor references used today.

## Cross-partition batches and versions

A batch spanning partitions needs a coordinator protocol. One possible starting
point is a durable transaction record plus two-phase commit: each participant
validates ordering and expiration against its reserved tentative state, writes
prepared WAL records, and reports readiness; the coordinator durably decides
commit or abort; participants install the decision before the batch is
published. The coordinator must resolve in-doubt transactions after crashes,
and participants must retain prepared state until resolution. A replication
protocol and quorum rules would also be needed before claiming fault tolerance.

Queries require a consistent global version. A coordinator can publish only a
contiguous commit watermark after every participant has installed all earlier
transactions. It must pair that watermark with one expiration boundary and
route the resulting view to the correct ownership epochs. A single global
ordering service may become a throughput bottleneck and a failure dependency;
partition-local versions alone are insufficient for cross-partition atomic
visibility.

## Limits and unresolved problems

Migration creates temporary storage and I/O amplification. Network partitions
can leave prepared batches unresolved and force a choice between availability
and consistency. A globally advancing expiration boundary needs coordinated
durable publication. Hot series remain serialized by timestamp order and cannot
be made parallel merely by adding nodes; splitting one series would require a
separate ordering and merge protocol. These problems, along with replica
placement, repair, security, and operational tooling, are outside this
single-node implementation.
