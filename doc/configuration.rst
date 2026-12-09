.. _section-configuration:

*************
Configuration
*************

This section describes how to configure *Routing Service* *Lattice Adapter*.

All configuration is specified in *Routing Service*'s XML configuration file.

.. _section-load-lattice-plugin:

Load the Lattice Adapter Plugin
===============================

*Routing Service* *Lattice Adapter* must be registered as a *Routing Service*
plugin by using the ``<adapter_plugin>`` tag.

.. code-block:: xml

    <?xml version="1.0"?>
    <dds>
        <plugin_library name="GatewayPlugins">
            <adapter_plugin name="LatticeAdapter">
                <dll>rtilatticeadapter</dll>
                <create_function>RTI_RS_Lattice_AdapterPlugin_create</create_function>
            </adapter_plugin>
            <transformation_plugin name="ProtobufTransformation">
                <dll>rtiprotobuftransf</dll>
                <create_function>RTI_TSFM_ProtobufTransformationPlugin_create</create_function>
            </transformation_plugin>
        </plugin_library>
    </dds>

.. warning:: *Routing Service* must be able to find the dynamic library
             (``librtilatticeadapter.so`` on Linux® systems,
             ``librtilatticeadapter.dylib`` on macOS® systems, or
             ``rtilatticeadapter.dll`` on Windows® systems) and, when using
             structured Protobuf conversion, ``rtiprotobuftransf``.

.. _section-register-lattice-datatypes:

Register Lattice Data Types
===========================

*Routing Service* *Lattice Adapter* exposes data to *Routing Service* using the
*DDS Type* named ``RTI::Lattice::Message``:

.. code-block:: xml

    <?xml version="1.0"?>
    <dds>
        <types>
            <module name="RTI">
                <module name="Lattice">
                    <struct name="MessagePayload" nested="true">
                        <member name="data" sequenceMaxLength="-1" type="byte" />
                    </struct>
                    <struct name="Message">
                        <member name="entity_id" stringMaxLength="128" type="string" />
                        <member name="task_id" stringMaxLength="128" type="string" />
                        <member name="message_type" stringMaxLength="128" type="string" />
                        <member name="event_type" stringMaxLength="64" type="string" />
                        <member name="payload" type="nonBasic" nonBasicTypeName="RTI::Lattice::MessagePayload" />
                    </struct>
                </module>
            </module>
        </types>
    </dds>

Structured DDS types matching ``anduril.entitymanager.v1.Entity``,
``anduril.taskmanager.v1.Task``, and ``anduril.taskmanager.v1.StatusUpdate``
are transformed automatically into and out of ``payload.data`` by
``rtiprotobuftransf`` using ``proto/lattice_sdk.pbdesc``.

.. _section-configure-qos:

Configure QoS
=============

Because ``RTI::Lattice::Message`` uses an unbounded byte sequence, configure
fragmented sample allocation and pool buffer limits on your default QoS
profile:

.. code-block:: xml

    <?xml version="1.0"?>
    <dds>
        <qos_library name="MyQosLib">
            <qos_profile name="MyQos" is_default_qos="true">
                <datareader_qos>
                    <reader_resource_limits>
                        <dynamically_allocate_fragmented_samples>true</dynamically_allocate_fragmented_samples>
                    </reader_resource_limits>
                    <property>
                        <value>
                            <element>
                                <name>dds.data_reader.history.memory_manager.fast_pool.pool_buffer_max_size</name>
                                <value>10485760</value>
                            </element>
                        </value>
                    </property>
                </datareader_qos>
                <datawriter_qos>
                    <property>
                        <value>
                            <element>
                                <name>dds.data_writer.history.memory_manager.fast_pool.pool_buffer_max_size</name>
                                <value>10485760</value>
                            </element>
                        </value>
                    </property>
                </datawriter_qos>
            </qos_profile>
        </qos_library>
    </dds>

.. _section-connect-lattice:

Connect to an Anduril Lattice Environment
=========================================

Create a ``<connection>`` element referencing ``LatticeAdapter``. If
``endpoint``, ``bearer_token``, or ``sandboxes_token`` are omitted from XML,
``rtilatticeadapter`` automatically reads the standard Lattice SDK environment
variables ``LATTICE_ENDPOINT``, ``ENVIRONMENT_TOKEN``, and ``SANDBOXES_TOKEN``:

.. code-block:: xml

    <connection name="lattice" plugin_name="GatewayPlugins::LatticeAdapter">
        <property>
            <value>
                <element>
                    <name>endpoint</name>
                    <value>my-env.env.sandboxes.developer.anduril.com:443</value>
                </element>
                <element>
                    <name>use_tls</name>
                    <value>true</value>
                </element>
            </value>
        </property>
        <register_type name="RTI::Lattice::Message" type_ref="RTI::Lattice::Message" />
    </connection>

.. _section-route-lattice-to-dds:

Route Data from Lattice to DDS
==============================

Use ``<input connection="lattice">`` with ``stream_entities``
(``EntityManagerAPI.StreamEntityComponents``), ``listen_as_agent``
(``TaskManagerAPI.ListenAsAgent``), or ``stream_tasks``
(``TaskManagerAPI.StreamTasks``):

.. code-block:: xml

    <route name="LatticeTracksToDds">
        <input connection="lattice">
            <stream_name>stream_entities</stream_name>
            <registered_type_name>RTI::Lattice::Message</registered_type_name>
            <property>
                <value>
                    <element>
                        <name>template</name>
                        <value>TRACK,ASSET</value>
                    </element>
                    <element>
                        <name>heartbeat_period_millis</name>
                        <value>30000</value>
                    </element>
                </value>
            </property>
        </input>
        <dds_output participant="dds">
            <topic_name>LatticeEntities</topic_name>
            <registered_type_name>lattice_dds::Entity</registered_type_name>
            <transformation plugin_name="GatewayPlugins::ProtobufTransformation">
                <input_type_name>RTI::Lattice::Message</input_type_name>
                <property>
                    <value>
                        <element><name>transform_type</name><value>deserialize</value></element>
                        <element><name>buffer_member</name><value>payload.data</value></element>
                        <element><name>descriptor_file</name><value>lattice_sdk.pbdesc</value></element>
                        <element><name>message_type</name><value>anduril.entitymanager.v1.Entity</value></element>
                    </value>
                </property>
            </transformation>
        </dds_output>
    </route>

.. _section-route-dds-to-lattice:

Route Data from DDS to Lattice
==============================

Use ``<output connection="lattice">`` with ``publish_entities`` (persistent
client-streaming ``EntityManagerAPI.PublishEntities`` for high-rate tracks),
``publish_entity`` (unary ``EntityManagerAPI.PublishEntity``), ``create_task``,
``update_status``, or ``cancel_task``:

.. code-block:: xml

    <route name="DdsEntitiesToLattice">
        <dds_input participant="dds">
            <topic_name>DdsEntitiesOut</topic_name>
            <registered_type_name>lattice_dds::Entity</registered_type_name>
        </dds_input>
        <output connection="lattice">
            <stream_name>publish_entities</stream_name>
            <registered_type_name>RTI::Lattice::Message</registered_type_name>
            <transformation plugin_name="GatewayPlugins::ProtobufTransformation">
                <input_type_name>lattice_dds::Entity</input_type_name>
                <property>
                    <value>
                        <element><name>transform_type</name><value>serialize</value></element>
                        <element><name>buffer_member</name><value>payload.data</value></element>
                        <element><name>descriptor_file</name><value>lattice_sdk.pbdesc</value></element>
                        <element><name>message_type</name><value>anduril.entitymanager.v1.Entity</value></element>
                    </value>
                </property>
            </transformation>
        </output>
    </route>

.. _section-lattice-properties:

Lattice Configuration Properties
================================

Connection Properties
---------------------

.. list-table:: Connection Properties
    :widths: 28 16 56
    :header-rows: 1

    * - Property
      - Default
      - Description
    * - ``endpoint``
      - ``$LATTICE_ENDPOINT``
      - Target Lattice gRPC host/port (appends ``:443`` when ``use_tls=true`` and no port is given).
    * - ``use_tls``
      - ``true``
      - Enable TLS/mTLS channel credentials (set ``false`` for plaintext local servers/proxies).
    * - ``bearer_token``
      - ``$ENVIRONMENT_TOKEN``
      - Bearer token sent in the ``authorization`` gRPC metadata header.
    * - ``sandboxes_token``
      - ``$SANDBOXES_TOKEN``
      - Optional Lattice Sandboxes token sent in ``anduril-sandbox-authorization``.
    * - ``root_certs_file``
      - *(system roots)*
      - Optional PEM CA bundle for tactical/edge Lattice nodes.
    * - ``client_cert_file`` / ``client_key_file``
      - *(none)*
      - Optional client certificate and private key PEM files for mTLS.
    * - ``ssl_target_name_override``
      - *(none)*
      - Optional TLS SNI / target name override.
    * - ``keepalive_time_ms``
      - ``30000``
      - HTTP/2 keepalive ping interval in milliseconds.
    * - ``max_queue_size``
      - ``2048``
      - Maximum queued inbound samples per ``StreamReader``.
    * - ``initial_backoff_ms`` / ``max_backoff_ms``
      - ``500`` / ``30000``
      - Exponential backoff bounds for stream reconnection and transient RPC retries.
    * - ``metadata.<header>``
      - *(none)*
      - Additional custom gRPC metadata key/value attached to every call.

StreamReader (``<input>``) Properties
-------------------------------------

.. list-table:: StreamReader Properties
    :widths: 28 18 54
    :header-rows: 1

    * - Property
      - Default
      - Description
    * - ``rpc``
      - ``<stream_name>``
      - Built-in alias (``stream_entities``, ``listen_as_agent``, ``stream_tasks``, ``listen_manual_control``) or ``/pkg.Service/Method``.
    * - ``payload_mode``
      - ``inner``
      - ``inner`` (extract ``Entity`` / ``Task``), ``event`` (``EntityEvent`` / ``TaskEvent`` / ``ExecuteRequest``), or ``raw`` (full gRPC response).
    * - ``buffer_member``
      - ``payload.data``
      - Dot-separated member path on the output DDS sample receiving the Protobuf bytes.
    * - ``components_to_include``
      - *(all)*
      - Comma-separated entity component filter for ``stream_entities``.
    * - ``update_per_entity_limit_ms``
      - ``0``
      - Per-entity server-side rate limit in milliseconds for ``stream_entities``.
    * - ``heartbeat_period_millis``
      - ``30000``
      - Server heartbeat interval for ``stream_entities``.
    * - ``agent_entity_ids``
      - *(empty)*
      - Comma-separated agent entity IDs for ``listen_as_agent``.
    * - ``task_type_urls`` / ``task_type_prefix``
      - *(empty)*
      - Task specification type filter for ``stream_tasks``.
    * - ``event_type``
      - ``*``
      - Comma-separated filter (e.g. ``CREATED,UPDATE,PREEXISTING`` or ``EXECUTE_REQUEST``).
    * - ``template`` / ``platform_type``
      - ``*``
      - Comma-separated ontology template (e.g. ``TRACK,ASSET``) or ``platform_type`` filter.
    * - ``entity_id`` / ``task_id``
      - ``*``
      - Comma-separated ID filter.
    * - ``emit_heartbeats``
      - ``false``
      - When ``true``, forwards server heartbeat frames onto DDS.
    * - ``dispose_on_delete``
      - ``false``
      - Mark ``SampleInfo`` as ``NOT_ALIVE_DISPOSED`` on ``EVENT_TYPE_DELETED``.

StreamWriter (``<output>``) Properties
--------------------------------------

.. list-table:: StreamWriter Properties
    :widths: 28 18 54
    :header-rows: 1

    * - Property
      - Default
      - Description
    * - ``rpc``
      - ``<stream_name>``
      - Built-in alias (``publish_entity``, ``publish_entities``, ``override_entity``, ``remove_entity_override``, ``create_task``, ``update_status``, ``cancel_task``, ``send_manual_control_frame``) or ``/pkg.Service/Method``.
    * - ``rpc_kind``
      - *(auto)*
      - Explicit ``unary`` or ``client_stream`` override for custom ``/pkg.Service/Method`` paths.
    * - ``payload_mode``
      - ``inner``
      - ``inner`` wraps ``Entity`` into ``PublishEntity(ies)Request`` and ``StatusUpdate`` into ``UpdateStatusRequest``; ``raw`` sends ``payload.data`` directly as the gRPC request.
    * - ``buffer_member``
      - ``payload.data``
      - Dot-separated member path holding serialized Protobuf bytes.
    * - ``rpc_timeout_ms``
      - ``10000``
      - Per-attempt deadline for unary RPCs in milliseconds.
    * - ``max_retries``
      - ``3``
      - Automatic retry count on transient gRPC status codes.
