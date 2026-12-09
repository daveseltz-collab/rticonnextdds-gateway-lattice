#pragma once

/**
 * @file LatticeConnection.hpp
 * @brief RTI Routing Service Connection, StreamReader, and StreamWriter
 *        implementations for Anduril Lattice over gRPC + Protocol Buffers v3.
 */

#include "LatticeEnvelope.hpp"

#include <dds/core/xtypes/DynamicData.hpp>
#include <dds/core/xtypes/DynamicType.hpp>
#include <dds/sub/SampleInfo.hpp>
#include <rti/routing/adapter/AdapterPlugin.hpp>

#include <grpcpp/generic/generic_stub.h>
#include <grpcpp/grpcpp.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace rti::gateway::lattice {

class LatticeConnection;

/**
 * @brief Routing Service `<input>` reader that opens a persistent Lattice gRPC
 *        server-streaming RPC (`StreamEntityComponents`, `ListenAsAgent`,
 *        `StreamTasks`, `ListenForManualControlFrames`, or any custom
 *        `/package.Service/Method`), filters events, and exposes samples as
 *        `RTI::Lattice::Message` (or compatible byte-envelope DynamicData).
 */
class LatticeStreamReader : public rti::routing::adapter::DynamicDataStreamReader {
public:
    LatticeStreamReader(
            LatticeConnection& connection,
            const rti::routing::StreamInfo& stream_info,
            const rti::routing::PropertySet& properties,
            rti::routing::adapter::StreamReaderListener* listener,
            std::size_t max_queue_size);

    ~LatticeStreamReader() override;

    void stop();

    void take(
            std::vector<dds::core::xtypes::DynamicData*>& samples,
            std::vector<dds::sub::SampleInfo*>& infos) override;
    void read(
            std::vector<dds::core::xtypes::DynamicData*>& samples,
            std::vector<dds::sub::SampleInfo*>& infos) override;
    void take(
            std::vector<dds::core::xtypes::DynamicData*>& samples,
            std::vector<dds::sub::SampleInfo*>& infos,
            const rti::routing::adapter::SelectorState&) override;
    void read(
            std::vector<dds::core::xtypes::DynamicData*>& samples,
            std::vector<dds::sub::SampleInfo*>& infos,
            const rti::routing::adapter::SelectorState&) override;
    void return_loan(
            std::vector<dds::core::xtypes::DynamicData*>& samples,
            std::vector<dds::sub::SampleInfo*>& infos) override;

private:
    void stream_worker_loop();
    bool enqueue_if_matching(LatticeEnvelopeInfo&& frame);
    void drain_queue(
            std::vector<dds::core::xtypes::DynamicData*>& samples,
            std::vector<dds::sub::SampleInfo*>& infos,
            bool remove_queued);

    LatticeConnection& connection_;
    dds::core::xtypes::DynamicType stream_type_;
    rti::routing::adapter::StreamReaderListener* listener_;
    ResolvedLatticeRpc rpc_;
    PayloadMode payload_mode_;
    std::string request_bytes_;
    std::string buffer_member_path_;
    bool emit_heartbeats_ = false;
    bool dispose_on_delete_ = false;

    std::string event_type_filter_;
    std::string entity_id_filter_;
    std::string task_id_filter_;
    std::string template_filter_;
    std::string platform_type_filter_;

    std::size_t max_queue_size_;
    std::mutex queue_mutex_;
    std::condition_variable queue_cv_;
    std::deque<LatticeEnvelopeInfo> frame_queue_;

    std::atomic<bool> stopping_{false};
    std::mutex context_mutex_;
    grpc::ClientContext* active_context_ = nullptr;
    std::condition_variable backoff_cv_;
    std::thread reader_thread_;
    std::thread notifier_thread_;
};

/**
 * @brief Routing Service `<output>` writer that extracts binary Protocol
 *        Buffers payloads from `RTI::Lattice::Message` (or compatible
 *        DynamicData) and invokes unary (`PublishEntity`, `CreateTask`,
 *        `UpdateStatus`, `CancelTask`, `OverrideEntity`) or persistent
 *        client-streaming (`PublishEntities`) Lattice gRPC RPCs with automatic
 *        retry and stream recovery.
 */
class LatticeStreamWriter : public rti::routing::adapter::DynamicDataStreamWriter {
public:
    LatticeStreamWriter(
            LatticeConnection& connection,
            const rti::routing::StreamInfo& stream_info,
            const rti::routing::PropertySet& properties);

    ~LatticeStreamWriter() override;

    void stop();

    int write(
            const std::vector<dds::core::xtypes::DynamicData*>& samples,
            const std::vector<dds::sub::SampleInfo*>& infos) override;

private:
    struct ClientStreamSession {
        grpc::ClientContext context;
        grpc::CompletionQueue cq;
        std::unique_ptr<grpc::GenericClientAsyncReaderWriter> stream;
    };

    bool send_unary_with_retry(std::string_view request_bytes);
    bool send_client_stream_with_retry(std::string_view request_bytes);
    bool open_client_stream_locked();
    void close_client_stream_locked(bool graceful);

    LatticeConnection& connection_;
    ResolvedLatticeRpc rpc_;
    PayloadMode payload_mode_;
    std::string buffer_member_path_;
    std::uint32_t rpc_timeout_ms_ = 10000;
    std::uint32_t max_retries_ = 3;

    std::atomic<bool> stopping_{false};
    std::mutex stream_mutex_;
    std::unique_ptr<ClientStreamSession> client_stream_;
};

/**
 * @brief Manages a shared gRPC channel, TLS/mTLS credentials, Bearer
 *        (`ENVIRONMENT_TOKEN`) and Sandboxes (`SANDBOXES_TOKEN`) metadata, and
 *        exponential backoff policy for an Anduril Lattice environment.
 */
class LatticeConnection : public rti::routing::adapter::Connection {
public:
    explicit LatticeConnection(const rti::routing::PropertySet& properties);
    ~LatticeConnection() override;

    rti::routing::adapter::StreamReader* create_stream_reader(
            rti::routing::adapter::Session* session,
            const rti::routing::StreamInfo& stream_info,
            const rti::routing::PropertySet& properties,
            rti::routing::adapter::StreamReaderListener* listener) override;

    void delete_stream_reader(rti::routing::adapter::StreamReader* reader) override;

    rti::routing::adapter::StreamWriter* create_stream_writer(
            rti::routing::adapter::Session* session,
            const rti::routing::StreamInfo& stream_info,
            const rti::routing::PropertySet& properties) override;

    void delete_stream_writer(rti::routing::adapter::StreamWriter* writer) override;

    void configure_client_context(grpc::ClientContext& context) const;

    grpc::GenericStub& generic_stub() noexcept { return *generic_stub_; }
    const std::string& target_endpoint() const noexcept { return endpoint_; }
    std::uint32_t initial_backoff_ms() const noexcept { return initial_backoff_ms_; }
    std::uint32_t max_backoff_ms() const noexcept { return max_backoff_ms_; }

    static bool is_retryable_status(grpc::StatusCode code) noexcept;

private:
    std::string endpoint_;
    bool use_tls_ = true;
    std::string bearer_token_;
    std::string sandboxes_token_;
    std::vector<std::pair<std::string, std::string>> extra_metadata_;
    std::size_t max_queue_size_ = 2048;
    std::uint32_t initial_backoff_ms_ = 500;
    std::uint32_t max_backoff_ms_ = 30000;

    std::shared_ptr<grpc::Channel> channel_;
    std::unique_ptr<grpc::GenericStub> generic_stub_;

    std::mutex endpoints_mutex_;
    std::vector<LatticeStreamReader*> readers_;
    std::vector<LatticeStreamWriter*> writers_;
};

} // namespace rti::gateway::lattice
