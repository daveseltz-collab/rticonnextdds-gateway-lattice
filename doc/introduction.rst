.. _section-introduction:

************
Introduction
************

*RTI®* *Routing Service* *Lattice Adapter* (``rtilatticeadapter``) is a plugin
for *RTI* *Routing Service* that enables bidirectional communication between
*Anduril Lattice™* environments over **gRPC + Protocol Buffers v3** and *RTI
Connext DDS* domains.

Using *Routing Service* *Lattice Adapter*, *Routing Service* connects directly
to *Lattice* gRPC services—including ``anduril.entitymanager.v1.EntityManagerAPI``,
``anduril.taskmanager.v1.TaskManagerAPI``, and
``anduril.videomanager.v1.VideoManagerAPI``—over TLS/mTLS (or plaintext for
local edge proxies and test servers) with ``ENVIRONMENT_TOKEN`` and
``SANDBOXES_TOKEN`` bearer authentication, automatic exponential-backoff
reconnection, heartbeat filtering, and high-throughput client-streaming ingest
(``PublishEntities``).

*Routing Service* *Lattice Adapter* exposes wire payloads to *Routing Service*
using a clean byte-envelope *DDS Type* (``RTI::Lattice::Message``) and pairs
directly with the companion `RTI Routing Service Protobuf Transformation
<https://github.com/daveseltz-collab/rticonnextdds-gateway-protobuf>`_
(``rtiprotobuftransf``) and the bundled ``proto/lattice_sdk.pbdesc`` descriptor
set to transform structured *DDS* topics to and from binary Protocol Buffers v3
*Lattice* ``Entity``, ``Task``, and ``StatusUpdate`` messages with zero custom
code.
