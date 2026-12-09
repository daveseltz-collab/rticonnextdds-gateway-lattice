/**
 * @file LatticeConnection.cpp
 * @brief gRPC channel management, unary & streaming RPC execution, automatic
 *        retry/reconnection, and DynamicData byte-envelope marshaling for the
 *        RTI Routing Service Anduril Lattice Adapter.
 */

#include "LatticeConnection.hpp"

#include <dds/core/xtypes/AliasType.hpp>
#include <dds/core/xtypes/CollectionTypes.hpp>
#include <dds/core/xtypes/StructType.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace rti::gateway::lattice {
namespace {

using dds::core::xtypes::CollectionType;
using dds::core::xtypes::DynamicData;
using dds::core::xtypes::DynamicType;
using dds::core::xtypes::StructType;
using dds::core::xtypes::TypeKind;
using dds::sub::SampleInfo;

std::string get_property(
        const rti::routing::PropertySet& properties,
        const char* property_name,
        const std::string& default_value = {})
{
    const auto found = properties.find(property_name);
    return found == properties.end() ? default_value : found->second;
}

std::string get_env_string(const char* env_name)
{
#ifdef _WIN32
    char* raw_val = nullptr;
    std::size_t len = 0;
    if (_dupenv_s(&raw_val, &len, env_name) == 0 && raw_val != nullptr) {
        std::string result(raw_val);
        std::free(raw_val);
        return result;
    }
    return {};
#else
    const char* raw_val = std::getenv(env_name);
    return raw_val != nullptr ? std::string(raw_val) : std::string{};
#endif
}

bool parse_bool(const std::string& text, bool default_value)
{
    if (text.empty()) {
        return default_value;
    }
    std::string lower = text;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    if (lower == "true" || lower == "1" || lower == "yes" || lower == "on") {
        return true;
    }
    if (lower == "false" || lower == "0" || lower == "no" || lower == "off") {
        return false;
    }
    return default_value;
}

std::string read_text_file(const std::string& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("Cannot open certificate/key file: " + path);
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
}

std::string decode_hex_bytes(std::string_view hex)
{
    auto hex_nibble = [](char ch) -> int {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return 10 + (ch - 'a');
        if (ch >= 'A' && ch <= 'F') return 10 + (ch - 'A');
        return -1;
    };
    std::string cleaned;
    cleaned.reserve(hex.size());
    for (char ch : hex) {
        if (!std::isspace(static_cast<unsigned char>(ch))) {
            cleaned.push_back(ch);
        }
    }
    if (cleaned.size() % 2U != 0U) {
        throw std::invalid_argument("request_hex must have an even number of hex digits");
    }
    std::string bytes;
    bytes.reserve(cleaned.size() / 2U);
    for (std::size_t i = 0; i < cleaned.size(); i += 2U) {
        const int hi = hex_nibble(cleaned[i]);
        const int lo = hex_nibble(cleaned[i + 1U]);
        if (hi < 0 || lo < 0) {
            throw std::invalid_argument("Invalid hex character in request_hex");
        }
        bytes.push_back(static_cast<char>((hi << 4) | lo));
    }
    return bytes;
}

std::string strip_scheme_and_normalize_endpoint(std::string endpoint, bool use_tls)
{
    const auto scheme_pos = endpoint.find("://");
    if (scheme_pos != std::string::npos) {
        endpoint.erase(0, scheme_pos + 3U);
    }
    while (!endpoint.empty() && endpoint.back() == '/') {
        endpoint.pop_back();
    }
    if (endpoint.empty()) {
        return endpoint;
    }
    // Append :443 when TLS is enabled and no explicit port was supplied (IPv4/hostname)
    const auto last_colon = endpoint.rfind(':');
    const auto close_bracket = endpoint.rfind(']');
    const bool has_port = last_colon != std::string::npos &&
            (close_bracket == std::string::npos || last_colon > close_bracket);
    if (!has_port && use_tls && endpoint.rfind("unix:", 0) != 0) {
        endpoint += ":443";
    }
    return endpoint;
}

grpc::ByteBuffer string_to_byte_buffer(std::string_view payload)
{
    grpc::Slice slice(payload.data(), payload.size());
    return grpc::ByteBuffer(&slice, 1);
}

std::string byte_buffer_to_string(const grpc::ByteBuffer& buffer)
{
    std::vector<grpc::Slice> slices;
    buffer.Dump(&slices);
    std::string out;
    out.reserve(buffer.Length());
    for (const auto& slice : slices) {
        out.append(reinterpret_cast<const char*>(slice.begin()), slice.size());
    }
    return out;
}

void drain_and_shutdown_cq(grpc::CompletionQueue& cq)
{
    cq.Shutdown();
    void* ignored_tag = nullptr;
    bool ignored_ok = false;
    while (cq.Next(&ignored_tag, &ignored_ok)) {
    }
}

bool wait_for_tag(grpc::CompletionQueue& cq, void* expected_tag)
{
    void* got_tag = nullptr;
    bool ok = false;
    while (cq.Next(&got_tag, &ok)) {
        if (got_tag == expected_tag) {
            return ok;
        }
    }
    return false;
}

std::vector<std::string> split_member_path(const std::string& member_path)
{
    std::vector<std::string> segments;
    std::stringstream path_stream(member_path);
    std::string segment;
    while (std::getline(path_stream, segment, '.')) {
        if (!segment.empty()) {
            segments.push_back(segment);
        }
    }
    if (segments.empty()) {
        throw std::invalid_argument("buffer_member cannot be empty");
    }
    return segments;
}

const DynamicType& resolve_leaf_type(
        const DynamicType& root_type,
        const std::vector<std::string>& segments)
{
    const DynamicType* current_type = &rti::core::xtypes::resolve_alias(root_type);
    for (const auto& segment : segments) {
        if (current_type->kind() != TypeKind::STRUCTURE_TYPE) {
            throw std::invalid_argument("Path segment is not a struct: " + segment);
        }
        current_type = &rti::core::xtypes::resolve_alias(
                static_cast<const StructType&>(*current_type).member(segment).type());
    }
    return *current_type;
}

void write_buffer_member(
        DynamicData& envelope_sample,
        const std::string& member_path,
        std::string_view raw_payload)
{
    const auto segments = split_member_path(member_path);
    const auto& leaf_type = resolve_leaf_type(envelope_sample.type(), segments);

    auto assign_leaf = [&](DynamicData& target_sample, const std::string& leaf_name) {
        if (leaf_type.kind() == TypeKind::STRING_TYPE) {
            target_sample.value<std::string>(leaf_name, std::string(raw_payload));
            return;
        }
        const auto& element_type = rti::core::xtypes::resolve_alias(
                static_cast<const CollectionType&>(leaf_type).content_type());
        if (element_type.kind() == TypeKind::OCTET_TYPE ||
            element_type.kind() == TypeKind::UINT_8_TYPE) {
            std::vector<std::uint8_t> bytes(raw_payload.begin(), raw_payload.end());
            target_sample.set_values<std::uint8_t>(leaf_name, bytes);
        } else {
            std::vector<char> chars(raw_payload.begin(), raw_payload.end());
            target_sample.set_values<char>(leaf_name, chars);
        }
    };

    if (segments.size() == 1U) {
        assign_leaf(envelope_sample, segments[0]);
        return;
    }
    auto root_loan = envelope_sample.loan_value(segments[0]);
    std::vector<rti::core::xtypes::LoanedDynamicData> nested_loans;
    nested_loans.reserve(segments.size() - 2U);
    rti::core::xtypes::LoanedDynamicData* active_loan = &root_loan;
    for (std::size_t index = 1U; index + 1U < segments.size(); ++index) {
        nested_loans.push_back(active_loan->get().loan_value(segments[index]));
        active_loan = &nested_loans.back();
    }
    assign_leaf(active_loan->get(), segments.back());
}

std::string read_buffer_member(const DynamicData& envelope_sample, const std::string& member_path)
{
    const auto segments = split_member_path(member_path);
    const auto& leaf_type = resolve_leaf_type(envelope_sample.type(), segments);

    auto extract_leaf = [&](const DynamicData& target_sample, const std::string& leaf_name) -> std::string {
        if (leaf_type.kind() == TypeKind::STRING_TYPE) {
            return target_sample.value<std::string>(leaf_name);
        }
        const auto& element_type = rti::core::xtypes::resolve_alias(
                static_cast<const CollectionType&>(leaf_type).content_type());
        if (element_type.kind() == TypeKind::OCTET_TYPE ||
            element_type.kind() == TypeKind::UINT_8_TYPE) {
            const auto bytes = target_sample.get_values<std::uint8_t>(leaf_name);
            return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        }
        const auto chars = target_sample.get_values<char>(leaf_name);
        return std::string(chars.data(), chars.size());
    };

    if (segments.size() == 1U) {
        return extract_leaf(envelope_sample, segments[0]);
    }
    DynamicData current_sample = envelope_sample.value<DynamicData>(segments[0]);
    for (std::size_t index = 1U; index + 1U < segments.size(); ++index) {
        current_sample = current_sample.value<DynamicData>(segments[index]);
    }
    return extract_leaf(current_sample, segments.back());
}

void set_string_if_present(DynamicData& sample, const char* member_name, const std::string& value)
{
    if (!value.empty() && sample.member_exists_in_type(member_name)) {
        const auto& struct_type = static_cast<const StructType&>(
                rti::core::xtypes::resolve_alias(sample.type()));
        const auto& member_type = rti::core::xtypes::resolve_alias(
                struct_type.member(member_name).type());
        if (member_type.kind() == TypeKind::STRING_TYPE) {
            sample.value<std::string>(member_name, value);
        }
    }
}

std::string build_reader_request_bytes(
        const ResolvedLatticeRpc& rpc,
        const rti::routing::PropertySet& properties)
{
    const std::string explicit_hex = get_property(properties, "request_hex");
    if (!explicit_hex.empty()) {
        return decode_hex_bytes(explicit_hex);
    }

    if (rpc.canonical_name == "stream_entities") {
        StreamEntitiesOptions opts;
        opts.components_to_include = split_csv(get_property(properties, "components_to_include"));
        opts.include_all_components = parse_bool(
                get_property(properties, "include_all_components"),
                opts.components_to_include.empty());
        opts.update_per_entity_limit_ms = static_cast<std::uint32_t>(
                std::stoul(get_property(properties, "update_per_entity_limit_ms", "0")));
        opts.heartbeat_period_millis = static_cast<std::uint32_t>(
                std::stoul(get_property(properties, "heartbeat_period_millis", "30000")));
        opts.preexisting_only = parse_bool(get_property(properties, "preexisting_only"), false);
        opts.include_post_expiry = parse_bool(get_property(properties, "include_post_expiry"), false);
        return build_stream_entity_components_request(opts);
    }

    if (rpc.canonical_name == "listen_as_agent") {
        ListenAsAgentOptions opts;
        opts.entity_ids = split_csv(get_property(
                properties,
                "agent_entity_ids",
                get_property(properties, "entity_ids")));
        opts.heartbeat_interval_ms = static_cast<std::uint32_t>(
                std::stoul(get_property(properties, "heartbeat_interval_ms", "30000")));
        return build_listen_as_agent_request(opts);
    }

    if (rpc.canonical_name == "stream_tasks") {
        StreamTasksOptions opts;
        opts.update_per_task_limit_ms = static_cast<std::uint32_t>(
                std::stoul(get_property(properties, "update_per_task_limit_ms", "0")));
        opts.heartbeat_interval_ms = static_cast<std::uint32_t>(
                std::stoul(get_property(properties, "heartbeat_interval_ms", "30000")));
        opts.exclude_preexisting_tasks = parse_bool(
                get_property(properties, "exclude_preexisting_tasks"),
                false);
        opts.task_type_urls = split_csv(get_property(properties, "task_type_urls"));
        opts.task_type_prefix = get_property(properties, "task_type_prefix");
        opts.parent_task_id = get_property(properties, "parent_task_id");
        return build_stream_tasks_request(opts);
    }

    if (rpc.canonical_name == "listen_manual_control") {
        return build_listen_manual_control_request(get_property(properties, "task_id"));
    }

    return {};
}

} // namespace

// ============================================================================
// LatticeStreamReader
// ============================================================================

LatticeStreamReader::LatticeStreamReader(
        LatticeConnection& connection,
        const rti::routing::StreamInfo& stream_info,
        const rti::routing::PropertySet& properties,
        rti::routing::adapter::StreamReaderListener* listener,
        std::size_t max_queue_size)
    : connection_(connection),
      stream_type_(stream_info.type_info().dynamic_type()),
      listener_(listener),
      rpc_(resolve_lattice_rpc(
              get_property(properties, "rpc", stream_info.stream_name()),
              true,
              get_property(properties, "rpc_kind"))),
      payload_mode_(parse_payload_mode(get_property(properties, "payload_mode", "inner"))),
      request_bytes_(build_reader_request_bytes(rpc_, properties)),
      buffer_member_path_(get_property(properties, "buffer_member", "payload.data")),
      emit_heartbeats_(parse_bool(get_property(properties, "emit_heartbeats"), false)),
      dispose_on_delete_(parse_bool(get_property(properties, "dispose_on_delete"), false)),
      event_type_filter_(get_property(properties, "event_type", "*")),
      entity_id_filter_(get_property(properties, "entity_id", "*")),
      task_id_filter_(get_property(properties, "task_id", "*")),
      template_filter_(get_property(properties, "template", "*")),
      platform_type_filter_(get_property(properties, "platform_type", "*")),
      max_queue_size_(max_queue_size)
{
    if (rpc_.kind != RpcKind::ServerStream) {
        throw std::invalid_argument(
                "Input stream '" + stream_info.stream_name() +
                "' requires a server-streaming Lattice RPC, got: " + rpc_.grpc_path);
    }
    resolve_leaf_type(stream_type_, split_member_path(buffer_member_path_));
    reader_thread_ = std::thread(&LatticeStreamReader::stream_worker_loop, this);
    if (listener_ != nullptr) {
        notifier_thread_ = std::thread([this] {
            std::unique_lock<std::mutex> lock(queue_mutex_);
            while (!stopping_.load()) {
                queue_cv_.wait(lock, [this] {
                    return stopping_.load() || !frame_queue_.empty();
                });
                if (stopping_.load()) {
                    break;
                }
                queue_cv_.wait_for(lock, std::chrono::milliseconds(100), [this] {
                    return stopping_.load();
                });
                if (!stopping_.load() && !frame_queue_.empty()) {
                    lock.unlock();
                    listener_->on_data_available(this);
                    lock.lock();
                }
            }
        });
    }
}

LatticeStreamReader::~LatticeStreamReader()
{
    stop();
}

void LatticeStreamReader::stop()
{
    stopping_.store(true);
    {
        std::lock_guard<std::mutex> lock(context_mutex_);
        if (active_context_ != nullptr) {
            active_context_->TryCancel();
        }
    }
    backoff_cv_.notify_all();
    queue_cv_.notify_all();
    if (reader_thread_.joinable()) {
        reader_thread_.join();
    }
    if (notifier_thread_.joinable()) {
        notifier_thread_.join();
    }
}

void LatticeStreamReader::stream_worker_loop()
{
    std::uint32_t current_backoff_ms = connection_.initial_backoff_ms();

    while (!stopping_.load()) {
        bool received_any_frame = false;
        grpc::Status finish_status = grpc::Status::OK;

        {
            grpc::ClientContext context;
            connection_.configure_client_context(context);
            grpc::CompletionQueue cq;

            {
                std::lock_guard<std::mutex> lock(context_mutex_);
                active_context_ = &context;
                if (stopping_.load()) {
                    context.TryCancel();
                }
            }

            auto stream = connection_.generic_stub().PrepareCall(
                    &context,
                    rpc_.grpc_path,
                    &cq);

            bool call_active = false;
            if (stream != nullptr) {
                stream->StartCall(reinterpret_cast<void*>(1));
                call_active = wait_for_tag(cq, reinterpret_cast<void*>(1));
            }

            if (call_active && !stopping_.load()) {
                const grpc::ByteBuffer req_buf = string_to_byte_buffer(request_bytes_);
                stream->Write(req_buf, reinterpret_cast<void*>(2));
                call_active = wait_for_tag(cq, reinterpret_cast<void*>(2));
            }

            if (call_active && !stopping_.load()) {
                stream->WritesDone(reinterpret_cast<void*>(3));
                call_active = wait_for_tag(cq, reinterpret_cast<void*>(3));
            }

            while (call_active && !stopping_.load()) {
                grpc::ByteBuffer response_buf;
                stream->Read(&response_buf, reinterpret_cast<void*>(4));
                if (!wait_for_tag(cq, reinterpret_cast<void*>(4))) {
                    break;
                }
                received_any_frame = true;
                current_backoff_ms = connection_.initial_backoff_ms();

                const std::string raw_response = byte_buffer_to_string(response_buf);
                auto unpacked = unpack_inbound_stream_frame(rpc_, payload_mode_, raw_response);
                enqueue_if_matching(std::move(unpacked));
            }

            if (stream != nullptr) {
                stream->Finish(&finish_status, reinterpret_cast<void*>(5));
                wait_for_tag(cq, reinterpret_cast<void*>(5));
            }

            {
                std::lock_guard<std::mutex> lock(context_mutex_);
                active_context_ = nullptr;
            }

            drain_and_shutdown_cq(cq);
        }

        if (stopping_.load()) {
            break;
        }

        // If preexisting_only stream completed cleanly with OK, stop reconnecting
        if (finish_status.ok() && received_any_frame &&
            rpc_.canonical_name == "stream_entities") {
            // Normal reconnect after server stream end unless stopping
        }

        std::unique_lock<std::mutex> lock(context_mutex_);
        backoff_cv_.wait_for(
                lock,
                std::chrono::milliseconds(current_backoff_ms),
                [this] { return stopping_.load(); });
        current_backoff_ms = std::min(current_backoff_ms * 2U, connection_.max_backoff_ms());
    }
}

bool LatticeStreamReader::enqueue_if_matching(LatticeEnvelopeInfo&& frame)
{
    if (frame.is_heartbeat && !emit_heartbeats_) {
        return false;
    }
    if (!matches_csv_filter(frame.event_type, event_type_filter_)) {
        return false;
    }
    if (!matches_csv_filter(frame.entity_id, entity_id_filter_)) {
        return false;
    }
    if (!matches_csv_filter(frame.task_id, task_id_filter_)) {
        return false;
    }
    if (!matches_csv_filter(frame.template_name, template_filter_)) {
        return false;
    }
    if (!matches_csv_filter(frame.platform_type, platform_type_filter_)) {
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        if (frame_queue_.size() >= max_queue_size_) {
            frame_queue_.pop_front();
        }
        frame_queue_.push_back(std::move(frame));
    }
    queue_cv_.notify_one();
    if (listener_ != nullptr) {
        listener_->on_data_available(this);
    }
    return true;
}

void LatticeStreamReader::drain_queue(
        std::vector<DynamicData*>& samples,
        std::vector<SampleInfo*>& infos,
        bool remove_queued)
{
    std::vector<LatticeEnvelopeInfo> dequeued;
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        dequeued.assign(frame_queue_.begin(), frame_queue_.end());
        if (remove_queued) {
            frame_queue_.clear();
        }
    }

    samples.reserve(dequeued.size());
    infos.reserve(dequeued.size());
    for (const auto& frame : dequeued) {
        auto sample = std::make_unique<DynamicData>(stream_type_);
        set_string_if_present(*sample, "entity_id", frame.entity_id);
        set_string_if_present(*sample, "task_id", frame.task_id);
        set_string_if_present(*sample, "message_type", frame.message_type);
        set_string_if_present(*sample, "event_type", frame.event_type);
        write_buffer_member(*sample, buffer_member_path_, frame.payload_bytes);

        auto sample_info = std::make_unique<SampleInfo>();
        auto& native_info = sample_info->delegate().native();
        native_info.sample_state = DDS_NOT_READ_SAMPLE_STATE;
        native_info.view_state = DDS_NEW_VIEW_STATE;
        if (dispose_on_delete_ && frame.event_type == "EVENT_TYPE_DELETED") {
            native_info.valid_data = DDS_BOOLEAN_FALSE;
            native_info.instance_state = DDS_NOT_ALIVE_DISPOSED_INSTANCE_STATE;
        } else {
            native_info.valid_data = DDS_BOOLEAN_TRUE;
            native_info.instance_state = DDS_ALIVE_INSTANCE_STATE;
        }

        samples.push_back(sample.release());
        infos.push_back(sample_info.release());
    }
}

void LatticeStreamReader::take(
        std::vector<DynamicData*>& samples,
        std::vector<SampleInfo*>& infos)
{
    drain_queue(samples, infos, true);
}

void LatticeStreamReader::read(
        std::vector<DynamicData*>& samples,
        std::vector<SampleInfo*>& infos)
{
    drain_queue(samples, infos, false);
}

void LatticeStreamReader::take(
        std::vector<DynamicData*>& samples,
        std::vector<SampleInfo*>& infos,
        const rti::routing::adapter::SelectorState&)
{
    drain_queue(samples, infos, true);
}

void LatticeStreamReader::read(
        std::vector<DynamicData*>& samples,
        std::vector<SampleInfo*>& infos,
        const rti::routing::adapter::SelectorState&)
{
    drain_queue(samples, infos, false);
}

void LatticeStreamReader::return_loan(
        std::vector<DynamicData*>& samples,
        std::vector<SampleInfo*>& infos)
{
    for (auto* sample : samples) {
        delete sample;
    }
    for (auto* info : infos) {
        delete info;
    }
    samples.clear();
    infos.clear();
}

// ============================================================================
// LatticeStreamWriter
// ============================================================================

LatticeStreamWriter::LatticeStreamWriter(
        LatticeConnection& connection,
        const rti::routing::StreamInfo& stream_info,
        const rti::routing::PropertySet& properties)
    : connection_(connection),
      rpc_(resolve_lattice_rpc(
              get_property(properties, "rpc", stream_info.stream_name()),
              false,
              get_property(properties, "rpc_kind"))),
      payload_mode_(parse_payload_mode(get_property(properties, "payload_mode", "inner"))),
      buffer_member_path_(get_property(properties, "buffer_member", "payload.data")),
      rpc_timeout_ms_(static_cast<std::uint32_t>(
              std::stoul(get_property(properties, "rpc_timeout_ms", "10000")))),
      max_retries_(static_cast<std::uint32_t>(
              std::stoul(get_property(properties, "max_retries", "3"))))
{
    if (rpc_.kind == RpcKind::ServerStream) {
        throw std::invalid_argument(
                "Output stream '" + stream_info.stream_name() +
                "' requires a unary or client-streaming Lattice RPC, got: " + rpc_.grpc_path);
    }
}

LatticeStreamWriter::~LatticeStreamWriter()
{
    stop();
}

void LatticeStreamWriter::stop()
{
    stopping_.store(true);
    std::lock_guard<std::mutex> lock(stream_mutex_);
    close_client_stream_locked(true);
}

int LatticeStreamWriter::write(
        const std::vector<DynamicData*>& samples,
        const std::vector<SampleInfo*>& infos)
{
    int written_count = 0;
    for (std::size_t index = 0; index < samples.size(); ++index) {
        if (stopping_.load()) {
            break;
        }
        if (index < infos.size() && infos[index] != nullptr && !infos[index]->valid()) {
            continue;
        }
        const auto* sample = samples[index];
        if (sample == nullptr) {
            continue;
        }

        const std::string raw_payload = read_buffer_member(*sample, buffer_member_path_);
        if (raw_payload.empty() && payload_mode_ == PayloadMode::Inner && rpc_.request_wrap_tag != 0U) {
            continue;
        }

        const std::string request_bytes =
                prepare_outbound_request_bytes(rpc_, payload_mode_, raw_payload);

        const bool sent = (rpc_.kind == RpcKind::ClientStream)
                ? send_client_stream_with_retry(request_bytes)
                : send_unary_with_retry(request_bytes);
        if (sent) {
            ++written_count;
        }
    }
    return written_count;
}

bool LatticeStreamWriter::send_unary_with_retry(std::string_view request_bytes)
{
    std::uint32_t backoff_ms = connection_.initial_backoff_ms();

    for (std::uint32_t attempt = 0U; attempt <= max_retries_ && !stopping_.load(); ++attempt) {
        grpc::ClientContext context;
        connection_.configure_client_context(context);
        if (rpc_timeout_ms_ > 0U) {
            context.set_deadline(
                    std::chrono::system_clock::now() +
                    std::chrono::milliseconds(rpc_timeout_ms_));
        }

        grpc::CompletionQueue cq;
        const grpc::ByteBuffer req_buf = string_to_byte_buffer(request_bytes);
        grpc::ByteBuffer resp_buf;
        grpc::Status status;

        auto call = connection_.generic_stub().PrepareUnaryCall(
                &context,
                rpc_.grpc_path,
                req_buf,
                &cq);
        call->StartCall();
        call->Finish(&resp_buf, &status, reinterpret_cast<void*>(1));
        wait_for_tag(cq, reinterpret_cast<void*>(1));
        drain_and_shutdown_cq(cq);

        if (status.ok()) {
            return true;
        }

        if (!LatticeConnection::is_retryable_status(status.error_code()) ||
            attempt == max_retries_) {
            std::cerr << "[rtilatticeadapter] Unary RPC '" << rpc_.grpc_path
                      << "' failed (code=" << static_cast<int>(status.error_code())
                      << "): " << status.error_message() << "\n";
            return false;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(backoff_ms));
        backoff_ms = std::min(backoff_ms * 2U, connection_.max_backoff_ms());
    }
    return false;
}

bool LatticeStreamWriter::open_client_stream_locked()
{
    auto session = std::make_unique<ClientStreamSession>();
    connection_.configure_client_context(session->context);
    session->stream = connection_.generic_stub().PrepareCall(
            &session->context,
            rpc_.grpc_path,
            &session->cq);
    if (!session->stream) {
        drain_and_shutdown_cq(session->cq);
        return false;
    }

    session->stream->StartCall(reinterpret_cast<void*>(1));
    if (!wait_for_tag(session->cq, reinterpret_cast<void*>(1))) {
        grpc::Status ignored_status;
        session->stream->Finish(&ignored_status, reinterpret_cast<void*>(2));
        wait_for_tag(session->cq, reinterpret_cast<void*>(2));
        drain_and_shutdown_cq(session->cq);
        return false;
    }

    client_stream_ = std::move(session);
    return true;
}

void LatticeStreamWriter::close_client_stream_locked(bool graceful)
{
    if (!client_stream_) {
        return;
    }
    if (graceful && client_stream_->stream) {
        client_stream_->stream->WritesDone(reinterpret_cast<void*>(10));
        if (wait_for_tag(client_stream_->cq, reinterpret_cast<void*>(10))) {
            grpc::ByteBuffer ignored_resp;
            client_stream_->stream->Read(&ignored_resp, reinterpret_cast<void*>(11));
            wait_for_tag(client_stream_->cq, reinterpret_cast<void*>(11));
        }
    } else {
        client_stream_->context.TryCancel();
    }

    if (client_stream_->stream) {
        grpc::Status finish_status;
        client_stream_->stream->Finish(&finish_status, reinterpret_cast<void*>(12));
        wait_for_tag(client_stream_->cq, reinterpret_cast<void*>(12));
    }
    drain_and_shutdown_cq(client_stream_->cq);
    client_stream_.reset();
}

bool LatticeStreamWriter::send_client_stream_with_retry(std::string_view request_bytes)
{
    std::lock_guard<std::mutex> lock(stream_mutex_);
    std::uint32_t backoff_ms = connection_.initial_backoff_ms();

    for (std::uint32_t attempt = 0U; attempt <= max_retries_ && !stopping_.load(); ++attempt) {
        if (!client_stream_ && !open_client_stream_locked()) {
            if (attempt == max_retries_) {
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(backoff_ms));
            backoff_ms = std::min(backoff_ms * 2U, connection_.max_backoff_ms());
            continue;
        }

        const grpc::ByteBuffer req_buf = string_to_byte_buffer(request_bytes);
        client_stream_->stream->Write(req_buf, reinterpret_cast<void*>(20));
        if (wait_for_tag(client_stream_->cq, reinterpret_cast<void*>(20))) {
            return true;
        }

        // Stream broke; clean up and reconnect
        close_client_stream_locked(false);
        if (attempt < max_retries_) {
            std::this_thread::sleep_for(std::chrono::milliseconds(backoff_ms));
            backoff_ms = std::min(backoff_ms * 2U, connection_.max_backoff_ms());
        }
    }
    return false;
}

// ============================================================================
// LatticeConnection
// ============================================================================

LatticeConnection::LatticeConnection(const rti::routing::PropertySet& properties)
{
    use_tls_ = parse_bool(get_property(properties, "use_tls"), true);

    std::string raw_endpoint = get_property(properties, "endpoint");
    if (raw_endpoint.empty()) {
        raw_endpoint = get_env_string("LATTICE_ENDPOINT");
    }
    endpoint_ = strip_scheme_and_normalize_endpoint(raw_endpoint, use_tls_);
    if (endpoint_.empty()) {
        throw std::invalid_argument(
                "Missing Lattice gRPC endpoint: set the 'endpoint' connection property "
                "or the LATTICE_ENDPOINT environment variable.");
    }

    bearer_token_ = get_property(properties, "bearer_token");
    if (bearer_token_.empty()) {
        bearer_token_ = get_env_string("ENVIRONMENT_TOKEN");
    }

    sandboxes_token_ = get_property(properties, "sandboxes_token");
    if (sandboxes_token_.empty()) {
        sandboxes_token_ = get_env_string("SANDBOXES_TOKEN");
    }

    max_queue_size_ = static_cast<std::size_t>(
            std::stoul(get_property(properties, "max_queue_size", "2048")));
    initial_backoff_ms_ = static_cast<std::uint32_t>(
            std::stoul(get_property(properties, "initial_backoff_ms", "500")));
    max_backoff_ms_ = static_cast<std::uint32_t>(
            std::stoul(get_property(properties, "max_backoff_ms", "30000")));

    for (const auto& kv : properties) {
        constexpr std::string_view prefix = "metadata.";
        if (kv.first.rfind(prefix, 0) == 0 && kv.first.size() > prefix.size()) {
            std::string header_key = kv.first.substr(prefix.size());
            std::transform(
                    header_key.begin(),
                    header_key.end(),
                    header_key.begin(),
                    [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            extra_metadata_.emplace_back(std::move(header_key), kv.second);
        }
    }

    grpc::ChannelArguments channel_args;
    const int max_msg_bytes = std::stoi(
            get_property(properties, "max_receive_message_bytes", "67108864"));
    channel_args.SetMaxReceiveMessageSize(max_msg_bytes);
    channel_args.SetMaxSendMessageSize(max_msg_bytes);

    const int keepalive_ms = std::stoi(get_property(properties, "keepalive_time_ms", "30000"));
    if (keepalive_ms > 0) {
        channel_args.SetInt(GRPC_ARG_KEEPALIVE_TIME_MS, keepalive_ms);
        channel_args.SetInt(GRPC_ARG_KEEPALIVE_PERMIT_WITHOUT_CALLS, 1);
    }

    const std::string ssl_override = get_property(properties, "ssl_target_name_override");
    if (!ssl_override.empty()) {
        channel_args.SetSslTargetNameOverride(ssl_override);
    }

    std::shared_ptr<grpc::ChannelCredentials> creds;
    if (use_tls_) {
        grpc::SslCredentialsOptions ssl_opts;
        const std::string root_certs = get_property(properties, "root_certs_file");
        const std::string client_cert = get_property(properties, "client_cert_file");
        const std::string client_key = get_property(properties, "client_key_file");
        if (!root_certs.empty()) {
            ssl_opts.pem_root_certs = read_text_file(root_certs);
        }
        if (!client_cert.empty() || !client_key.empty()) {
            if (client_cert.empty() || client_key.empty()) {
                throw std::invalid_argument(
                        "Both client_cert_file and client_key_file must be provided for mTLS");
            }
            ssl_opts.pem_cert_chain = read_text_file(client_cert);
            ssl_opts.pem_private_key = read_text_file(client_key);
        }
        creds = grpc::SslCredentials(ssl_opts);
    } else {
        creds = grpc::InsecureChannelCredentials();
    }

    channel_ = grpc::CreateCustomChannel(endpoint_, creds, channel_args);
    generic_stub_ = std::make_unique<grpc::GenericStub>(channel_);
}

LatticeConnection::~LatticeConnection()
{
    std::vector<LatticeStreamReader*> readers_copy;
    std::vector<LatticeStreamWriter*> writers_copy;
    {
        std::lock_guard<std::mutex> lock(endpoints_mutex_);
        readers_copy = readers_;
        writers_copy = writers_;
    }
    for (auto* reader : readers_copy) {
        reader->stop();
    }
    for (auto* writer : writers_copy) {
        writer->stop();
    }
}

rti::routing::adapter::StreamReader* LatticeConnection::create_stream_reader(
        rti::routing::adapter::Session*,
        const rti::routing::StreamInfo& stream_info,
        const rti::routing::PropertySet& properties,
        rti::routing::adapter::StreamReaderListener* listener)
{
    auto reader = std::make_unique<LatticeStreamReader>(
            *this,
            stream_info,
            properties,
            listener,
            max_queue_size_);
    auto* raw_ptr = reader.release();
    {
        std::lock_guard<std::mutex> lock(endpoints_mutex_);
        readers_.push_back(raw_ptr);
    }
    return raw_ptr;
}

void LatticeConnection::delete_stream_reader(rti::routing::adapter::StreamReader* reader)
{
    auto* typed = dynamic_cast<LatticeStreamReader*>(reader);
    if (typed != nullptr) {
        {
            std::lock_guard<std::mutex> lock(endpoints_mutex_);
            readers_.erase(
                    std::remove(readers_.begin(), readers_.end(), typed),
                    readers_.end());
        }
        typed->stop();
    }
    delete reader;
}

rti::routing::adapter::StreamWriter* LatticeConnection::create_stream_writer(
        rti::routing::adapter::Session*,
        const rti::routing::StreamInfo& stream_info,
        const rti::routing::PropertySet& properties)
{
    auto writer = std::make_unique<LatticeStreamWriter>(*this, stream_info, properties);
    auto* raw_ptr = writer.release();
    {
        std::lock_guard<std::mutex> lock(endpoints_mutex_);
        writers_.push_back(raw_ptr);
    }
    return raw_ptr;
}

void LatticeConnection::delete_stream_writer(rti::routing::adapter::StreamWriter* writer)
{
    auto* typed = dynamic_cast<LatticeStreamWriter*>(writer);
    if (typed != nullptr) {
        {
            std::lock_guard<std::mutex> lock(endpoints_mutex_);
            writers_.erase(
                    std::remove(writers_.begin(), writers_.end(), typed),
                    writers_.end());
        }
        typed->stop();
    }
    delete writer;
}

void LatticeConnection::configure_client_context(grpc::ClientContext& context) const
{
    if (!bearer_token_.empty()) {
        context.AddMetadata("authorization", "Bearer " + bearer_token_);
    }
    if (!sandboxes_token_.empty()) {
        context.AddMetadata("anduril-sandbox-authorization", "Bearer " + sandboxes_token_);
    }
    for (const auto& kv : extra_metadata_) {
        context.AddMetadata(kv.first, kv.second);
    }
}

bool LatticeConnection::is_retryable_status(grpc::StatusCode code) noexcept
{
    return code == grpc::StatusCode::UNAVAILABLE ||
           code == grpc::StatusCode::DEADLINE_EXCEEDED ||
           code == grpc::StatusCode::RESOURCE_EXHAUSTED ||
           code == grpc::StatusCode::ABORTED ||
           code == grpc::StatusCode::INTERNAL ||
           code == grpc::StatusCode::UNKNOWN;
}

} // namespace rti::gateway::lattice
