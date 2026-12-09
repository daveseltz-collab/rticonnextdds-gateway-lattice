#pragma once

/**
 * @file LatticeEnvelope.hpp
 * @brief Protocol Buffers v3 wire builders, response unpackers, and metadata
 *        inspectors for Anduril Lattice gRPC APIs (EntityManagerAPI,
 *        TaskManagerAPI, VideoManagerAPI, and custom gRPC services).
 */

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace rti::gateway::lattice {

/** Streaming cardinality of a Lattice gRPC RPC. */
enum class RpcKind {
    Unary,        ///< Single request -> single response (e.g. PublishEntity, CreateTask).
    ClientStream, ///< Streaming requests -> single summary response (e.g. PublishEntities).
    ServerStream  ///< Single request -> streaming responses (e.g. StreamEntityComponents, ListenAsAgent).
};

/** Controls how `payload.data` is wrapped or unwrapped on gRPC streams. */
enum class PayloadMode {
    Inner,    ///< Unwrap inner domain message (e.g. Entity, Task, StatusUpdate).
    Event,    ///< Unwrap stream event wrapper (e.g. EntityEvent, TaskEvent, ExecuteRequest).
    Raw       ///< Pass raw gRPC request/response Protobuf frame unchanged.
};

/** Resolved metadata for a configured Lattice gRPC method. */
struct ResolvedLatticeRpc {
    std::string grpc_path;              ///< Full gRPC path `/package.Service/Method`.
    RpcKind kind = RpcKind::Unary;      ///< RPC streaming cardinality.
    std::string canonical_name;         ///< Short snake_case name (e.g. `stream_entities`).
    std::uint32_t request_wrap_tag = 0; ///< Non-zero field number when Inner wraps into request (e.g. 1 for PublishEntityRequest.entity).
};

/** Extracted routing metadata and payload bytes for an inbound or outbound Lattice frame. */
struct LatticeEnvelopeInfo {
    std::string entity_id;     ///< Entity GUID (`Entity.entity_id` or assignee `System.entity_id`).
    std::string task_id;       ///< Task GUID (`Task.version.task_id`, `CancelRequest.task_id`, etc.).
    std::string message_type;  ///< Full Protobuf message type name stored in `payload.data`.
    std::string event_type;    ///< Lifecycle event (`EVENT_TYPE_CREATED`, `EXECUTE_REQUEST`, etc.).
    std::string template_name; ///< Optional entity ontology template (`TEMPLATE_TRACK`, `TEMPLATE_ASSET`, etc.).
    std::string platform_type; ///< Optional entity ontology `platform_type` (`Radar`, `UAS`, etc.).
    std::string task_type_url; ///< Optional `Task.specification.type_url`.
    bool is_heartbeat = false; ///< True when the server frame is a keepalive heartbeat.
    std::string payload_bytes; ///< Extracted binary Protobuf payload according to `PayloadMode`.
};

/** Configuration parameters for building `StreamEntityComponentsRequest`. */
struct StreamEntitiesOptions {
    std::vector<std::string> components_to_include;
    bool include_all_components = true;
    std::uint32_t update_per_entity_limit_ms = 0;
    std::uint32_t heartbeat_period_millis = 30000;
    bool preexisting_only = false;
    bool include_post_expiry = false;
};

/** Configuration parameters for building `ListenAsAgentRequest`. */
struct ListenAsAgentOptions {
    std::vector<std::string> entity_ids;
    std::uint32_t heartbeat_interval_ms = 30000;
};

/** Configuration parameters for building `StreamTasksRequest`. */
struct StreamTasksOptions {
    std::uint32_t update_per_task_limit_ms = 0;
    std::uint32_t heartbeat_interval_ms = 30000;
    bool exclude_preexisting_tasks = false;
    std::vector<std::string> task_type_urls;
    std::string task_type_prefix;
    std::string parent_task_id;
};

// --- Protobuf v3 binary wire primitives ---

void append_varint(std::string& buffer, std::uint64_t value);
void append_length_delimited(std::string& buffer, std::uint32_t field_number, std::string_view data);
void append_uint32_field(std::string& buffer, std::uint32_t field_number, std::uint32_t value);
void append_bool_field(std::string& buffer, std::uint32_t field_number, bool value);
void append_double_field(std::string& buffer, std::uint32_t field_number, double value);

// --- RPC resolution & enum parsing ---

PayloadMode parse_payload_mode(std::string_view text);

/**
 * @brief Resolves a friendly Lattice stream/RPC name (such as `publish_entity`,
 *        `publish_entities`, `stream_entities`, `listen_as_agent`, `stream_tasks`,
 *        `create_task`, `update_status`, `cancel_task`) or an explicit
 *        `/package.Service/Method` path.
 */
ResolvedLatticeRpc resolve_lattice_rpc(
        std::string_view name_or_path,
        bool is_input_stream,
        std::string_view explicit_rpc_kind = {});

// --- Request builders ---

std::string build_stream_entity_components_request(const StreamEntitiesOptions& options);
std::string build_listen_as_agent_request(const ListenAsAgentOptions& options);
std::string build_stream_tasks_request(const StreamTasksOptions& options);
std::string build_listen_manual_control_request(std::string_view task_id);

/**
 * @brief Wraps an outbound payload into the target gRPC request message when
 *        `mode == PayloadMode::Inner` and the RPC wraps a domain object in a
 *        single field (e.g. `PublishEntityRequest.entity`, `PublishEntitiesRequest.entity`,
 *        `UpdateStatusRequest.status_update`).
 */
std::string prepare_outbound_request_bytes(
        const ResolvedLatticeRpc& rpc,
        PayloadMode mode,
        std::string_view raw_payload);

// --- Inbound response unpackers & inspectors ---

LatticeEnvelopeInfo inspect_entity_bytes(std::string_view entity_bytes);
LatticeEnvelopeInfo inspect_task_bytes(std::string_view task_bytes);

LatticeEnvelopeInfo unpack_inbound_stream_frame(
        const ResolvedLatticeRpc& rpc,
        PayloadMode mode,
        std::string_view response_bytes);

/**
 * @brief Comma-separated case-insensitive filter helper (`""`, `"*"`, or `"all"`
 *        match everything). Supports short suffixes such as `CREATED` matching
 *        `EVENT_TYPE_CREATED` or `TRACK` matching `TEMPLATE_TRACK`.
 */
bool matches_csv_filter(std::string_view candidate, std::string_view filter_csv);

std::vector<std::string> split_csv(std::string_view csv);

} // namespace rti::gateway::lattice
