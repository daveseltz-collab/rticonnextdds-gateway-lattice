/**
 * @file lattice_dds_app.cpp
 * @brief Example RTI Connext DDS C++ application subscribing to Lattice COP
 *        entities & agent tasks (both raw RTI::Lattice::Message and structured
 *        lattice_dds::Entity / lattice_dds::Task) and publishing DDS entities
 *        & task status updates back to Lattice.
 */

#include <dds/core/ddscore.hpp>
#include <dds/core/xtypes/DynamicData.hpp>
#include <dds/domain/ddsdomain.hpp>
#include <dds/pub/ddspub.hpp>
#include <dds/sub/ddssub.hpp>
#include <rti/core/QosProviderParams.hpp>

#include <atomic>
#include <chrono>
#include <csignal>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <string>
#include <thread>

namespace {

using dds::core::xtypes::DynamicData;

std::atomic<bool> g_running{true};

void handle_signal(int)
{
    g_running.store(false);
}

std::string get_opt_string(const DynamicData& data, const char* member)
{
    if (data.member_exists_in_type(member) && data.member_exists(member)) {
        return data.value<std::string>(member);
    }
    return {};
}

} // namespace

int main(int argc, char* argv[])
{
    std::cout << std::unitbuf;
    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    std::string xml_file = "lattice_dds_types.xml";
    if (argc > 1) {
        xml_file = argv[1];
    }

    try {
        dds::core::QosProvider provider(xml_file);
        auto participant = provider->create_participant_from_config(
                "LatticeAppLib::LatticeBridgeParticipant");

        auto raw_reader = rti::sub::find_datareader_by_name<dds::sub::DataReader<DynamicData>>(
                participant,
                "Sub::RawEntityReader");
        auto entity_reader = rti::sub::find_datareader_by_name<dds::sub::DataReader<DynamicData>>(
                participant,
                "Sub::EntityReader");
        auto task_reader = rti::sub::find_datareader_by_name<dds::sub::DataReader<DynamicData>>(
                participant,
                "Sub::AgentTaskReader");

        auto entity_writer = rti::pub::find_datawriter_by_name<dds::pub::DataWriter<DynamicData>>(
                participant,
                "Pub::EntityWriter");
        auto status_writer = rti::pub::find_datawriter_by_name<dds::pub::DataWriter<DynamicData>>(
                participant,
                "Pub::TaskStatusWriter");

        const auto& entity_type = provider->type("lattice_dds::Entity");
        const auto& status_type = provider->type("lattice_dds::StatusUpdate");

        std::cout << "Connected to DDS Domain 0 using '" << xml_file << "'.\n"
                  << "  Subscribing: LatticeEntities, LatticeRawEntities, LatticeAgentTasks\n"
                  << "  Publishing : DdsEntitiesOut, DdsTaskStatusOut\n"
                  << "Press Ctrl+C to stop.\n";

        int tick = 0;
        while (g_running.load()) {
            // 1. Read structured Lattice entities (via rtilatticeadapter + rtiprotobuftransf)
            for (const auto& sample : entity_reader.take()) {
                if (!sample.info().valid()) continue;
                const auto& d = sample.data();
                const std::string id = get_opt_string(d, "entity_id");
                std::string name;
                if (d.member_exists("aliases")) {
                    name = get_opt_string(d.value<DynamicData>("aliases"), "name");
                }
                double lat = 0.0;
                double lon = 0.0;
                double alt = 0.0;
                if (d.member_exists("location")) {
                    const auto loc = d.value<DynamicData>("location");
                    if (loc.member_exists("position")) {
                        const auto pos = loc.value<DynamicData>("position");
                        if (pos.member_exists("latitude_degrees")) {
                            lat = pos.value<double>("latitude_degrees");
                        }
                        if (pos.member_exists("longitude_degrees")) {
                            lon = pos.value<double>("longitude_degrees");
                        }
                        if (pos.member_exists("altitude_hae_meters")) {
                            alt = pos.value<DynamicData>("altitude_hae_meters").value<double>("value");
                        }
                    }
                }
                std::string platform;
                if (d.member_exists("ontology")) {
                    platform = get_opt_string(d.value<DynamicData>("ontology"), "platform_type");
                }
                std::cout << std::fixed << std::setprecision(5)
                          << "[LATTICE ENTITY] id=" << id
                          << " | name=\"" << name << "\""
                          << " | platform=" << platform
                          << " | lat=" << lat << " lon=" << lon << " alt=" << std::setprecision(1) << alt << "m\n";
            }

            // 2. Read raw Lattice envelope samples (when running lattice_to_dds_raw.xml)
            for (const auto& sample : raw_reader.take()) {
                if (!sample.info().valid()) continue;
                const auto& d = sample.data();
                const auto payload = d.value<DynamicData>("payload").get_values<uint8_t>("data");
                std::cout << "[RAW LATTICE]    event=" << get_opt_string(d, "event_type")
                          << " | entity_id=" << get_opt_string(d, "entity_id")
                          << " | type=" << get_opt_string(d, "message_type")
                          << " | bytes=" << payload.size() << "\n";
            }

            // 3. Read Lattice agent tasks & automatically send STATUS_ACK back to Lattice
            for (const auto& sample : task_reader.take()) {
                if (!sample.info().valid()) continue;
                const auto& d = sample.data();
                std::string task_id;
                if (d.member_exists("version")) {
                    task_id = get_opt_string(d.value<DynamicData>("version"), "task_id");
                }
                std::string type_url;
                if (d.member_exists("specification")) {
                    type_url = get_opt_string(d.value<DynamicData>("specification"), "type_url");
                }
                std::cout << "[LATTICE TASK]   task_id=" << task_id
                          << " | name=\"" << get_opt_string(d, "display_name") << "\""
                          << " | spec=" << type_url << " -> sending STATUS_ACK\n";

                if (!task_id.empty()) {
                    DynamicData status_msg(status_type);
                    {
                        auto ver_loan = status_msg.loan_value("version");
                        ver_loan.get().value<std::string>("task_id", task_id);
                        ver_loan.get().value<uint32_t>("definition_version", 1U);
                        ver_loan.get().value<uint32_t>("status_version", 2U);
                    }
                    {
                        auto st_loan = status_msg.loan_value("status");
                        st_loan.get().value<int32_t>("status", 5 /* STATUS_ACK */);
                    }
                    status_writer.write(status_msg);
                }
            }

            // 4. Every 2 seconds, publish a friendly DDS sensor asset update to Lattice
            if (tick % 10 == 0) {
                const auto now_sec = static_cast<int64_t>(std::time(nullptr));
                DynamicData dds_entity(entity_type);
                dds_entity.value<std::string>("entity_id", "dds-radar-asset-01");
                dds_entity.value<std::string>("description", "Connext DDS Sentinel Radar");
                dds_entity.value<bool>("is_live", true);
                {
                    auto created = dds_entity.loan_value("created_time");
                    created.get().value<int64_t>("seconds", now_sec);
                    created.get().value<int32_t>("nanos", 0);
                }
                {
                    auto expiry = dds_entity.loan_value("expiry_time");
                    expiry.get().value<int64_t>("seconds", now_sec + 300);
                    expiry.get().value<int32_t>("nanos", 0);
                }
                {
                    auto aliases = dds_entity.loan_value("aliases");
                    aliases.get().value<std::string>("name", "DDS Sentinel Radar 01");
                }
                {
                    auto loc = dds_entity.loan_value("location");
                    auto pos = loc.get().loan_value("position");
                    pos.get().value<double>("latitude_degrees", 33.6900);
                    pos.get().value<double>("longitude_degrees", -117.9200);
                    auto alt = pos.get().loan_value("altitude_hae_meters");
                    alt.get().value<double>("value", 25.0);
                }
                {
                    auto ont = dds_entity.loan_value("ontology");
                    ont.get().value<int32_t>("template", 3 /* TEMPLATE_ASSET */);
                    ont.get().value<std::string>("platform_type", "Radar");
                }
                {
                    auto prov = dds_entity.loan_value("provenance");
                    prov.get().value<std::string>("integration_name", "rti_connext_dds");
                    prov.get().value<std::string>("data_type", "dds_asset_state");
                    auto upd = prov.get().loan_value("source_update_time");
                    upd.get().value<int64_t>("seconds", now_sec);
                    upd.get().value<int32_t>("nanos", 0);
                }
                entity_writer.write(dds_entity);
            }

            ++tick;
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
    } catch (const std::exception& ex) {
        std::cerr << "Fatal error in lattice_dds_app: " << ex.what() << "\n";
        return 1;
    }
    return 0;
}
