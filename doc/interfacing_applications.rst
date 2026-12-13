.. _section-interfacing-applications:

***************************************************************
Interfacing with External Lattice Apps & Custom DDS Data Models
***************************************************************

``rtilatticeadapter`` and ``rtiprotobuftransf`` are completely
application-neutral: connecting to third-party **Anduril Lattice™ SDK**
sensors, autonomous agents, effectors, or Common Operational Picture (COP)
applications requires **zero C++ changes to the adapter**. All gRPC stream
selection, authentication, filtering, and schema mapping happen through *Routing
Service* XML (and, only when bridging into a custom legacy DDS IDL, a *Routing
Service* ``Processor`` plugin).

.. _section-lattice-topology:

1. Understanding Lattice's Hub-and-Spoke gRPC Topology
======================================================

Unlike raw socket protocols where sensors dial directly into *Routing Service*,
Anduril Lattice uses a **hub-and-spoke gRPC service architecture** (similar to
MQTT or Kafka). Both external Lattice SDK applications—such as
`anduril/sample-app-camera <https://github.com/anduril/sample-app-camera>`_,
`anduril/sample-app-auto-reconnaissance
<https://github.com/anduril/sample-app-auto-reconnaissance>`_,
`anduril/sample-app-ais-integration-grpc
<https://github.com/anduril/sample-app-ais-integration-grpc>`_, or custom
Python/Go/C++/Rust SDK agents—and ``rtilatticeadapter`` connect **as gRPC
clients** to the same Lattice endpoint:

.. code-block:: text

    +-----------------------------------+       +-----------------------------------+
    | External Lattice SDK Apps         |       | RTI Routing Service               |
    |  - Radar / EO / ADS-B Publishers  |       |  - rtilatticeadapter (gRPC client)|
    |  - Taskable Effectors / Agents    |       |  - rtiprobuftransf + .pbdesc      |
    +-----------------+-----------------+       +-----------------+-----------------+
                      |                                           |
                      | gRPC (EntityManagerAPI / TaskManagerAPI)  |
                      +--------------------+----------------------+
                                           |
                                           v
                         +-----------------------------------+
                         | Anduril Lattice gRPC Endpoint     |
                         |  A) Lattice Sandbox (TLS :443)    |
                         |  B) Tactical Lattice Node (mTLS)  |
                         |  C) Local Broker / Mock (:50051)  |
                         +-----------------------------------+

Switching ``rtilatticeadapter`` between those three environments requires only
``<connection>`` property or environment-variable changes:

* **A. Cloud Lattice Sandboxes** (used with ``anduril/sample-app-*``):
  Export ``LATTICE_ENDPOINT``, ``ENVIRONMENT_TOKEN``, and ``SANDBOXES_TOKEN``
  and set ``<use_tls>true</use_tls>``. ``rtilatticeadapter`` injects both
  ``authorization: Bearer ...`` and ``anduril-sandbox-authorization: Bearer ...``
  metadata headers automatically.
* **B. Tactical / Edge Lattice Nodes**:
  Set ``endpoint``, ``<use_tls>true</use_tls>``, ``bearer_token``, and optional
  PEM certificate paths (``root_certs_file``, ``client_cert_file``,
  ``client_key_file``) for mTLS.
* **C. Offline / Air-Gapped Development**:
  Point both your Lattice SDK apps and ``rtilatticeadapter`` at a local gRPC
  broker (such as ``lattice_mock_server`` on ``127.0.0.1:50051``) with
  ``<use_tls>false</use_tls>``.

.. _section-lattice-recipes:

2. Bidirectional Sensor & Effector Tasking Recipes
==================================================

Recipe A — Ingesting Lattice Sensor Tracks & Handling Track Deletion
--------------------------------------------------------------------

External Lattice radar, EO/IR, RF, and ADS-B integrations publish tracks via
``EntityManagerAPI``. Configure ``stream_entities`` with ``template=TRACK`` so
friendly ``ASSET`` heartbeats or ``GEO`` overlays are filtered before
deserialization, and enable ``dispose_on_delete=true`` if you want DDS
``NOT_ALIVE_DISPOSED`` lifecycle notifications when a track expires:

.. code-block:: xml

    <input connection="lattice">
        <stream_name>stream_entities</stream_name>
        <registered_type_name>RTI::Lattice::Message</registered_type_name>
        <property>
            <value>
                <element><name>template</name><value>TRACK</value></element>
                <element><name>dispose_on_delete</name><value>true</value></element>
                <element><name>heartbeat_period_millis</name><value>15000</value></element>
            </value>
        </property>
    </input>

Recipe B — Tasking an External Lattice Effector / Agent from DDS
----------------------------------------------------------------

When an external effector or autonomous vehicle is connected to Lattice via
``TaskManagerAPI.ListenAsAgent``, a DDS Command & Control application can issue
tasks (such as ``Engage``, ``VisualId``, or ``Investigate``) and track their
execution lifecycle (``STATUS_ACK`` -> ``STATUS_EXECUTING`` ->
``STATUS_DONE_OK``) using ``create_task``, ``cancel_task``, and
``stream_tasks``:

.. code-block:: xml

    <!-- 1. Send CreateTaskRequest from DDS -> Lattice TaskManagerAPI.CreateTask -->
    <route name="DdsCreateTaskToLattice">
        <dds_input participant="dds">
            <topic_name>LatticeCreateTaskOut</topic_name>
            <registered_type_name>lattice_dds::CreateTaskRequest</registered_type_name>
        </dds_input>
        <output connection="lattice">
            <stream_name>create_task</stream_name>
            <registered_type_name>RTI::Lattice::Message</registered_type_name>
            <property>
                <value>
                    <element><name>payload_mode</name><value>raw</value></element>
                </value>
            </property>
            <transformation plugin_name="GatewayPlugins::ProtobufTransformation">
                <input_type_name>lattice_dds::CreateTaskRequest</input_type_name>
                <property>
                    <value>
                        <element><name>transform_type</name><value>serialize</value></element>
                        <element><name>buffer_member</name><value>payload.data</value></element>
                        <element><name>descriptor_file</name><value>lattice_sdk.pbdesc</value></element>
                        <element><name>message_type</name><value>anduril.taskmanager.v1.CreateTaskRequest</value></element>
                    </value>
                </property>
            </transformation>
        </output>
    </route>

    <!-- 2. Monitor live Task status updates from Lattice -> DDS -->
    <route name="LatticeTaskEventsToDds">
        <input connection="lattice">
            <stream_name>stream_tasks</stream_name>
            <registered_type_name>RTI::Lattice::Message</registered_type_name>
        </input>
        <dds_output participant="dds">
            <topic_name>LatticeTaskUpdates</topic_name>
            <registered_type_name>lattice_dds::Task</registered_type_name>
            <transformation plugin_name="GatewayPlugins::ProtobufTransformation">
                <input_type_name>RTI::Lattice::Message</input_type_name>
                <property>
                    <value>
                        <element><name>transform_type</name><value>deserialize</value></element>
                        <element><name>buffer_member</name><value>payload.data</value></element>
                        <element><name>descriptor_file</name><value>lattice_sdk.pbdesc</value></element>
                        <element><name>message_type</name><value>anduril.taskmanager.v1.Task</value></element>
                    </value>
                </property>
            </transformation>
        </dds_output>
    </route>

Recipe C — Exposing a Native DDS Asset as a Taskable Lattice Agent
------------------------------------------------------------------

Conversely, to make a native DDS effector, UAV, or sensor taskable from the
Lattice UI or Lattice operators:

1. Publish its live ``Entity`` (with ``ontology.template = TEMPLATE_ASSET`` and
   ``task_catalog``) via ``publish_entities``.
2. Subscribe to ``listen_as_agent`` with ``agent_entity_ids`` set to that
   asset's ``entity_id``.
3. Publish ``anduril.taskmanager.v1.StatusUpdate`` samples back through an
   ``update_status`` ``<output>`` route (see
   ``examples/lattice-dds-bridge/lattice_to_dds_protobuf.xml``).

.. _section-lattice-custom-dds-models:

3. Integrating with Your Own DDS Data Model
===========================================

Just like RTI's standard **MQTT** or **Kafka** adapters, you never modify
``rtilatticeadapter`` to match an application's DDS topics:

* **Subset Schema Projection with ``lattice_sdk.pbdesc``**:
  ``proto/lattice_sdk.pbdesc`` bundles all 81 ``buf.build/anduril/lattice-sdk``
  ``.proto`` files, while ``rtiprotobuftransf`` matches DDS ``<struct>``
  members by name. Your XML ``<types>`` only need to declare the ``Entity`` or
  ``Task`` components your DDS participants actually read or write (for
  example, ``entity_id``, ``location.position``, ``mil_view``, and
  ``ontology``)—all other components on the wire are safely skipped.
* **Direct XML ``<route>`` vs. *Routing Service* ``<processor>`` Plugin**:

  - Use a **direct XML ``<route>``** (zero C++ code) when your DDS applications
    consume or produce ``lattice_dds::Entity`` / ``lattice_dds::Task`` topics
    directly.
  - Add a **Routing Service ``<processor>`` plugin** when bridging into an
    existing legacy C2 or sensor IDL that uses local Cartesian/grid coordinates
    instead of WGS84 ``latitude_degrees`` / ``longitude_degrees``, integer
    track IDs instead of string ``entity_id`` GUIDs, or custom engagement
    command/status topics:

.. code-block:: text

    Lattice Endpoint  <-- gRPC -->  rtilatticeadapter + rtiprobuftransf (lattice_sdk.pbdesc)
                                                        |
                                       lattice_dds::Entity / Task / CreateTaskRequest
                                                        |
                                              Routing Service <processor>
                                     (WGS84 <-> local grid, GUID <-> track_id, Any pack)
                                                        |
                                                        v
                                           Existing C2 / Sensor DDS Topics
