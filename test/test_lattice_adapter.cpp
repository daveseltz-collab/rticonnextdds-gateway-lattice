/**
 * @file test_lattice_adapter.cpp
 * @brief End-to-end unit & gRPC transport test for LatticeEnvelope and
 *        LatticeConnection against an in-process Lattice gRPC server
 *        implementing EntityManagerAPI and TaskManagerAPI.
 */

#include "LatticeConnection.hpp"
#include "LatticeEnvelope.hpp"

#include <dds/core/xtypes/CollectionTypes.hpp>
#include <dds/core/xtypes/MemberType.hpp>
#include <dds/core/xtypes/PrimitiveTypes.hpp>
#include <dds/core/xtypes/StructType.hpp>

#include <grpcpp/generic/async_generic_service.h>
#include <grpcpp/grpcpp.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace dds::core::xtypes;
using namespace rti::gateway::lattice;

grpc::ByteBuffer make_grpc_buffer(std::string_view bytes)
{
    grpc::Slice slice(bytes.data(), bytes.size());
    return grpc::ByteBuffer(&slice, 1);
}

std::string read_grpc_buffer(const grpc::ByteBuffer& buffer)
{
    std::vector<grpc::Slice> slices;
    buffer.Dump(&slices);
    std::string out;
    out.reserve(buffer.Length());
    for (const auto& s : slices) {
        out.append(reinterpret_cast<const char*>(s.begin()), s.size());
    }
    return out;
}

/** Builds a binary `anduril.entitymanager.v1.Entity` frame for tests. */
std::string make_test_entity(
        std::string_view entity_id,
        std::uint32_t template_enum,
        std::string_view platform_type,
        double lat_deg,
        double lon_deg,
        bool is_live = true)
{
    std::string entity;
    append_length_delimited(entity, 1U, entity_id);
    append_length_delimited(entity, 2U, "Test Lattice entity");
    append_bool_field(entity, 3U, is_live);

    std::string pos;
    append_double_field(pos, 1U, lat_deg);
    append_double_field(pos, 2U, lon_deg);
    std::string loc;
    append_length_delimited(loc, 1U, pos);
    append_length_delimited(entity, 6U, loc);

    std::string ontology;
    append_uint32_field(ontology, 2U, template_enum);
    append_length_delimited(ontology, 3U, platform_type);
    append_length_delimited(entity, 11U, ontology);
    return entity;
}

/** Wraps an `Entity` into `StreamEntityComponentsResponse`. */
std::string make_entity_stream_response(std::uint32_t event_type_enum, std::string_view entity_bytes)
{
    std::string entity_event;
    append_uint32_field(entity_event, 1U, event_type_enum);
    append_length_delimited(entity_event, 3U, entity_bytes);
    std::string resp;
    append_length_delimited(resp, 1U, entity_event);
    return resp;
}

std::string make_entity_heartbeat_response()
{
    std::string hb;
    append_length_delimited(hb, 1U, "\x08\x01");
    std::string resp;
    append_length_delimited(resp, 2U, hb);
    return resp;
}

/** Builds `ListenAsAgentResponse` carrying `ExecuteRequest { Task }`. */
std::string make_agent_execute_response(
        std::string_view task_id,
        std::string_view assignee_entity_id,
        std::string_view type_url)
{
    std::string version;
    append_length_delimited(version, 1U, task_id);
    append_uint32_field(version, 2U, 1U);
    append_uint32_field(version, 3U, 1U);

    std::string spec_any;
    append_length_delimited(spec_any, 1U, type_url);
    append_length_delimited(spec_any, 2U, "\x0a\x08target-1");

    std::string system_msg;
    append_length_delimited(system_msg, 1U, "cuas_effector");
    append_length_delimited(system_msg, 2U, assignee_entity_id);
    std::string principal;
    append_length_delimited(principal, 1U, system_msg);
    std::string relations;
    append_length_delimited(relations, 1U, principal);

    std::string task;
    append_length_delimited(task, 1U, version);
    append_length_delimited(task, 3U, spec_any);
    append_length_delimited(task, 8U, relations);

    std::string exec_req;
    append_length_delimited(exec_req, 1U, task);
    std::string resp;
    append_length_delimited(resp, 1U, exec_req);
    return resp;
}

/** Builds `StatusUpdate` for `UpdateStatusRequest`. */
std::string make_status_update(std::string_view task_id, std::uint32_t status_enum)
{
    std::string version;
    append_length_delimited(version, 1U, task_id);
    append_uint32_field(version, 2U, 1U);
    append_uint32_field(version, 3U, 2U);

    std::string task_status;
    append_uint32_field(task_status, 1U, status_enum);

    std::string status_update;
    append_length_delimited(status_update, 1U, version);
    append_length_delimited(status_update, 2U, task_status);
    return status_update;
}

StructType make_lattice_message_type()
{
    StructType payload("MessagePayload");
    payload.add_member(Member("data", SequenceType(primitive_type<uint8_t>())));

    StructType msg("RTI::Lattice::Message");
    msg.add_member(Member("entity_id", StringType(128)));
    msg.add_member(Member("task_id", StringType(128)));
    msg.add_member(Member("message_type", StringType(128)));
    msg.add_member(Member("event_type", StringType(64)));
    msg.add_member(Member("payload", payload));
    return msg;
}

struct CountListener {
    std::atomic<int> notifications{0};
    RTI_RoutingServiceStreamReaderListenerExt native{};
    std::unique_ptr<rti::routing::adapter::StreamReaderListener> wrapper;

    CountListener()
    {
        native.listener_data = this;
        native.on_data_available = [](RTI_RoutingServiceStreamReader, void* data) {
            ++static_cast<CountListener*>(data)->notifications;
        };
        wrapper = std::make_unique<rti::routing::adapter::StreamReaderListener>(&native);
    }
};

/**
 * @brief Lightweight in-process Lattice mock server using CallbackGenericService
 *        to validate unary, client-streaming, server-streaming, and auth headers.
 */
class MockLatticeCallbackService : public grpc::CallbackGenericService {
public:
    std::mutex mutex;
    std::vector<std::string> unary_published_requests;
    std::vector<std::string> stream_published_requests;
    std::vector<std::string> status_update_requests;
    std::string last_auth_header;
    std::string last_sandbox_header;

    grpc::ServerGenericBidiReactor* CreateReactor(grpc::GenericCallbackServerContext* ctx) override
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            for (const auto& md : ctx->client_metadata()) {
                const std::string key(md.first.data(), md.first.size());
                const std::string val(md.second.data(), md.second.size());
                if (key == "authorization") {
                    last_auth_header = val;
                } else if (key == "anduril-sandbox-authorization") {
                    last_sandbox_header = val;
                }
            }
        }

        const std::string method = ctx->method();
        if (method == "/anduril.entitymanager.v1.EntityManagerAPI/PublishEntity") {
            return new UnaryCollectorReactor(*this, unary_published_requests);
        }
        if (method == "/anduril.taskmanager.v1.TaskManagerAPI/UpdateStatus") {
            return new UnaryCollectorReactor(*this, status_update_requests);
        }
        if (method == "/anduril.entitymanager.v1.EntityManagerAPI/PublishEntities") {
            return new ClientStreamCollectorReactor(*this);
        }
        if (method == "/anduril.entitymanager.v1.EntityManagerAPI/StreamEntityComponents") {
            return new EntityServerStreamReactor();
        }
        if (method == "/anduril.taskmanager.v1.TaskManagerAPI/ListenAsAgent") {
            return new AgentServerStreamReactor();
        }
        return CallbackGenericService::CreateReactor(ctx);
    }

private:
    class UnaryCollectorReactor : public grpc::ServerGenericBidiReactor {
    public:
        UnaryCollectorReactor(
                MockLatticeCallbackService& svc,
                std::vector<std::string>& sink)
            : svc_(svc), sink_(sink)
        {
            StartRead(&req_);
        }

        void OnReadDone(bool ok) override
        {
            if (!ok) {
                Finish(grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "Missing request"));
                return;
            }
            {
                std::lock_guard<std::mutex> lock(svc_.mutex);
                sink_.push_back(read_grpc_buffer(req_));
            }
            resp_ = make_grpc_buffer("");
            StartWrite(&resp_);
        }

        void OnWriteDone(bool) override
        {
            Finish(grpc::Status::OK);
        }

        void OnDone() override
        {
            delete this;
        }

    private:
        MockLatticeCallbackService& svc_;
        std::vector<std::string>& sink_;
        grpc::ByteBuffer req_;
        grpc::ByteBuffer resp_;
    };

    class ClientStreamCollectorReactor : public grpc::ServerGenericBidiReactor {
    public:
        explicit ClientStreamCollectorReactor(MockLatticeCallbackService& svc) : svc_(svc)
        {
            StartRead(&req_);
        }

        void OnReadDone(bool ok) override
        {
            if (ok) {
                {
                    std::lock_guard<std::mutex> lock(svc_.mutex);
                    svc_.stream_published_requests.push_back(read_grpc_buffer(req_));
                }
                StartRead(&req_);
            } else {
                resp_ = make_grpc_buffer("");
                StartWrite(&resp_);
            }
        }

        void OnWriteDone(bool) override
        {
            Finish(grpc::Status::OK);
        }

        void OnDone() override
        {
            delete this;
        }

    private:
        MockLatticeCallbackService& svc_;
        grpc::ByteBuffer req_;
        grpc::ByteBuffer resp_;
    };

    class EntityServerStreamReactor : public grpc::ServerGenericBidiReactor {
    public:
        EntityServerStreamReactor()
        {
            frames_.push_back(make_entity_heartbeat_response());
            frames_.push_back(make_entity_stream_response(
                    4U, // EVENT_TYPE_PREEXISTING
                    make_test_entity("asset-radar-1", 3U /* TEMPLATE_ASSET */, "Radar", 33.69, -117.91)));
            frames_.push_back(make_entity_stream_response(
                    1U, // EVENT_TYPE_CREATED
                    make_test_entity("track-uas-42", 1U /* TEMPLATE_TRACK */, "Air_Vehicle", 33.70, -117.92)));
            frames_.push_back(make_entity_stream_response(
                    3U, // EVENT_TYPE_DELETED
                    make_test_entity("track-uas-42", 1U /* TEMPLATE_TRACK */, "Air_Vehicle", 33.70, -117.92, false)));
            StartRead(&req_);
        }

        void OnReadDone(bool ok) override
        {
            if (ok) {
                write_next();
            } else {
                Finish(grpc::Status::OK);
            }
        }

        void OnWriteDone(bool ok) override
        {
            if (!ok) {
                Finish(grpc::Status::CANCELLED);
                return;
            }
            write_next();
        }

        void OnCancel() override
        {
            if (!finished_.exchange(true)) {
                Finish(grpc::Status::CANCELLED);
            }
        }

        void OnDone() override
        {
            delete this;
        }

    private:
        void write_next()
        {
            if (index_ < frames_.size()) {
                current_buf_ = make_grpc_buffer(frames_[index_++]);
                StartWrite(&current_buf_);
            }
            // Hold stream open until client cancels (matching live Lattice stream behavior)
        }

        grpc::ByteBuffer req_;
        grpc::ByteBuffer current_buf_;
        std::vector<std::string> frames_;
        std::size_t index_ = 0;
        std::atomic<bool> finished_{false};
    };

    class AgentServerStreamReactor : public grpc::ServerGenericBidiReactor {
    public:
        AgentServerStreamReactor()
        {
            frame_ = make_grpc_buffer(make_agent_execute_response(
                    "task-engage-99",
                    "effector-ciws-1",
                    "type.googleapis.com/cuas.tasks.v1.EngageTrack"));
            StartRead(&req_);
        }

        void OnReadDone(bool ok) override
        {
            if (ok) {
                StartWrite(&frame_);
            } else {
                Finish(grpc::Status::OK);
            }
        }

        void OnWriteDone(bool ok) override
        {
            if (!ok && !finished_.exchange(true)) {
                Finish(grpc::Status::CANCELLED);
            }
        }

        void OnCancel() override
        {
            if (!finished_.exchange(true)) {
                Finish(grpc::Status::CANCELLED);
            }
        }

        void OnDone() override
        {
            delete this;
        }

    private:
        grpc::ByteBuffer req_;
        grpc::ByteBuffer frame_;
        std::atomic<bool> finished_{false};
    };
};

} // namespace

#define REQUIRE(cond) \
    do { \
        if (!(cond)) { \
            std::cerr << "Check failed at line " << __LINE__ << ": " #cond "\n"; \
            return 1; \
        } \
    } while (false)

int main()
{
    // 1. Unit tests for LatticeEnvelope wire encoding/inspection & CSV filters
    const auto entity_bytes = make_test_entity(
            "track-uas-01",
            1U /* TEMPLATE_TRACK */,
            "Small_UAS",
            33.684,
            -117.826);
    const auto entity_info = inspect_entity_bytes(entity_bytes);
    REQUIRE(entity_info.entity_id == "track-uas-01");
    REQUIRE(entity_info.template_name == "TEMPLATE_TRACK");
    REQUIRE(entity_info.platform_type == "Small_UAS");
    REQUIRE(matches_csv_filter(entity_info.template_name, "TRACK"));
    REQUIRE(!matches_csv_filter(entity_info.template_name, "ASSET"));
    REQUIRE(matches_csv_filter("EVENT_TYPE_CREATED", "created,update"));

    const auto pub_rpc = resolve_lattice_rpc("publish_entity", false);
    REQUIRE(pub_rpc.grpc_path == "/anduril.entitymanager.v1.EntityManagerAPI/PublishEntity");
    REQUIRE(pub_rpc.kind == RpcKind::Unary);
    const auto wrapped_pub = prepare_outbound_request_bytes(pub_rpc, PayloadMode::Inner, entity_bytes);
    REQUIRE(wrapped_pub.size() > entity_bytes.size());

    // 2. Start in-process Lattice gRPC mock server
    MockLatticeCallbackService mock_service;
    int bound_port = 0;
    grpc::ServerBuilder builder;
    builder.AddListeningPort(
            "127.0.0.1:0",
            grpc::InsecureServerCredentials(),
            &bound_port);
    builder.RegisterCallbackGenericService(&mock_service);
    auto server = builder.BuildAndStart();
    REQUIRE(server != nullptr);
    REQUIRE(bound_port > 0);

    // 3. Connect LatticeConnection with Bearer + Sandboxes tokens
    rti::routing::PropertySet conn_props{
        {"endpoint", "127.0.0.1:" + std::to_string(bound_port)},
        {"use_tls", "false"},
        {"bearer_token", "test-env-token-123"},
        {"sandboxes_token", "test-sandbox-token-456"}
    };
    LatticeConnection connection(conn_props);

    const auto msg_type = make_lattice_message_type();
    auto make_stream_info = [&](const char* stream_name) {
        rti::routing::StreamInfo info(stream_name, "RTI::Lattice::Message");
        info.type_info().type_representation_kind(
                rti::routing::TypeRepresentationKind::DYNAMIC_TYPE);
        info.type_info().type_representation(
                const_cast<void*>(reinterpret_cast<const void*>(&msg_type.native())));
        return info;
    };

    // 4. Test StreamEntityComponents (server-streaming Lattice -> DDS, filtering TRACKs only)
    CountListener entity_listener;
    auto entity_stream_info = make_stream_info("stream_entities");
    rti::routing::PropertySet entity_reader_props{
        {"template", "TRACK"},
        {"heartbeat_period_millis", "5000"}
    };
    auto* entity_reader = dynamic_cast<LatticeStreamReader*>(
            connection.create_stream_reader(
                    nullptr,
                    entity_stream_info,
                    entity_reader_props,
                    entity_listener.wrapper.get()));
    REQUIRE(entity_reader != nullptr);

    for (int i = 0; i < 50 && entity_listener.notifications.load() < 2; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    REQUIRE(entity_listener.notifications.load() == 2);

    std::vector<DynamicData*> rx_samples;
    std::vector<dds::sub::SampleInfo*> rx_infos;
    entity_reader->take(rx_samples, rx_infos);
    REQUIRE(rx_samples.size() == 2);
    REQUIRE(rx_samples[0]->value<std::string>("entity_id") == "track-uas-42");
    REQUIRE(rx_samples[0]->value<std::string>("event_type") == "EVENT_TYPE_CREATED");
    REQUIRE(rx_samples[0]->value<std::string>("message_type") == "anduril.entitymanager.v1.Entity");
    REQUIRE(rx_samples[1]->value<std::string>("event_type") == "EVENT_TYPE_DELETED");
    entity_reader->return_loan(rx_samples, rx_infos);

    // 5. Test Unary PublishEntity & Client-Streaming PublishEntities (DDS -> Lattice)
    auto pub_unary_info = make_stream_info("publish_entity");
    auto* unary_writer = dynamic_cast<LatticeStreamWriter*>(
            connection.create_stream_writer(nullptr, pub_unary_info, {}));
    REQUIRE(unary_writer != nullptr);

    auto pub_stream_info = make_stream_info("publish_entities");
    auto* stream_writer = dynamic_cast<LatticeStreamWriter*>(
            connection.create_stream_writer(nullptr, pub_stream_info, {}));
    REQUIRE(stream_writer != nullptr);

    auto make_envelope_sample = [&](std::string_view payload) {
        DynamicData sample(msg_type);
        auto loan = sample.loan_value("payload");
        std::vector<uint8_t> bytes(payload.begin(), payload.end());
        loan.get().set_values<uint8_t>("data", bytes);
        return sample;
    };

    DynamicData out_sample_1 = make_envelope_sample(entity_bytes);
    dds::sub::SampleInfo valid_info;
    valid_info.delegate().native().valid_data = DDS_BOOLEAN_TRUE;
    std::vector<DynamicData*> write_samples{&out_sample_1};
    std::vector<dds::sub::SampleInfo*> write_infos{&valid_info};

    REQUIRE(unary_writer->write(write_samples, write_infos) == 1);
    REQUIRE(stream_writer->write(write_samples, write_infos) == 1);
    REQUIRE(stream_writer->write(write_samples, write_infos) == 1);

    // 6. Test ListenAsAgent (Lattice -> DDS) + UpdateStatus (DDS -> Lattice)
    CountListener agent_listener;
    auto agent_stream_info = make_stream_info("listen_as_agent");
    rti::routing::PropertySet agent_props{
        {"agent_entity_ids", "effector-ciws-1"}
    };
    auto* agent_reader = dynamic_cast<LatticeStreamReader*>(
            connection.create_stream_reader(
                    nullptr,
                    agent_stream_info,
                    agent_props,
                    agent_listener.wrapper.get()));
    REQUIRE(agent_reader != nullptr);

    for (int i = 0; i < 50 && agent_listener.notifications.load() < 1; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    REQUIRE(agent_listener.notifications.load() == 1);

    agent_reader->take(rx_samples, rx_infos);
    REQUIRE(rx_samples.size() == 1);
    REQUIRE(rx_samples[0]->value<std::string>("task_id") == "task-engage-99");
    REQUIRE(rx_samples[0]->value<std::string>("entity_id") == "effector-ciws-1");
    REQUIRE(rx_samples[0]->value<std::string>("event_type") == "EXECUTE_REQUEST");
    REQUIRE(rx_samples[0]->value<std::string>("message_type") == "anduril.taskmanager.v1.Task");
    agent_reader->return_loan(rx_samples, rx_infos);

    auto status_stream_info = make_stream_info("update_status");
    auto* status_writer = dynamic_cast<LatticeStreamWriter*>(
            connection.create_stream_writer(nullptr, status_stream_info, {}));
    REQUIRE(status_writer != nullptr);

    DynamicData status_sample = make_envelope_sample(
            make_status_update("task-engage-99", 5U /* STATUS_ACK */));
    std::vector<DynamicData*> status_samples{&status_sample};
    REQUIRE(status_writer->write(status_samples, write_infos) == 1);

    // Cleanly delete endpoints before inspecting server state
    connection.delete_stream_reader(entity_reader);
    connection.delete_stream_reader(agent_reader);
    connection.delete_stream_writer(unary_writer);
    connection.delete_stream_writer(stream_writer);
    connection.delete_stream_writer(status_writer);

    {
        std::lock_guard<std::mutex> lock(mock_service.mutex);
        REQUIRE(mock_service.last_auth_header == "Bearer test-env-token-123");
        REQUIRE(mock_service.last_sandbox_header == "Bearer test-sandbox-token-456");
        REQUIRE(mock_service.unary_published_requests.size() == 1);
        REQUIRE(mock_service.stream_published_requests.size() == 2);
        REQUIRE(mock_service.status_update_requests.size() == 1);
    }

    server->Shutdown();
    server->Wait();
    std::cout << "All Lattice gRPC adapter tests passed.\n";
    return 0;
}
