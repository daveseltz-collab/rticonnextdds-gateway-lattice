.. _section-additional-resources:

********************
Additional Resources
********************

This section contains a list of additional resources for *Routing Service*
*Lattice Adapter*.

.. _section-examples:

Examples
========

Examples are located under ``<Repository root>/examples``:

* ``examples/lattice-dds-bridge`` — Complete runnable bidirectional example
  pairing ``rtilatticeadapter`` with ``rtiprotobuftransf`` and
  ``proto/lattice_sdk.pbdesc`` to bridge *Anduril Lattice* ``EntityManagerAPI``
  and ``TaskManagerAPI`` streams with *RTI Connext DDS* Domain 0 (includes both
  a standalone ``lattice_mock_server`` for offline validation and instructions
  for live *Lattice Sandboxes*).

If you have provided CMake with an installation directory, examples will be
installed under
``<CMake Installation directory>/share/rti_gateway_lattice/examples``.

.. _section-companion-protobuf:

Companion Protobuf v3 Transformation Plugin
===========================================

All structured conversion between *Anduril Lattice* ``.proto`` schemas
(``proto/lattice_sdk.pbdesc``, mirrored from `buf.build/anduril/lattice-sdk
<https://buf.build/anduril/lattice-sdk>`_) and *DDS* topics is provided by the
companion `RTI Routing Service Protobuf Transformation
<https://github.com/daveseltz-collab/rticonnextdds-gateway-protobuf>`_
(``rtiprotobuftransf``) repository.

To refresh ``proto/lattice_sdk.pbdesc`` from the public Buf Schema Registry:

.. code-block:: sh

    python scripts/update_lattice_pbdesc.py
