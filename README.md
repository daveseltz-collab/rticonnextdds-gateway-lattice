# RTI Routing Service Lattice Adapter

[![Connext DDS](https://img.shields.io/badge/RTI%20Connext%20DDS-7.3%2B-blue)](https://www.rti.com/products/connext-dds-professional)
[![Anduril Lattice](https://img.shields.io/badge/Anduril%20Lattice-gRPC%20%2B%20Protobuf%20v3-darkgreen)](https://developer.anduril.com/)

**rticonnextdds-gateway-lattice** is a standalone **RTI® Routing Service Adapter Plugin** (`rtilatticeadapter`) that enables bidirectional communication between **Anduril Lattice™** (`EntityManagerAPI`, `TaskManagerAPI`, `VideoManagerAPI`) over **gRPC** and **RTI Connext DDS** domains.

Modeled directly on the [RTI Routing Service Kafka Adapter](https://community.rti.com/static/documentation/gateway/current/adapters/kafka/index.html) and [rticonnextdds-gateway-sapient](https://github.com/daveseltz-collab/rticonnextdds-gateway-sapient), `rtilatticeadapter` exposes Lattice gRPC wire payloads using a clean byte-envelope DDS type (`RTI::Lattice::Message`) and delegates all structured Protocol Buffers v3 serialization and deserialization to **[rticonnextdds-gateway-protobuf](https://github.com/daveseltz-collab/rticonnextdds-gateway-protobuf)** (`rtiprotobuftransf`) using the bundled `proto/lattice_sdk.pbdesc` descriptor set (mirrored from [`buf.build/anduril/lattice-sdk`](https://buf.build/anduril/lattice-sdk)).

## Key Capabilities

- **Entity COP Streaming & High-Rate Publishing (`anduril.entitymanager.v1.EntityManagerAPI`)**
  - `stream_entities` (`StreamEntityComponents` server stream) with automatic heartbeat filtering, server-side component/rate-limit configuration, and client-side `event_type`, `template` (`TRACK`, `ASSET`, `GEO`), `platform_type`, and `entity_id` filtering
  - `publish_entities` (`PublishEntities` persistent HTTP/2 client stream) for high-frequency radar/sensor track ingest
  - `publish_entity`, `override_entity`, and `remove_entity_override` unary RPCs
- **Agent Tasking & C2 (`anduril.taskmanager.v1.TaskManagerAPI`)**
  - `listen_as_agent` (`ListenAsAgent` server stream) delivering `ExecuteRequest`, `CancelRequest`, and `CompleteRequest` events for taskable DDS assets/effectors
  - `stream_tasks` (`StreamTasks` server stream) and `listen_manual_control` (`ListenForManualControlFrames`)
  - `create_task`, `update_status` (`UpdateStatus`), `cancel_task`, and `send_manual_control_frame` unary RPCs
- **Authentication, Edge TLS/mTLS & Resilience**
  - Reads `LATTICE_ENDPOINT`, `ENVIRONMENT_TOKEN` (`authorization: Bearer ...`), and `SANDBOXES_TOKEN` (`anduril-sandbox-authorization: Bearer ...`) automatically or from XML `<connection>` properties
  - Supports custom root CA bundles and client certs (`root_certs_file`, `client_cert_file`, `client_key_file`) for tactical/offline Lattice deployments, or `use_tls=false` for local test servers
  - Built-in exponential-backoff reconnection and transient gRPC status retry
- **Zero Duplicate Protobuf Code**
  - Pairs directly with **[rticonnextdds-gateway-protobuf](https://github.com/daveseltz-collab/rticonnextdds-gateway-protobuf)** (`rtiprotobuftransf`) and `proto/lattice_sdk.pbdesc`

## Documentation

Full documentation (formatted in Sphinx reStructuredText matching the [RTI Routing Service Kafka Adapter](https://community.rti.com/static/documentation/gateway/current/adapters/kafka/index.html) manual):

* [Welcome to RTI Routing Service Lattice Adapter](doc/index.rst)
  * [1. Introduction](doc/introduction.rst)
  * [2. Configuration](doc/configuration.rst)
    * [2.1. Load the Lattice Adapter Plugin](doc/configuration.rst#load-the-lattice-adapter-plugin)
    * [2.2. Register Lattice Data Types](doc/configuration.rst#register-lattice-data-types)
    * [2.3. Configure QoS](doc/configuration.rst#configure-qos)
    * [2.4. Connect to an Anduril Lattice Environment](doc/configuration.rst#connect-to-an-anduril-lattice-environment)
    * [2.5. Route Data from Lattice to DDS](doc/configuration.rst#route-data-from-lattice-to-dds)
    * [2.6. Route Data from DDS to Lattice](doc/configuration.rst#route-data-from-dds-to-lattice)
    * [2.7. Lattice Configuration Properties](doc/configuration.rst#lattice-configuration-properties)
  * [3. Interfacing with External Lattice Apps & Custom DDS Data Models](doc/interfacing_applications.rst)
    * [3.1. Lattice Hub-and-Spoke gRPC Topology (Sandbox, Tactical mTLS, Local Broker)](doc/interfacing_applications.rst#understanding-lattice-s-hub-and-spoke-grpc-topology)
    * [3.2. Bidirectional Sensor & Effector Tasking Recipes](doc/interfacing_applications.rst#bidirectional-sensor-effector-tasking-recipes)
    * [3.3. Integrating with Your Own DDS Data Model](doc/interfacing_applications.rst#integrating-with-your-own-dds-data-model)
  * [4. Additional Resources & Companion Plugins](doc/additional_resources.rst)
  * [5. Release Notes](doc/release_notes.rst)
  * [6. Copyrights](doc/copyright.rst)

### Building HTML Documentation Locally

```sh
pip install -r doc/requirements.txt
sphinx-build -b html doc build/doc/html
```
*(Or pass `-DRTIGATEWAY_ENABLE_DOCS=ON` when configuring CMake.)*

## Requirements

- **RTI Connext DDS Professional** 7.3.0 or newer (tested with 7.7.0 LTS)
- **CMake** 3.14+
- **gRPC (C++)** (`gRPC::grpc++`, e.g., via `vcpkg install grpc:x64-windows` or system package)
- C++17 compiler (Visual Studio 2019/2022, GCC 9+, Clang 10+)
- **[rticonnextdds-gateway-protobuf](https://github.com/daveseltz-collab/rticonnextdds-gateway-protobuf)** (`rtiprotobuftransf`) when transforming `RTI::Lattice::Message` payloads directly to/from structured DDS types using `proto/lattice_sdk.pbdesc`

## Building

### Windows (PowerShell)

```powershell
cmake -S . -B build -A x64 `
  -DCMAKE_TOOLCHAIN_FILE=C:\RTI\vcpkg\scripts\buildsystems\vcpkg.cmake `
  -DCONNEXTDDS_DIR=C:\RTI\rti_connext_dds-7.7.0
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

### Linux / macOS

```sh
cmake -S . -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DCONNEXTDDS_DIR=/path/to/rti_connext_dds-7.7.0
cmake --build build
ctest --test-dir build --output-on-failure
```

This produces:
- `rtilatticeadapter.dll` (Windows Release) / `rtilatticeadapterd.dll` (Windows Debug)
- `librtilatticeadapter.so` (Linux) / `librtilatticeadapter.dylib` (macOS)

## Example: Bidirectional Lattice ↔ Connext DDS Bridge

See **[examples/lattice-dds-bridge](examples/lattice-dds-bridge/README.md)** for a complete runnable C++ example (`lattice_mock_server` + `lattice_dds_app` + Routing Service configurations using `rtilatticeadapter` and `rtiprotobuftransf`).
