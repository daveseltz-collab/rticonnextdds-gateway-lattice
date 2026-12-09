/**
 * @file LatticeEnvelope.cpp
 * @brief Protocol Buffers v3 wire builders, response unpackers, and metadata
 *        inspectors for Anduril Lattice gRPC APIs.
 */

#include "LatticeEnvelope.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <stdexcept>

namespace rti::gateway::lattice {
namespace {

std::string to_lower_snake(std::string_view input)
{
    std::string out;
    out.reserve(input.size() + 4);
    for (std::size_t i = 0; i < input.size(); ++i) {
        const unsigned char ch = static_cast<unsigned char>(input[i]);
        if (ch == '-' || ch == ' ') {
            out.push_back('_');
        } else if (std::isupper(ch)) {
            if (i > 0 && input[i - 1] != '_' && input[i - 1] != '/' && input[i - 1] != '.' &&
                !std::isupper(static_cast<unsigned char>(input[i - 1]))) {
                out.push_back('_');
            }
            out.push_back(static_cast<char>(std::tolower(ch)));
        } else {
            out.push_back(static_cast<char>(std::tolower(ch)));
        }
    }
    return out;
}

std::string_view trim_ascii(std::string_view sv)
{
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) {
        sv.remove_suffix(1);
    }
    return sv;
}

bool read_varint(std::string_view buffer, std::size_t& offset, std::uint64_t& value)
{
    value = 0;
    unsigned int shift = 0;
    while (offset < buffer.size() && shift < 64U) {
        const auto byte = static_cast<std::uint8_t>(buffer[offset++]);
        value |= static_cast<std::uint64_t>(byte & 0x7fU) << shift;
        if ((byte & 0x80U) == 0U) {
            return true;
        }
        shift += 7U;
    }
    return false;
}

struct WireField {
    std::uint32_t field_number = 0;
    std::uint32_t wire_type = 0;
    std::uint64_t varint_value = 0;
    std::string_view bytes_value;
};

template <typename Callback>
bool for_each_wire_field(std::string_view buffer, Callback&& callback)
{
    std::size_t offset = 0;
    while (offset < buffer.size()) {
        std::uint64_t tag = 0;
        if (!read_varint(buffer, offset, tag) || tag == 0U) {
            return false;
        }
        WireField field;
        field.field_number = static_cast<std::uint32_t>(tag >> 3U);
        field.wire_type = static_cast<std::uint32_t>(tag & 0x07U);

        switch (field.wire_type) {
        case 0U: // Varint
            if (!read_varint(buffer, offset, field.varint_value)) {
                return false;
            }
            break;
        case 1U: // 64-bit
            if (offset + 8U > buffer.size()) {
                return false;
            }
            field.bytes_value = buffer.substr(offset, 8U);
            offset += 8U;
            break;
        case 2U: { // Length-delimited
            std::uint64_t len = 0;
            if (!read_varint(buffer, offset, len) || offset + len > buffer.size()) {
                return false;
            }
            field.bytes_value = buffer.substr(offset, static_cast<std::size_t>(len));
            offset += static_cast<std::size_t>(len);
            break;
        }
        case 5U: // 32-bit
            if (offset + 4U > buffer.size()) {
                return false;
            }
            field.bytes_value = buffer.substr(offset, 4U);
            offset += 4U;
            break;
        default:
            return false;
        }

        callback(field);
    }
    return true;
}

std::string entity_event_type_to_string(std::uint64_t enum_val)
{
    switch (enum_val) {
    case 1U: return "EVENT_TYPE_CREATED";
    case 2U: return "EVENT_TYPE_UPDATE";
    case 3U: return "EVENT_TYPE_DELETED";
    case 4U: return "EVENT_TYPE_PREEXISTING";
    case 5U: return "EVENT_TYPE_POST_EXPIRY_OVERRIDE";
    default: return "EVENT_TYPE_INVALID";
    }
}

std::string task_event_type_to_string(std::uint64_t enum_val)
{
    switch (enum_val) {
    case 1U: return "EVENT_TYPE_CREATED";
    case 2U: return "EVENT_TYPE_UPDATE";
    case 3U: return "EVENT_TYPE_PREEXISTING";
    default: return "EVENT_TYPE_INVALID";
    }
}

std::string template_enum_to_string(std::uint64_t enum_val)
{
    switch (enum_val) {
    case 1U: return "TEMPLATE_TRACK";
    case 2U: return "TEMPLATE_SENSOR_POINT_OF_INTEREST";
    case 3U: return "TEMPLATE_ASSET";
    case 4U: return "TEMPLATE_GEO";
    case 5U: return "TEMPLATE_SIGNAL_OF_INTEREST";
    default: return "TEMPLATE_INVALID";
    }
}

RpcKind parse_explicit_rpc_kind(std::string_view text, RpcKind fallback)
{
    if (text.empty()) {
        return fallback;
    }
    const auto normalized = to_lower_snake(trim_ascii(text));
    if (normalized == "unary") {
        return RpcKind::Unary;
    }
    if (normalized == "client_stream" || normalized == "client_streaming") {
        return RpcKind::ClientStream;
    }
    if (normalized == "server_stream" || normalized == "server_streaming") {
        return RpcKind::ServerStream;
    }
    throw std::invalid_argument(
            "Invalid rpc_kind '" + std::string(text) +
            "' (expected 'unary', 'client_stream', or 'server_stream')");
}

} // namespace

void append_varint(std::string& buffer, std::uint64_t value)
{
    while (value >= 0x80U) {
        buffer.push_back(static_cast<char>((value & 0x7fU) | 0x80U));
        value >>= 7U;
    }
    buffer.push_back(static_cast<char>(value & 0x7fU));
}

void append_length_delimited(
        std::string& buffer,
        std::uint32_t field_number,
        std::string_view data)
{
    append_varint(buffer, (static_cast<std::uint64_t>(field_number) << 3U) | 2U);
    append_varint(buffer, data.size());
    buffer.append(data.data(), data.size());
}

void append_uint32_field(
        std::string& buffer,
        std::uint32_t field_number,
        std::uint32_t value)
{
    if (value == 0U) {
        return;
    }
    append_varint(buffer, static_cast<std::uint64_t>(field_number) << 3U);
    append_varint(buffer, value);
}

void append_bool_field(
        std::string& buffer,
        std::uint32_t field_number,
        bool value)
{
    if (!value) {
        return;
    }
    append_varint(buffer, static_cast<std::uint64_t>(field_number) << 3U);
    buffer.push_back('\x01');
}

void append_double_field(
        std::string& buffer,
        std::uint32_t field_number,
        double value)
{
    append_varint(buffer, (static_cast<std::uint64_t>(field_number) << 3U) | 1U);
    std::uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    for (unsigned int i = 0; i < 8U; ++i) {
        buffer.push_back(static_cast<char>((bits >> (i * 8U)) & 0xffU));
    }
}

PayloadMode parse_payload_mode(std::string_view text)
{
    const auto normalized = to_lower_snake(trim_ascii(text));
    if (normalized.empty() || normalized == "inner" || normalized == "entity" ||
        normalized == "task" || normalized == "domain") {
        return PayloadMode::Inner;
    }
    if (normalized == "event") {
        return PayloadMode::Event;
    }
    if (normalized == "raw" || normalized == "request" || normalized == "response") {
        return PayloadMode::Raw;
    }
    throw std::invalid_argument(
            "Invalid payload_mode '" + std::string(text) +
            "' (expected 'inner', 'event', or 'raw')");
}

ResolvedLatticeRpc resolve_lattice_rpc(
        std::string_view name_or_path,
        bool is_input_stream,
        std::string_view explicit_rpc_kind)
{
    const auto trimmed = trim_ascii(name_or_path);
    if (trimmed.empty()) {
        if (is_input_stream) {
            return {
                "/anduril.entitymanager.v1.EntityManagerAPI/StreamEntityComponents",
                RpcKind::ServerStream,
                "stream_entities",
                0U
            };
        }
        return {
            "/anduril.entitymanager.v1.EntityManagerAPI/PublishEntity",
            RpcKind::Unary,
            "publish_entity",
            1U
        };
    }

    const auto key = to_lower_snake(trimmed);

    // --- EntityManagerAPI ---
    if (key == "stream_entities" || key == "stream_entity_components" ||
        trimmed == "/anduril.entitymanager.v1.EntityManagerAPI/StreamEntityComponents") {
        return {
            "/anduril.entitymanager.v1.EntityManagerAPI/StreamEntityComponents",
            RpcKind::ServerStream,
            "stream_entities",
            0U
        };
    }
    if (key == "publish_entity" ||
        trimmed == "/anduril.entitymanager.v1.EntityManagerAPI/PublishEntity") {
        return {
            "/anduril.entitymanager.v1.EntityManagerAPI/PublishEntity",
            RpcKind::Unary,
            "publish_entity",
            1U
        };
    }
    if (key == "publish_entities" ||
        trimmed == "/anduril.entitymanager.v1.EntityManagerAPI/PublishEntities") {
        return {
            "/anduril.entitymanager.v1.EntityManagerAPI/PublishEntities",
            RpcKind::ClientStream,
            "publish_entities",
            1U
        };
    }
    if (key == "override_entity" ||
        trimmed == "/anduril.entitymanager.v1.EntityManagerAPI/OverrideEntity") {
        return {
            "/anduril.entitymanager.v1.EntityManagerAPI/OverrideEntity",
            RpcKind::Unary,
            "override_entity",
            0U
        };
    }
    if (key == "remove_entity_override" ||
        trimmed == "/anduril.entitymanager.v1.EntityManagerAPI/RemoveEntityOverride") {
        return {
            "/anduril.entitymanager.v1.EntityManagerAPI/RemoveEntityOverride",
            RpcKind::Unary,
            "remove_entity_override",
            0U
        };
    }

    // --- TaskManagerAPI ---
    if (key == "listen_as_agent" || key == "agent_stream" ||
        trimmed == "/anduril.taskmanager.v1.TaskManagerAPI/ListenAsAgent") {
        return {
            "/anduril.taskmanager.v1.TaskManagerAPI/ListenAsAgent",
            RpcKind::ServerStream,
            "listen_as_agent",
            0U
        };
    }
    if (key == "stream_tasks" ||
        trimmed == "/anduril.taskmanager.v1.TaskManagerAPI/StreamTasks") {
        return {
            "/anduril.taskmanager.v1.TaskManagerAPI/StreamTasks",
            RpcKind::ServerStream,
            "stream_tasks",
            0U
        };
    }
    if (key == "listen_manual_control" || key == "listen_for_manual_control_frames" ||
        trimmed == "/anduril.taskmanager.v1.TaskManagerAPI/ListenForManualControlFrames") {
        return {
            "/anduril.taskmanager.v1.TaskManagerAPI/ListenForManualControlFrames",
            RpcKind::ServerStream,
            "listen_manual_control",
            0U
        };
    }
    if (key == "create_task" ||
        trimmed == "/anduril.taskmanager.v1.TaskManagerAPI/CreateTask") {
        return {
            "/anduril.taskmanager.v1.TaskManagerAPI/CreateTask",
            RpcKind::Unary,
            "create_task",
            0U
        };
    }
    if (key == "update_status" || key == "update_task_status" ||
        trimmed == "/anduril.taskmanager.v1.TaskManagerAPI/UpdateStatus") {
        return {
            "/anduril.taskmanager.v1.TaskManagerAPI/UpdateStatus",
            RpcKind::Unary,
            "update_status",
            1U
        };
    }
    if (key == "cancel_task" ||
        trimmed == "/anduril.taskmanager.v1.TaskManagerAPI/CancelTask") {
        return {
            "/anduril.taskmanager.v1.TaskManagerAPI/CancelTask",
            RpcKind::Unary,
            "cancel_task",
            0U
        };
    }
    if (key == "send_manual_control_frame" ||
        trimmed == "/anduril.taskmanager.v1.TaskManagerAPI/SendManualControlFrame") {
        return {
            "/anduril.taskmanager.v1.TaskManagerAPI/SendManualControlFrame",
            RpcKind::Unary,
            "send_manual_control_frame",
            0U
        };
    }

    // --- VideoManagerAPI ---
    if (key == "create_ingress_stream" ||
        trimmed == "/anduril.videomanager.v1.VideoManagerAPI/CreateIngressStream") {
        return {
            "/anduril.videomanager.v1.VideoManagerAPI/CreateIngressStream",
            RpcKind::Unary,
            "create_ingress_stream",
            0U
        };
    }
    if (key == "delete_ingress_stream" ||
        trimmed == "/anduril.videomanager.v1.VideoManagerAPI/DeleteIngressStream") {
        return {
            "/anduril.videomanager.v1.VideoManagerAPI/DeleteIngressStream",
            RpcKind::Unary,
            "delete_ingress_stream",
            0U
        };
    }
    if (key == "create_egress_stream" ||
        trimmed == "/anduril.videomanager.v1.VideoManagerAPI/CreateEgressStream") {
        return {
            "/anduril.videomanager.v1.VideoManagerAPI/CreateEgressStream",
            RpcKind::Unary,
            "create_egress_stream",
            0U
        };
    }
    if (key == "delete_egress_stream" ||
        trimmed == "/anduril.videomanager.v1.VideoManagerAPI/DeleteEgressStream") {
        return {
            "/anduril.videomanager.v1.VideoManagerAPI/DeleteEgressStream",
            RpcKind::Unary,
            "delete_egress_stream",
            0U
        };
    }

    // Arbitrary gRPC path `/pkg.Service/Method`
    if (trimmed.front() == '/' && trimmed.find('/', 1) != std::string_view::npos) {
        const RpcKind default_kind = is_input_stream ? RpcKind::ServerStream : RpcKind::Unary;
        return {
            std::string(trimmed),
            parse_explicit_rpc_kind(explicit_rpc_kind, default_kind),
            std::string(trimmed),
            0U
        };
    }

    throw std::invalid_argument(
            "Unknown Lattice RPC or stream_name '" + std::string(trimmed) +
            "'. Expected a built-in name (e.g. stream_entities, publish_entity, "
            "publish_entities, listen_as_agent, stream_tasks, create_task, update_status, "
            "cancel_task) or a full '/package.Service/Method' gRPC path.");
}

std::string build_stream_entity_components_request(const StreamEntitiesOptions& options)
{
    std::string request;
    for (const auto& comp : options.components_to_include) {
        if (!comp.empty()) {
            append_length_delimited(request, 1U, comp);
        }
    }
    if (options.components_to_include.empty() && options.include_all_components) {
        append_bool_field(request, 2U, true);
    }
    if (options.update_per_entity_limit_ms > 0U) {
        std::string rate_limit;
        append_uint32_field(rate_limit, 1U, options.update_per_entity_limit_ms);
        append_length_delimited(request, 4U, rate_limit);
    }
    append_uint32_field(request, 5U, options.heartbeat_period_millis);
    append_bool_field(request, 6U, options.preexisting_only);
    append_bool_field(request, 7U, options.include_post_expiry);
    return request;
}

std::string build_listen_as_agent_request(const ListenAsAgentOptions& options)
{
    std::string request;
    if (!options.entity_ids.empty()) {
        std::string selector;
        for (const auto& id : options.entity_ids) {
            if (!id.empty()) {
                append_length_delimited(selector, 1U, id);
            }
        }
        append_length_delimited(request, 1U, selector);
    }
    append_uint32_field(request, 3U, options.heartbeat_interval_ms);
    return request;
}

std::string build_stream_tasks_request(const StreamTasksOptions& options)
{
    std::string request;
    if (options.update_per_task_limit_ms > 0U) {
        std::string rate_limit;
        append_uint32_field(rate_limit, 1U, options.update_per_task_limit_ms);
        append_length_delimited(request, 1U, rate_limit);
    }
    append_uint32_field(request, 3U, options.heartbeat_interval_ms);
    append_bool_field(request, 4U, options.exclude_preexisting_tasks);
    if (!options.parent_task_id.empty()) {
        append_length_delimited(request, 8U, options.parent_task_id);
    } else if (!options.task_type_urls.empty()) {
        std::string urls_msg;
        for (const auto& url : options.task_type_urls) {
            if (!url.empty()) {
                append_length_delimited(urls_msg, 1U, url);
            }
        }
        append_length_delimited(request, 5U, urls_msg);
    } else if (!options.task_type_prefix.empty()) {
        append_length_delimited(request, 6U, options.task_type_prefix);
    }
    return request;
}

std::string build_listen_manual_control_request(std::string_view task_id)
{
    std::string request;
    if (!task_id.empty()) {
        append_length_delimited(request, 1U, task_id);
    }
    return request;
}

std::string prepare_outbound_request_bytes(
        const ResolvedLatticeRpc& rpc,
        PayloadMode mode,
        std::string_view raw_payload)
{
    if (mode == PayloadMode::Inner && rpc.request_wrap_tag != 0U) {
        std::string wrapped;
        wrapped.reserve(raw_payload.size() + 8U);
        append_length_delimited(wrapped, rpc.request_wrap_tag, raw_payload);
        return wrapped;
    }
    return std::string(raw_payload);
}

LatticeEnvelopeInfo inspect_entity_bytes(std::string_view entity_bytes)
{
    LatticeEnvelopeInfo info;
    info.message_type = "anduril.entitymanager.v1.Entity";
    for_each_wire_field(entity_bytes, [&](const WireField& field) {
        if (field.field_number == 1U && field.wire_type == 2U) {
            info.entity_id.assign(field.bytes_value.data(), field.bytes_value.size());
        } else if (field.field_number == 11U && field.wire_type == 2U) {
            for_each_wire_field(field.bytes_value, [&](const WireField& ont_field) {
                if (ont_field.field_number == 2U && ont_field.wire_type == 0U) {
                    info.template_name = template_enum_to_string(ont_field.varint_value);
                } else if (ont_field.field_number == 3U && ont_field.wire_type == 2U) {
                    info.platform_type.assign(
                            ont_field.bytes_value.data(),
                            ont_field.bytes_value.size());
                }
            });
        }
    });
    return info;
}

LatticeEnvelopeInfo inspect_task_bytes(std::string_view task_bytes)
{
    LatticeEnvelopeInfo info;
    info.message_type = "anduril.taskmanager.v1.Task";
    for_each_wire_field(task_bytes, [&](const WireField& field) {
        if (field.field_number == 1U && field.wire_type == 2U) {
            // TaskVersion { string task_id = 1; ... }
            for_each_wire_field(field.bytes_value, [&](const WireField& ver_field) {
                if (ver_field.field_number == 1U && ver_field.wire_type == 2U) {
                    info.task_id.assign(ver_field.bytes_value.data(), ver_field.bytes_value.size());
                }
            });
        } else if (field.field_number == 3U && field.wire_type == 2U) {
            // google.protobuf.Any { string type_url = 1; bytes value = 2; }
            for_each_wire_field(field.bytes_value, [&](const WireField& any_field) {
                if (any_field.field_number == 1U && any_field.wire_type == 2U) {
                    info.task_type_url.assign(
                            any_field.bytes_value.data(),
                            any_field.bytes_value.size());
                }
            });
        } else if (field.field_number == 8U && field.wire_type == 2U) {
            // Relations { Principal assignee = 1; ... } -> Principal { System system = 1; } -> System { string entity_id = 2; }
            for_each_wire_field(field.bytes_value, [&](const WireField& rel_field) {
                if (rel_field.field_number == 1U && rel_field.wire_type == 2U) {
                    for_each_wire_field(rel_field.bytes_value, [&](const WireField& prin_field) {
                        if (prin_field.field_number == 1U && prin_field.wire_type == 2U) {
                            for_each_wire_field(
                                    prin_field.bytes_value,
                                    [&](const WireField& sys_field) {
                                        if (sys_field.field_number == 2U &&
                                            sys_field.wire_type == 2U) {
                                            info.entity_id.assign(
                                                    sys_field.bytes_value.data(),
                                                    sys_field.bytes_value.size());
                                        }
                                    });
                        }
                    });
                }
            });
        }
    });
    return info;
}

LatticeEnvelopeInfo unpack_inbound_stream_frame(
        const ResolvedLatticeRpc& rpc,
        PayloadMode mode,
        std::string_view response_bytes)
{
    LatticeEnvelopeInfo result;

    if (rpc.canonical_name == "stream_entities") {
        std::string_view entity_event_bytes;
        bool has_heartbeat = false;
        for_each_wire_field(response_bytes, [&](const WireField& field) {
            if (field.field_number == 1U && field.wire_type == 2U) {
                entity_event_bytes = field.bytes_value;
            } else if (field.field_number == 2U && field.wire_type == 2U) {
                has_heartbeat = true;
            }
        });

        if (entity_event_bytes.empty() && has_heartbeat) {
            result.is_heartbeat = true;
            result.event_type = "HEARTBEAT";
            result.message_type = "anduril.entitymanager.v1.Heartbeat";
            result.payload_bytes.assign(response_bytes.data(), response_bytes.size());
            return result;
        }

        std::uint64_t event_enum = 0U;
        std::string_view entity_bytes;
        for_each_wire_field(entity_event_bytes, [&](const WireField& ev_field) {
            if (ev_field.field_number == 1U && ev_field.wire_type == 0U) {
                event_enum = ev_field.varint_value;
            } else if (ev_field.field_number == 3U && ev_field.wire_type == 2U) {
                entity_bytes = ev_field.bytes_value;
            }
        });

        result = inspect_entity_bytes(entity_bytes);
        result.event_type = entity_event_type_to_string(event_enum);
        if (mode == PayloadMode::Inner) {
            result.message_type = "anduril.entitymanager.v1.Entity";
            result.payload_bytes.assign(entity_bytes.data(), entity_bytes.size());
        } else if (mode == PayloadMode::Event) {
            result.message_type = "anduril.entitymanager.v1.EntityEvent";
            result.payload_bytes.assign(entity_event_bytes.data(), entity_event_bytes.size());
        } else {
            result.message_type = "anduril.entitymanager.v1.StreamEntityComponentsResponse";
            result.payload_bytes.assign(response_bytes.data(), response_bytes.size());
        }
        return result;
    }

    if (rpc.canonical_name == "listen_as_agent") {
        std::string_view execute_bytes;
        std::string_view cancel_bytes;
        std::string_view complete_bytes;
        bool has_heartbeat = false;

        for_each_wire_field(response_bytes, [&](const WireField& field) {
            if (field.field_number == 1U && field.wire_type == 2U) {
                execute_bytes = field.bytes_value;
            } else if (field.field_number == 2U && field.wire_type == 2U) {
                cancel_bytes = field.bytes_value;
            } else if (field.field_number == 3U && field.wire_type == 2U) {
                complete_bytes = field.bytes_value;
            } else if (field.field_number == 6U && field.wire_type == 2U) {
                has_heartbeat = true;
            }
        });

        if (!execute_bytes.empty()) {
            std::string_view task_bytes;
            for_each_wire_field(execute_bytes, [&](const WireField& ex_field) {
                if (ex_field.field_number == 1U && ex_field.wire_type == 2U) {
                    task_bytes = ex_field.bytes_value;
                }
            });
            result = inspect_task_bytes(task_bytes);
            result.event_type = "EXECUTE_REQUEST";
            if (mode == PayloadMode::Inner) {
                result.message_type = "anduril.taskmanager.v1.Task";
                result.payload_bytes.assign(task_bytes.data(), task_bytes.size());
            } else if (mode == PayloadMode::Event) {
                result.message_type = "anduril.taskmanager.v1.ExecuteRequest";
                result.payload_bytes.assign(execute_bytes.data(), execute_bytes.size());
            } else {
                result.message_type = "anduril.taskmanager.v1.ListenAsAgentResponse";
                result.payload_bytes.assign(response_bytes.data(), response_bytes.size());
            }
            return result;
        }

        if (!cancel_bytes.empty()) {
            for_each_wire_field(cancel_bytes, [&](const WireField& c_field) {
                if (c_field.field_number == 1U && c_field.wire_type == 2U) {
                    result.task_id.assign(c_field.bytes_value.data(), c_field.bytes_value.size());
                }
            });
            result.event_type = "CANCEL_REQUEST";
            if (mode == PayloadMode::Raw) {
                result.message_type = "anduril.taskmanager.v1.ListenAsAgentResponse";
                result.payload_bytes.assign(response_bytes.data(), response_bytes.size());
            } else {
                result.message_type = "anduril.taskmanager.v1.CancelRequest";
                result.payload_bytes.assign(cancel_bytes.data(), cancel_bytes.size());
            }
            return result;
        }

        if (!complete_bytes.empty()) {
            for_each_wire_field(complete_bytes, [&](const WireField& c_field) {
                if (c_field.field_number == 1U && c_field.wire_type == 2U) {
                    result.task_id.assign(c_field.bytes_value.data(), c_field.bytes_value.size());
                }
            });
            result.event_type = "COMPLETE_REQUEST";
            if (mode == PayloadMode::Raw) {
                result.message_type = "anduril.taskmanager.v1.ListenAsAgentResponse";
                result.payload_bytes.assign(response_bytes.data(), response_bytes.size());
            } else {
                result.message_type = "anduril.taskmanager.v1.CompleteRequest";
                result.payload_bytes.assign(complete_bytes.data(), complete_bytes.size());
            }
            return result;
        }

        if (has_heartbeat) {
            result.is_heartbeat = true;
            result.event_type = "HEARTBEAT";
            result.message_type = "anduril.taskmanager.v1.Heartbeat";
            result.payload_bytes.assign(response_bytes.data(), response_bytes.size());
            return result;
        }
    }

    if (rpc.canonical_name == "stream_tasks") {
        std::string_view task_event_bytes;
        bool has_heartbeat = false;
        for_each_wire_field(response_bytes, [&](const WireField& field) {
            if (field.field_number == 1U && field.wire_type == 2U) {
                task_event_bytes = field.bytes_value;
            } else if (field.field_number == 2U && field.wire_type == 2U) {
                has_heartbeat = true;
            }
        });

        if (task_event_bytes.empty() && has_heartbeat) {
            result.is_heartbeat = true;
            result.event_type = "HEARTBEAT";
            result.message_type = "anduril.taskmanager.v1.Heartbeat";
            result.payload_bytes.assign(response_bytes.data(), response_bytes.size());
            return result;
        }

        std::uint64_t event_enum = 0U;
        std::string_view task_bytes;
        for_each_wire_field(task_event_bytes, [&](const WireField& ev_field) {
            if (ev_field.field_number == 1U && ev_field.wire_type == 0U) {
                event_enum = ev_field.varint_value;
            } else if (ev_field.field_number == 2U && ev_field.wire_type == 2U) {
                task_bytes = ev_field.bytes_value;
            }
        });

        result = inspect_task_bytes(task_bytes);
        result.event_type = task_event_type_to_string(event_enum);
        if (mode == PayloadMode::Inner) {
            result.message_type = "anduril.taskmanager.v1.Task";
            result.payload_bytes.assign(task_bytes.data(), task_bytes.size());
        } else if (mode == PayloadMode::Event) {
            result.message_type = "anduril.taskmanager.v1.TaskEvent";
            result.payload_bytes.assign(task_event_bytes.data(), task_event_bytes.size());
        } else {
            result.message_type = "anduril.taskmanager.v1.StreamTasksResponse";
            result.payload_bytes.assign(response_bytes.data(), response_bytes.size());
        }
        return result;
    }

    if (rpc.canonical_name == "listen_manual_control") {
        std::string_view frame_bytes;
        for_each_wire_field(response_bytes, [&](const WireField& field) {
            if (field.field_number == 1U && field.wire_type == 2U) {
                frame_bytes = field.bytes_value;
            }
        });
        for_each_wire_field(frame_bytes, [&](const WireField& f_field) {
            if (f_field.field_number == 1U && f_field.wire_type == 2U) {
                result.task_id.assign(f_field.bytes_value.data(), f_field.bytes_value.size());
            }
        });
        result.event_type = "MANUAL_CONTROL_FRAME";
        if (mode == PayloadMode::Raw) {
            result.message_type =
                    "anduril.taskmanager.v1.ListenForManualControlFramesResponse";
            result.payload_bytes.assign(response_bytes.data(), response_bytes.size());
        } else {
            result.message_type = "anduril.taskmanager.v1.ManualControlFrame";
            result.payload_bytes.assign(frame_bytes.data(), frame_bytes.size());
        }
        return result;
    }

    // Generic server-streaming RPC fallback
    result.message_type = rpc.grpc_path;
    result.event_type = "STREAM_MESSAGE";
    result.payload_bytes.assign(response_bytes.data(), response_bytes.size());
    return result;
}

std::vector<std::string> split_csv(std::string_view csv)
{
    std::vector<std::string> items;
    std::size_t start = 0;
    while (start <= csv.size()) {
        const auto comma = csv.find(',', start);
        const auto token = trim_ascii(
                comma == std::string_view::npos ? csv.substr(start)
                                                : csv.substr(start, comma - start));
        if (!token.empty()) {
            items.emplace_back(token);
        }
        if (comma == std::string_view::npos) {
            break;
        }
        start = comma + 1U;
    }
    return items;
}

bool matches_csv_filter(std::string_view candidate, std::string_view filter_csv)
{
    const auto trimmed_filter = trim_ascii(filter_csv);
    if (trimmed_filter.empty() || trimmed_filter == "*" ||
        to_lower_snake(trimmed_filter) == "all") {
        return true;
    }
    const auto norm_cand = to_lower_snake(trim_ascii(candidate));
    for (const auto& entry : split_csv(trimmed_filter)) {
        if (entry == "*") {
            return true;
        }
        const auto norm_entry = to_lower_snake(entry);
        if (norm_cand == norm_entry ||
            norm_cand == ("event_type_" + norm_entry) ||
            norm_cand == ("template_" + norm_entry)) {
            return true;
        }
    }
    return false;
}

} // namespace rti::gateway::lattice
