/**
 * @file lattice_mock_server.cpp
 * @brief Local Anduril Lattice gRPC mock server implementing EntityManagerAPI
 *        (StreamEntityComponents, PublishEntity, PublishEntities) and
 *        TaskManagerAPI (ListenAsAgent, UpdateStatus) for offline testing with
 *        rtilatticeadapter and rtiprotobuftransf.
 */

#include "LatticeEnvelope.hpp"

#include <grpcpp/generic/async_generic_service.h>
#include <grpcpp/grpcpp.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace rti::gateway::lattice;

std::atomic<bool> g_running{true};

void signal_handler(int)
{
    g_running.store(false);
}

grpc::ByteBuffer to_byte_buffer(std::string_view payload)
{
    grpc::Slice slice(payload.data(), payload.size());
    return grpc::ByteBuffer(&slice, 1);
}

std::string from_byte_buffer(const grpc::ByteBuffer& buffer)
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

std::string build_simulated_entity(
        std::string_view entity_id,
        std::string_view alias_name,
        std::uint32_t template_enum,
        std::string_view platform_type,
        double lat_deg,
        double lon_deg,
        double alt_hae_m)
{
    std::string entity;
    append_length_delimited(entity, 1U, entity_id);
    append_length_delimited(entity, 2U, "Simulated Lattice COP track");
    append_bool_field(entity, 3U, true);

    std::string alt_wrap;
    append_double_field(alt_wrap, 1U, alt_hae_m);

    std::string pos;
    append_double_field(pos, 1U, lat_deg);
    append_double_field(pos, 2U, lon_deg);
    append_length_delimited(pos, 3U, alt_wrap);

    std::string loc;
    append_length_delimited(loc, 1U, pos);
    append_length_delimited(entity, 6U, loc);

    std::string aliases;
    append_length_delimited(aliases, 2U, alias_name);
    append_length_delimited(entity, 7U, aliases);

    std::string mil_view;
    append_uint32_field(mil_view, 1U, 3U /* DISPOSITION_HOSTILE */);
    append_uint32_field(mil_view, 2U, 1U /* ENVIRONMENT_AIR */);
    append_length_delimited(entity, 10U, mil_view);

    std::string ontology;
    append_uint32_field(ontology, 2U, template_enum);
    append_length_delimited(ontology, 3U, platform_type);
    append_length_delimited(entity, 11U, ontology);

    std::string provenance;
    append_length_delimited(provenance, 5U, "lattice_mock_server");
    append_length_delimited(provenance, 6U, "simulated_radar");
    append_length_delimited(entity, 12U, provenance);
    return entity;
}

std::string wrap_entity_stream_event(std::uint32_t event_enum, std::string_view entity_bytes)
{
    std::string ev;
    append_uint32_field(ev, 1U, event_enum);
    append_length_delimited(ev, 3U, entity_bytes);
    std::string resp;
    append_length_delimited(resp, 1U, ev);
    return resp;
}

std::string build_sample_agent_task(std::string_view task_id)
{
    std::string version;
    append_length_delimited(version, 1U, task_id);
    append_uint32_field(version, 2U, 1U);
    append_uint32_field(version, 3U, 1U);

    std::string spec_any;
    append_length_delimited(
            spec_any,
            1U,
            "type.googleapis.com/anduril.tasks.cuas.v1.EngageTrack");
    append_length_delimited(spec_any, 2U, "lattice-uas-track-01");

    std::string sys_msg;
    append_length_delimited(sys_msg, 1U, "dds_effector_service");
    append_length_delimited(sys_msg, 2U, "dds-effector-01");
    std::string principal;
    append_length_delimited(principal, 1U, sys_msg);
    std::string relations;
    append_length_delimited(relations, 1U, principal);

    std::string status;
    append_uint32_field(status, 1U, 3U /* STATUS_SENT */);

    std::string task;
    append_length_delimited(task, 1U, version);
    append_length_delimited(task, 2U, "Cue Effector on Hostile UAS");
    append_length_delimited(task, 3U, spec_any);
    append_length_delimited(task, 5U, status);
    append_length_delimited(task, 8U, relations);
    append_length_delimited(task, 10U, "Intercept hostile small UAS track");

    std::string exec_req;
    append_length_delimited(exec_req, 1U, task);
    std::string resp;
    append_length_delimited(resp, 1U, exec_req);
    return resp;
}

class LatticeMockService : public grpc::CallbackGenericService {
public:
    grpc::ServerGenericBidiReactor* CreateReactor(grpc::GenericCallbackServerContext* ctx) override
    {
        const std::string method = ctx->method();
        if (method == "/anduril.entitymanager.v1.EntityManagerAPI/StreamEntityComponents") {
            std::cout << "[LATTICE MOCK] Client subscribed to StreamEntityComponents\n";
            return new EntityStreamReactor();
        }
        if (method == "/anduril.entitymanager.v1.EntityManagerAPI/PublishEntity") {
            return new PublishUnaryReactor();
        }
        if (method == "/anduril.entitymanager.v1.EntityManagerAPI/PublishEntities") {
            std::cout << "[LATTICE MOCK] Client opened PublishEntities stream\n";
            return new PublishStreamReactor();
        }
        if (method == "/anduril.taskmanager.v1.TaskManagerAPI/ListenAsAgent") {
            std::cout << "[LATTICE MOCK] Agent connected to ListenAsAgent\n";
            return new AgentStreamReactor();
        }
        if (method == "/anduril.taskmanager.v1.TaskManagerAPI/UpdateStatus") {
            return new UpdateStatusReactor();
        }
        return CallbackGenericService::CreateReactor(ctx);
    }

private:
    class PublishUnaryReactor : public grpc::ServerGenericBidiReactor {
    public:
        PublishUnaryReactor() { StartRead(&req_); }
        void OnReadDone(bool ok) override
        {
            if (!ok) {
                Finish(grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "Empty request"));
                return;
            }
            const auto raw = from_byte_buffer(req_);
            std::cout << "[LATTICE MOCK] PublishEntity received (" << raw.size() << " bytes)\n";
            resp_ = to_byte_buffer("");
            StartWrite(&resp_);
        }
        void OnWriteDone(bool) override { Finish(grpc::Status::OK); }
        void OnDone() override { delete this; }
    private:
        grpc::ByteBuffer req_;
        grpc::ByteBuffer resp_;
    };

    class PublishStreamReactor : public grpc::ServerGenericBidiReactor {
    public:
        PublishStreamReactor() { StartRead(&req_); }
        void OnReadDone(bool ok) override
        {
            if (ok) {
                const auto raw = from_byte_buffer(req_);
                // Unwrap field 1 (`Entity`) of `PublishEntitiesRequest` (varint length)
                std::string_view entity_slice = raw;
                if (!raw.empty() && static_cast<std::uint8_t>(raw[0]) == 0x0aU) {
                    std::size_t idx = 1U;
                    std::uint64_t len = 0U;
                    unsigned int shift = 0U;
                    while (idx < raw.size()) {
                        const auto b = static_cast<std::uint8_t>(raw[idx++]);
                        len |= static_cast<std::uint64_t>(b & 0x7fU) << shift;
                        if ((b & 0x80U) == 0U) break;
                        shift += 7U;
                    }
                    if (idx + len <= raw.size()) {
                        entity_slice = std::string_view(raw).substr(idx, static_cast<std::size_t>(len));
                    }
                }
                const auto info = inspect_entity_bytes(entity_slice);
                std::cout << "[LATTICE MOCK] PublishEntities <- entity_id=" << info.entity_id
                          << " | template=" << info.template_name
                          << " | platform=" << info.platform_type << "\n";
                StartRead(&req_);
            } else {
                resp_ = to_byte_buffer("");
                StartWrite(&resp_);
            }
        }
        void OnWriteDone(bool) override { Finish(grpc::Status::OK); }
        void OnDone() override { delete this; }
    private:
        grpc::ByteBuffer req_;
        grpc::ByteBuffer resp_;
    };

    class UpdateStatusReactor : public grpc::ServerGenericBidiReactor {
    public:
        UpdateStatusReactor() { StartRead(&req_); }
        void OnReadDone(bool ok) override
        {
            if (ok) {
                const auto raw = from_byte_buffer(req_);
                std::cout << "[LATTICE MOCK] UpdateStatus received (" << raw.size() << " bytes)\n";
                resp_ = to_byte_buffer("");
                StartWrite(&resp_);
            } else {
                Finish(grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "Empty status"));
            }
        }
        void OnWriteDone(bool) override { Finish(grpc::Status::OK); }
        void OnDone() override { delete this; }
    private:
        grpc::ByteBuffer req_;
        grpc::ByteBuffer resp_;
    };

    class EntityStreamReactor : public grpc::ServerGenericBidiReactor {
    public:
        EntityStreamReactor() { StartRead(&req_); }

        void OnReadDone(bool ok) override
        {
            if (!ok) {
                Finish(grpc::Status::OK);
                return;
            }
            worker_ = std::thread([this] { stream_loop(); });
        }

        void OnWriteDone(bool ok) override
        {
            std::lock_guard<std::mutex> lock(mu_);
            write_in_flight_ = false;
            if (!ok) {
                cancelled_ = true;
            }
            cv_.notify_all();
        }

        void OnCancel() override
        {
            std::lock_guard<std::mutex> lock(mu_);
            cancelled_ = true;
            cv_.notify_all();
        }

        void OnDone() override
        {
            {
                std::lock_guard<std::mutex> lock(mu_);
                cancelled_ = true;
                cv_.notify_all();
            }
            if (worker_.joinable()) {
                worker_.join();
            }
            delete this;
        }

    private:
        void stream_loop()
        {
            std::uint32_t step = 0;
            while (g_running.load()) {
                {
                    std::unique_lock<std::mutex> lock(mu_);
                    if (cancelled_) break;
                }

                const double lat = 33.6945 + 0.0004 * static_cast<double>(step);
                const double lon = -117.9174 + 0.0005 * static_cast<double>(step);
                const std::uint32_t ev_enum = (step == 0U) ? 4U /* PREEXISTING */ : 2U /* UPDATE */;
                const auto frame = wrap_entity_stream_event(
                        ev_enum,
                        build_simulated_entity(
                                "lattice-uas-track-01",
                                "Hostile Quadcopter Alpha",
                                1U /* TEMPLATE_TRACK */,
                                "Small_UAS",
                                lat,
                                lon,
                                145.0));

                {
                    std::unique_lock<std::mutex> lock(mu_);
                    if (cancelled_) break;
                    write_in_flight_ = true;
                    out_buf_ = to_byte_buffer(frame);
                    StartWrite(&out_buf_);
                    cv_.wait(lock, [this] { return !write_in_flight_ || cancelled_; });
                    if (cancelled_) break;
                }

                ++step;
                std::unique_lock<std::mutex> lock(mu_);
                cv_.wait_for(lock, std::chrono::seconds(1), [this] {
                    return cancelled_ || !g_running.load();
                });
            }

            if (!finished_.exchange(true)) {
                Finish(grpc::Status::OK);
            }
        }

        grpc::ByteBuffer req_;
        grpc::ByteBuffer out_buf_;
        std::mutex mu_;
        std::condition_variable cv_;
        bool write_in_flight_ = false;
        bool cancelled_ = false;
        std::atomic<bool> finished_{false};
        std::thread worker_;
    };

    class AgentStreamReactor : public grpc::ServerGenericBidiReactor {
    public:
        AgentStreamReactor() { StartRead(&req_); }

        void OnReadDone(bool ok) override
        {
            if (!ok) {
                Finish(grpc::Status::OK);
                return;
            }
            out_buf_ = to_byte_buffer(build_sample_agent_task("task-cuas-engage-001"));
            StartWrite(&out_buf_);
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

        void OnDone() override { delete this; }

    private:
        grpc::ByteBuffer req_;
        grpc::ByteBuffer out_buf_;
        std::atomic<bool> finished_{false};
    };
};

} // namespace

int main(int argc, char* argv[])
{
    std::cout << std::unitbuf;
    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);

    std::string bind_addr = "127.0.0.1:50051";
    if (argc > 1) {
        bind_addr = argv[1];
    }

    LatticeMockService service;
    grpc::ServerBuilder builder;
    builder.AddListeningPort(bind_addr, grpc::InsecureServerCredentials());
    builder.RegisterCallbackGenericService(&service);
    auto server = builder.BuildAndStart();
    if (!server) {
        std::cerr << "Failed to start Lattice mock server on " << bind_addr << "\n";
        return 1;
    }

    std::cout << "Lattice gRPC Mock Server listening on " << bind_addr << " (Ctrl+C to stop)\n";
    while (g_running.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    server->Shutdown();
    server->Wait();
    return 0;
}
