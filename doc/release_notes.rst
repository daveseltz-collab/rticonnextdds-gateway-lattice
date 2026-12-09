.. _section-release-notes:

*************
Release Notes
*************

.. _section-new-features:

New Features (December 2026)
============================

1. Initial standalone release of *RTI* *Routing Service* *Lattice Adapter*
   (``rtilatticeadapter``) supporting *Anduril Lattice* gRPC services
   (``EntityManagerAPI``, ``TaskManagerAPI``, ``VideoManagerAPI``, and custom
   gRPC endpoints), TLS/mTLS + ``ENVIRONMENT_TOKEN`` / ``SANDBOXES_TOKEN``
   authentication, persistent client-streaming ``PublishEntities``, server
   streaming with heartbeat suppression and ontology/event filtering, and
   direct composition with ``rtiprotobuftransf``.

.. _section-supported-platforms:

Supported Platforms
===================

*RTI* *Routing Service* *Lattice Adapter* is expected to build and run on the
platforms in :numref:`tablesupportedplatforms`.

.. _tablesupportedplatforms:

.. list-table:: Supported Platforms
    :widths: 30 70
    :header-rows: 1

    * - Platform
      - Operating System
    * - Linux systems
      - All Linux platforms supported by *RTI* *Routing Service*.
    * - macOS systems
      - All macOS platforms supported by *RTI* *Routing Service*.
    * - Windows systems
      - All Windows platforms supported by *RTI* *Routing Service*.
