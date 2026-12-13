# Anduril Lattice to RTI Connext DDS Bridge Example

This runnable example demonstrates **bidirectional gRPC + Protocol Buffers v3** integration between **Anduril Lattice** (`EntityManagerAPI` and `TaskManagerAPI`) and **RTI Connext DDS** using:

- **`rtilatticeadapter`** (`rticonnextdds-gateway-lattice`) — Lattice gRPC transport adapter (`RTI::Lattice::Message`)
- **[`rtiprotobuftransf`](https://github.com/daveseltz-collab/rticonnextdds-gateway-protobuf)** (`rticonnextdds-gateway-protobuf`) — Protobuf v3 reflection transformation plugin using `lattice_sdk.pbdesc`

It works **both** offline against the included `lattice_mock_server` executable **and** live against an Anduril Lattice Sandbox or tactical Lattice node.

## Architecture

```text
+-----------------------------------+   gRPC (StreamEntityComponents,   +-----------------------------------+
| Anduril Lattice Environment       |      PublishEntities,             | RTI Routing Service               |
|  - Live Lattice Sandbox (TLS:443) | <--- ListenAsAgent, ------------> |  - rtilatticeadapter (gRPC)       |
|  - OR lattice_mock_server (:50051)|      UpdateStatus)                |  - rtiprotobuftransf (Protobuf v3)|
+-----------------------------------+                                   +-----------------+-----------------+
                                                                                          |
                                                                                          | RTI Connext DDS (Domain 0)
                                                                                          v
                                                                        +-----------------------------------+
                                                                        | lattice_dds_app (C++)             |
                                                                        |  - Subscribes COP Entities/Tasks  |
                                                                        |  - Publishes DDS Assets & ACKs    |
                                                                        +-----------------------------------+
```

Two Routing Service XML configurations are provided:

| Configuration File | Plugins Used | Routes |
|---|---|---|
| `lattice_to_dds_raw.xml` | `rtilatticeadapter` only | `StreamEntityComponents` -> `LatticeRawEntities` (`RTI::Lattice::Message`) |
| `lattice_to_dds_protobuf.xml` | `rtilatticeadapter` + `rtiprotobuftransf` | Bidirectional `Entity` COP sync + `ListenAsAgent` / `UpdateStatus` tasking |

---

## 1. Build the Adapter, Mock Server, and DDS Application

From the root of `rticonnextdds-gateway-lattice`:

### Windows (PowerShell)

```powershell
cmake -S . -B build -A x64 `
  -DCMAKE_TOOLCHAIN_FILE=C:\RTI\vcpkg\scripts\buildsystems\vcpkg.cmake `
  -DCONNEXTDDS_DIR=C:\RTI\rti_connext_dds-7.7.0 `
  -DRTIGATEWAY_ENABLE_EXAMPLES=ON
cmake --build build --config Release
```

### Linux / macOS

```sh
cmake -S . -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DCONNEXTDDS_DIR=/path/to/rti_connext_dds-7.7.0 \
  -DRTIGATEWAY_ENABLE_EXAMPLES=ON
cmake --build build
```

---

## 2. Run Locally with `lattice_mock_server`

From `build/examples/lattice-dds-bridge/Release` (Windows) or `build/examples/lattice-dds-bridge` (Linux/macOS):

### Terminal 1 — Start the Local Lattice gRPC Server

```powershell
.\lattice_mock_server.exe
```

### Terminal 2 — Start RTI Routing Service

#### Option A: Structured Bidirectional Mode (`rtilatticeadapter` + `rtiprotobuftransf`)

Ensure `rtiprotobuftransf` (built from [`rticonnextdds-gateway-protobuf`](https://github.com/daveseltz-collab/rticonnextdds-gateway-protobuf)) and its Protobuf runtime DLLs are in the directory or on `PATH` / `LD_LIBRARY_PATH`:

```powershell
$env:PATH = "$PWD;C:\RTI\rti_connext_dds-7.7.0\lib\x64Win64VS2017;$env:PATH"
C:\RTI\rti_connext_dds-7.7.0\bin\rtiroutingservice.bat `
  -cfgFile lattice_to_dds_protobuf.xml `
  -cfgName LatticeProtobufBridge `
  -pluginSearchPath .
```

#### Option B: Raw Envelope Mode (`rtilatticeadapter` only)

```powershell
$env:PATH = "$PWD;C:\RTI\rti_connext_dds-7.7.0\lib\x64Win64VS2017;$env:PATH"
C:\RTI\rti_connext_dds-7.7.0\bin\rtiroutingservice.bat `
  -cfgFile lattice_to_dds_raw.xml `
  -cfgName LatticeRawBridge `
  -pluginSearchPath .
```

### Terminal 3 — Run `lattice_dds_app`

```powershell
.\lattice_dds_app.exe
```

---

## 3. Connecting to a Live Anduril Lattice Sandbox

To point Routing Service at a live Lattice Sandbox instead of `lattice_mock_server`:

1. Export your Lattice credentials:
   ```powershell
   $env:LATTICE_ENDPOINT = "<your-env>.env.sandboxes.developer.anduril.com"
   $env:ENVIRONMENT_TOKEN = "<your-lattice-bearer-token>"
   $env:SANDBOXES_TOKEN = "<your-sandboxes-bearer-token>"
   ```
2. In `<connection name="lattice">`, omit `endpoint` (so `rtilatticeadapter` reads `LATTICE_ENDPOINT`, `ENVIRONMENT_TOKEN`, and `SANDBOXES_TOKEN` automatically) and set `<use_tls>true</use_tls>`.

Any external Lattice SDK application—such as [`anduril/sample-app-camera`](https://github.com/anduril/sample-app-camera), [`anduril/sample-app-auto-reconnaissance`](https://github.com/anduril/sample-app-auto-reconnaissance), [`anduril/sample-app-ais-integration-grpc`](https://github.com/anduril/sample-app-ais-integration-grpc), or a custom Python/Go/C++/Rust SDK agent—connected to that same Lattice Sandbox (or local broker) exchanges entities and tasks with Connext DDS automatically. See **[doc/interfacing_applications.rst](../../doc/interfacing_applications.rst)** for hub-and-spoke architecture details, `CreateTask` / `ListenAsAgent` effector recipes, and custom DDS IDL mapping patterns.
